using System;
using System.Collections.Generic;
using System.IO;
using System.Text.Json;

namespace Scripting.Managed.Editor;

internal sealed record ProjectOutput(string Path, string Source, string Previous, string Sha256);

internal static class ProjectPublication
{
    internal static void ReadReceipt(string root, string candidate, ProjectInputs inputs, List<ProjectOutput> outputs)
    {
        using var receipt = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(candidate, "candidate.json")));
        var info = receipt.RootElement;
        if (info.GetProperty("version").GetInt32() != 1) throw new InvalidDataException("Unknown shader build receipt");
        inputs.Dependencies(info.GetProperty("dependencies"));
        foreach (var file in info.GetProperty("files").EnumerateArray())
        {
            string relative = file.GetProperty("path").GetString();
            string path = Path.GetFullPath(relative, root);
            string source = Path.GetFullPath(relative, candidate);
            string previous = file.GetProperty("previous").GetString();
            string digest = file.GetProperty("sha256").GetString();
            if (!path.StartsWith(root + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) ||
                !source.StartsWith(candidate + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) ||
                string.IsNullOrEmpty(digest) || ProjectInputs.Digest(source) != digest)
                throw new InvalidDataException($"Invalid candidate product {relative}");
            inputs.Expect(path, previous);
            outputs.Add(new(path, source, previous, digest));
        }
    }

    private static void CheckDestination(string root, ProjectOutput output)
    {
        for (string path = output.Path; !string.Equals(root, path, StringComparison.OrdinalIgnoreCase);
             path = Path.GetDirectoryName(path))
        {
            if (new FileInfo(path).LinkTarget != null) throw new IOException($"Linked output path {path}");
        }
        if (ProjectInputs.Digest(output.Path) != output.Previous)
            throw new ProjectInputsChanged(output.Path);
    }

    // Stage and rename on the destination volume. File.Replace captures the
    // actual displaced bytes, even if another save raced the preflight check.
    internal static void Publish(string root, List<ProjectOutput> outputs, ProjectInputs inputs,
        Action validateRequest, Action commit)
    {
        var installed = new List<(ProjectOutput Product, string Backup)>();
        var cleanup = new HashSet<string>();
        try
        {
            validateRequest();
            if (!inputs.Matches()) throw new ProjectInputsChanged("Project inputs changed before publication");
            foreach (var output in outputs)
            {
                CheckDestination(root, output);
                if (ProjectInputs.Digest(output.Source) != output.Sha256)
                    throw new IOException($"Candidate changed: {output.Source}");
                if (output.Previous == output.Sha256) continue;
                Directory.CreateDirectory(Path.GetDirectoryName(output.Path));
                string temp = output.Path + "." + Guid.NewGuid().ToString("N");
                string backup = output.Previous == null ? null : temp + ".bak";
                cleanup.Add(temp);
                File.Copy(output.Source, temp);
                CheckDestination(root, output);
                try
                {
                    if (backup == null) File.Move(temp, output.Path);
                    else File.Replace(temp, output.Path, backup);
                }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
                {
                    throw new IOException($"写入 {output.Path} 失败，{ex.Message}", ex);
                }
                installed.Add((output, backup));
                if (backup != null && ProjectInputs.Digest(backup) != output.Previous)
                    throw new ProjectInputsChanged(output.Path);
            }

            inputs.Installed(outputs);
            if (!inputs.Matches()) throw new ProjectInputsChanged("Project inputs changed during publication");
            validateRequest();
            foreach (var (_, backup) in installed)
                if (backup != null) cleanup.Add(backup);
            commit();
        }
        catch (Exception failure)
        {
            var errors = new List<Exception> { failure };
            for (int i = installed.Count - 1; i >= 0; --i)
            {
                var (product, backup) = installed[i];
                try
                {
                    // Never undo a later user save, even to a generated file.
                    if (ProjectInputs.Digest(product.Path) == product.Sha256)
                    {
                        if (backup == null) File.Delete(product.Path);
                        else File.Move(backup, product.Path, overwrite: true);
                    }
                    else if (backup != null) cleanup.Add(backup);
                }
                catch (Exception error)
                {
                    if (backup != null) cleanup.Remove(backup);
                    errors.Add(new IOException($"Rollback failed for {product.Path}, backup={backup}", error));
                }
            }
            foreach (var output in outputs) inputs.Restore(output);
            if (errors.Count > 1) throw new AggregateException(errors);
            throw;
        }
        finally
        {
            foreach (string path in cleanup)
            {
                try { File.Delete(path); }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
            }
        }
    }
}
