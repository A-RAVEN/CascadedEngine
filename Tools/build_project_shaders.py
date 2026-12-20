"""Build one project's shader libraries and generated parameter sources as one change."""
import argparse
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import uuid

from CodeGen import typed_model
from generate_shader_parameters import (DEFAULT_BIN, Output, parse_project, publish,
                                        relative, render, require, unique_object)

TARGETS = {"spirv": "Vulkan", "dxil": "D3D12"}


class InputsChanged(ValueError):
    """The editor must retry even if the changed input was outside its watch list."""


def stable(condition, path, message):
    if not condition:
        raise InputsChanged(f"{path}: {message}")


def digest(data):
    return hashlib.sha256(data).hexdigest()


def read_json(data):
    return json.loads(data, object_pairs_hook=unique_object)


def library_paths(project, backend):
    name = backend + "ShaderLibrary.shLib"
    return (relative(project, "CAAssets/" + name, ".shLib"),
            relative(project, "CAAssets.shader-manifests/" + name + ".manifest", ".manifest"))


def inputs(root, manifests, excluded):
    # Take a conservative content snapshot, including headers and directory membership.
    files = {str(p): digest(p.read_bytes()) for p in manifests}
    for path in root.rglob("*"):
        if path.is_file() and path not in excluded:
            files[path.relative_to(root).as_posix()] = digest(path.read_bytes())
    return digest(json.dumps([root.as_posix(), files], sort_keys=True).encode())


def invoke(binary, target, root, work, request, fingerprint, assemble, modules, options=(), report=None):
    work.mkdir(parents=True)
    command = [binary / "ShaderLibraryCompiler.exe", "--project", target, root, work, request,
               fingerprint, "library" if assemble else "reflect", *options, *sorted(modules)]
    result = subprocess.run(command, cwd=binary, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=300, check=False)
    output = re.sub(r"\x1b\[[0-9;]*m", "", result.stdout.decode("utf8", errors="replace"))
    print(output, end="", flush=True)
    events = [read_json(line.removeprefix("ShaderBuild report ")) for line in output.splitlines()
              if line.startswith("ShaderBuild report ")]
    (work / "dependencies.json").write_text(json.dumps(events, indent=2), encoding="utf8")
    if report is not None:
        # The editor needs negative lookups even when no candidate can be produced.
        # Export before checking the exit status, independently of the private work tree.
        report.extend(events)
    if result.returncode:
        raise ValueError(f"{target} compilation failed with exit code {result.returncode}")
    receipts = re.findall(r"^ShaderBuild index ([a-f0-9]{64})\r?$", output, re.MULTILINE)
    require(len(receipts) == 1, target, "missing build receipt")
    return receipts[0]


def consume(root, work, target, request, fingerprint, receipt, assemble, selected, all_modules, macros):
    """The digest comes from the just-finished process, never from the directory being consumed."""
    path = work / "index.json"
    payload = path.read_bytes()
    require(digest(payload) == receipt, path, "index digest mismatch")
    index = read_json(payload)
    expected = dict(version=1, request=request, input=fingerprint, root=root.as_posix(), target=target)
    require(isinstance(index, dict) and type(index.get("version")) is int and
            all(index.get(k) == v for k, v in expected.items()), path, "wrong or stale build identity")
    records = index.get("modules")
    require(isinstance(records, list), path, "missing module list")
    remaining = set(all_modules if assemble else selected)
    documents = {}
    for number, item in enumerate(records):
        require(isinstance(item, dict), path, "invalid module record")
        name = item.get("module")
        require(isinstance(name, str) and name in remaining, path, f"unexpected or duplicate module {name}")
        remaining.remove(name)
        key = f"{name} ({target})"
        artifact = item.get("artifact")
        require(item.get("target") == target and item.get("macros") == macros, key, "wrong target or variant")
        require(isinstance(artifact, str) and re.fullmatch("[a-f0-9]{64}", artifact) and
                item.get("assembled") == (artifact if assemble else ""), key, "wrong assembly artifact")
        if name not in selected:
            require(item.get("projection") == "", key, "unexpected projection")
            continue
        projection = work / f"{number}.json"
        require(projection.is_file(), key, "missing projection")
        data = projection.read_bytes()
        require(digest(data) == item.get("projection"), key, "projection digest mismatch")
        doc = read_json(data)
        require(isinstance(doc, dict) and type(doc.get("version")) is int and doc["version"] == 1 and
                doc.get("module") == name and doc.get("target") == target and
                isinstance(doc.get("layout"), dict) and isinstance(doc.get("targetLayout"), dict) and
                doc["targetLayout"].get("target") == target, key, "invalid projection identity")
        documents[name] = (doc, artifact)
    require(not remaining, path, f"missing module(s) {sorted(remaining)}")
    files = {}
    if assemble:
        backend = TARGETS[target]
        library, manifest = library_paths(work, backend)
        data, meta = library.read_bytes(), manifest.read_bytes()
        require(data and digest(data) == index.get("library") and
                meta.decode("ascii").splitlines() == ["shLib-v3", backend.lower(), digest(data)],
                library, "library or manifest digest mismatch")
        files = {library.relative_to(work): data, manifest.relative_to(work): meta}
    else:
        require(index.get("library") == "", path, "unexpected library")
    return documents, files


def build(project, binary, manifests=(), backends=(), *, content="CAResources", candidate=None,
          check=False, check_generated=False, cache=None, includes=(), defines=(), report=None):
    project, binary = project.resolve(), binary.resolve()
    require(project.is_dir(), project, "missing project")
    root = project if content == "." else relative(project, content, "").resolve()
    require(root.is_dir(), root, "missing shader content")
    require(not (check and check_generated) and not (candidate and (check or check_generated)),
            project, "choose either candidate or check mode")
    backends = set(backends)
    require(backends <= {"vulkan", "d3d12"} and (backends or manifests), project, "invalid or empty request")
    options = []
    if cache is not None:
        cache = Path(cache).resolve()
        require(not cache.is_relative_to(project), cache, "expected cache outside project")
        options.append(f"--cache={cache}")
    for path in includes:
        folder = Path(path).resolve()
        require(folder.is_dir(), path, "missing include directory")
        options.append(f"--include={folder}")
    variants = {target: {} for target in TARGETS}
    for definition in defines:
        match = re.fullmatch(r"(spirv|dxil):([a-zA-Z_]\w*)=(.+)", definition)
        require(match, definition, "expected target:NAME=value")
        target, key, value = match.groups()
        require(key not in variants[target], definition, "duplicate macro")
        variants[target][key] = value
    paths = [relative(project, str(name), ".json") for name in manifests]
    manifest_data = []
    for path in paths:
        # Publish the exact input even if the file disappears or parsing fails
        # before the first compiler invocation. A stable error is not a retry.
        try:
            data = path.read_bytes()
        except FileNotFoundError:
            if report is not None:
                report.append(dict(kind="manifest", files={str(path): ""}))
            raise
        if report is not None:
            report.append(dict(kind="manifest", files={str(path): digest(data)}))
        manifest_data.append(data)
    plans, selected, sources, outputs = [], set(), set(), {}

    def reserve(path):
        captured = Output.capture(path)
        destination = captured.destination
        require(destination.is_relative_to(project) and not any(
            destination == old.destination or destination in old.destination.parents
            or old.destination in destination.parents for old in outputs.values()), path, "duplicate output or path conflict")
        outputs[path] = captured

    for path, snapshot in zip(paths, manifest_data, strict=True):
        try:
            plan = parse_project(path, snapshot=snapshot)
        except json.JSONDecodeError as error:
            raise ValueError(f"{path}: invalid JSON: {error}") from error
        version, source, managed, native, namespace, entries = plan
        require(root == source, path, "manifest content root differs from project request")
        selected.update(entries.values())
        for output in (managed, native):
            if output is not None:
                reserve(output)
                sources.add(output)
        plans.append(plan)
    for backend in TARGETS.values():
        if backend.lower() in backends:
            for output in library_paths(project, backend):
                reserve(output)

    protected = set(outputs)
    fingerprint = inputs(root, paths, protected)
    stable(manifest_data == [p.read_bytes() for p in paths], project, "manifest input changed during planning")
    all_modules = {p.relative_to(root).as_posix() for p in root.rglob("*.slang")
                   if p.is_file() and p.suffix == ".slang"}
    request = uuid.uuid4().hex
    with ExitStack() as cleanup:
        if candidate:
            work = candidate.resolve()
            require(not work.is_relative_to(project) and (not work.exists() or not any(work.iterdir())),
                    work, "expected empty candidate outside project")
        else:
            work = Path(cleanup.enter_context(tempfile.TemporaryDirectory(prefix="shader-build-"))).resolve()
            require(not work.is_relative_to(project), work, "temporary directory inside project")

        results, products = {}, {}
        dependencies = {str(p): digest(data) for p, data in zip(paths, manifest_data, strict=True)}
        for target, backend in TARGETS.items():
            assemble = backend.lower() in backends
            if not assemble and not selected:
                continue
            folder = work / ".build" / target
            macros = variants[target]
            flags = options + [f"--define={k}={v}" for k, v in sorted(macros.items())]
            receipt = invoke(binary, target, root, folder, request, fingerprint, assemble, selected, flags, report)
            docs, files = consume(root, folder, target, request, fingerprint, receipt, assemble, selected, all_modules, macros)
            events = read_json((folder / "dependencies.json").read_bytes())
            require({e["module"] for e in events} == (all_modules if assemble else selected),
                    folder, "missing compilation report")
            for event in events:
                for name, value in event["files"].items():
                    stable(dependencies.setdefault(name, value) == value, name, "input changed between compiles")
            results[target] = docs
            products.update({project / path: data for path, data in files.items()})

        def pair(name):
            return tuple(results[target][name][0] for target in TARGETS)

        # Validate logical declarations across manifests belonging to this library, without
        # conflating class names or requiring the two physical layouts to be identical.
        if len(plans) > 1:
            typed_model.build((f"Module{i}", *pair(name)) for i, name in enumerate(sorted(selected)))
        for version, _, managed, native, namespace, entries in plans:
            def modules():
                for cls, name in sorted(entries.items()):
                    for target in TARGETS:
                        print(f"ShaderBuild generate {target} {name} {cls} {results[target][name][1]}")
                    yield cls, *pair(name)

            bodies = render(version, native, namespace, modules)
            for path, body in zip([managed, native] if native else [managed], bodies, strict=True):
                output = outputs[path]
                change = output.update(body, version)
                products[path] = change.encode("utf8") if change is not None else output.old

        require(products.keys() == outputs.keys(), project, "incomplete shader products")
        changes = [(old, products[path]) for path, old in outputs.items() if old.old != products[path]]

        def verify(installed=False, staged=()):
            stable(inputs(root, paths, protected.union(staged)) == fingerprint, root, "input changed during shader build, retry")
            for name, expected in dependencies.items():
                path = Path(name)
                stable((path.is_file() and digest(path.read_bytes()) == expected) if expected else not path.exists(),
                        name, "input changed after compilation, retry")
            for path, old in outputs.items():
                if installed and old.old != products[path]:
                    require(Output.capture(path) == Output(path, old.destination, products[path]),
                            path, "output changed during publication")
                else:
                    old.unchanged()

        verify()
        if check or check_generated:
            stale = [str(old.path) for old, _ in changes if check or old.path in sources]
            if stale:
                cmd = [sys.executable, "-B", str(Path(__file__).resolve()), str(project),
                       "--bin", str(binary), "--content", content]
                for name in manifests:
                    cmd.extend(["--manifest", str(name)])
                for path in includes:
                    cmd.extend(["--include", str(path)])
                for definition in defines:
                    cmd.extend(["--define", definition])
                if check:
                    for backend in sorted(backends):
                        cmd.extend(["--backend", backend])
                raise ValueError(f"{', '.join(stale)} is missing or stale. Run {subprocess.list2cmdline(cmd)}")
            return
        if candidate:
            files = []
            for path, data in products.items():
                name = path.relative_to(project)
                destination = work / name
                destination.parent.mkdir(parents=True, exist_ok=True)
                with destination.open("xb") as file:
                    file.write(data)
                old = outputs[path].old
                files.append(dict(path=name.as_posix(), sha256=digest(data),
                                  previous=None if old is None else digest(old)))
            verify()
            info = dict(version=1, request=request, input=fingerprint, files=files, dependencies=dependencies)
            with (work / "candidate.json").open("x", encoding="utf8") as file:
                json.dump(info, file, indent=2)
            return
        publish(changes, verify)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path)
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN)
    parser.add_argument("--content", default="CAResources")
    parser.add_argument("--manifest", action="append", default=[], help="Project-relative manifest, repeatable")
    parser.add_argument("--backend", action="append", choices=("vulkan", "d3d12"), default=[])
    parser.add_argument("--include", action="append", default=[], type=Path)
    parser.add_argument("--define", action="append", default=[], help="spirv:NAME=value or dxil:NAME=value")
    parser.add_argument("--report", type=Path, help="Create a dependency report outside the project, including failed lookups")
    caching = parser.add_mutually_exclusive_group()
    caching.add_argument("--cache", type=Path, help="Reusable compilation directory outside the project")
    caching.add_argument("--no-cache", action="store_true", help="Bypass persistent compilation results")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--candidate", type=Path, help="Prepare a mirrored tree outside the project")
    mode.add_argument("--check", action="store_true", help="Check every requested output without writing it")
    mode.add_argument("--check-generated", action="store_true", help="Build libraries externally, check tracked sources")
    args = parser.parse_args()
    if args.report and args.report.resolve().is_relative_to(args.project.resolve()):
        parser.error("expected report outside project")
    events = []
    stale = ""
    try:
        build(args.project, args.bin, args.manifest, args.backend, content=args.content,
              candidate=args.candidate, check=args.check, check_generated=args.check_generated,
              cache=None if args.no_cache else args.cache or Path(os.getenv("LOCALAPPDATA", tempfile.gettempdir()))
              / "CascadedEngine/ShaderCache", includes=args.include, defines=args.define, report=events)
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        if isinstance(error, InputsChanged):
            stale = str(error)
        parser.error(str(error))
    finally:
        if args.report:
            with args.report.open("x", encoding="utf8") as file:
                json.dump(dict(version=1, events=events, stale=stale), file)


if __name__ == "__main__":
    main()
