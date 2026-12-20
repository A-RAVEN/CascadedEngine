"""Exercise real project requests, then inject races and failures in an isolated copy."""
from contextlib import redirect_stdout
import hashlib
from io import StringIO
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
from unittest.mock import patch

import generate_shader_parameters as generator
from build_project_shaders import build
from check_shader_compatibility import scene_variants
from check_shader_layouts import MODULE, PROBE, SCENE, TARGETS, artifact, check, check_scene_nodes, decode_library
from check_typed_project import check_managed, check_native


MANIFESTS = ["ShaderParameters.json", "ShaderParametersV2.json"]
BACKENDS = ["vulkan", "d3d12"]
GENERATED = ["CAResources/Game/SceneColor.g.cs", "CAResources/Game/SceneColorV2.g.cs"]
MODULES = [MODULE, "Shaders/Test/TestSceneColor.slang"]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def tree(project):
    return {p: (p.read_bytes(), p.stat().st_mtime_ns) if p.is_file() else None for p in project.rglob("*")}


def candidate_case(project, binary, manifests, backends, folder):
    before = tree(project)
    calls = []
    invoke = subprocess.run

    def observe(args, **kwargs):
        result = invoke(args, **kwargs)
        text = re.sub(r"\x1b\[[0-9;]*m", "", result.stdout.decode("utf8", "replace"))
        calls.append((list(map(str, args)), text))
        return result

    folder.mkdir()
    log = StringIO()
    try:
        with patch.object(subprocess, "run", observe), redirect_stdout(log):
            build(project, binary, manifests, backends, candidate=folder)
    finally:
        print(log.getvalue(), end="")
    check(tree(project) == before, "candidate changed project")
    receipt = json.loads((folder / "candidate.json").read_bytes())
    check(receipt["version"] == 1, receipt)
    outputs = set(GENERATED if manifests else [])
    for name in outputs:
        check((folder / name).read_text("utf8") == (SCENE.parent / name).read_text("utf8"), name)

    targets = {target: backend for target, backend in TARGETS if manifests or backend.lower() in backends}
    check(sorted(args[2] for args, _ in calls) == sorted(targets), calls)
    generated = []
    for args, stdout in calls:
        target = args[2]
        backend = targets[target]
        library = backend.lower() in backends
        work = folder / ".build" / target
        mode = "library" if library else "reflect"
        check(Path(args[0]) == binary / "ShaderLibraryCompiler.exe" and args[1] == "--project"
              and Path(args[3]) == project / "CAResources" and Path(args[4]) == work
              and args[5:] == [receipt["request"], receipt["input"], mode] + ([MODULE] if manifests else []), args)
        modules = MODULES if library else [MODULE]
        traces = [line.strip() for line in stdout.splitlines() if line.strip().startswith("ShaderBuild compile ")]
        check(sorted(traces) == sorted(f"ShaderBuild compile {target} {m} links=1 layouts=1 entries=2"
                                       for m in modules), stdout)
        if library:
            filename = backend + "ShaderLibrary.shLib"
            outputs.update(["CAAssets/" + filename, "CAAssets.shader-manifests/" + filename + ".manifest"])
            payload, _ = artifact(folder / "CAAssets", backend)
            _, layouts = decode_library(payload, target)
            check(sorted(layouts) == sorted(modules), list(layouts))
            for layout in layouts.values():
                check_scene_nodes(layout)
        else:
            check(not list(work.rglob("*.shLib")), f"unrequested library in {work}")
        records = json.loads((work / "index.json").read_bytes())["modules"]
        check(sorted(record["module"] for record in records) == sorted(modules), records)
        for i, record in enumerate(records):
            name = record["module"]
            check(record["target"] == target and record["macros"] == {}, record)
            check(record["assembled"] == (record["artifact"] if library else "")
                  and (not library or record["artifact"]), record)
            if manifests and name == MODULE:
                path = work / f"{i}.json"
                doc = json.loads(path.read_bytes())
                check(record["projection"] == digest(path)
                      and doc["module"] == name and doc["target"] == target, record)
                check_scene_nodes(doc["targetLayout"])
                for cls in ("SceneColor", "SceneColorV2"):
                    generated.append(f"ShaderBuild generate {target} {name} {cls} {record['artifact']}")
                if library:
                    check(doc["targetLayout"] == layouts[name], f"{target} library differs from projection")
            else:
                check(not record["projection"], record)
    actual = [line for line in log.getvalue().splitlines() if line.startswith("ShaderBuild generate ")]
    check(sorted(generated) == sorted(actual), actual)
    files = {p.relative_to(folder).as_posix() for p in folder.rglob("*")
             if p.is_file() and (folder / ".build") not in p.parents}
    check(files == outputs | {"candidate.json"}, files)
    hashes = {name: digest(folder / name) for name in outputs}
    check(len(receipt["files"]) == len(outputs)
          and {item["path"]: item["sha256"] for item in receipt["files"]} == hashes, receipt)
    print(f"PASS Mesh3D candidate manifests={len(manifests)}, libraries={backends}, targets={list(targets)}")
    return hashes


def reject(project, reason, action, edited=None):
    before = tree(project)
    try:
        action()
    except ValueError as error:
        check(reason in str(error), f"expected {reason}, got {error}")
    else:
        raise AssertionError(f"accepted {reason}")
    if edited:
        previous = before.get(edited)
        check(edited.read_bytes() == (previous[0] if previous else b"") + b"\n", f"lost edit to {edited}")
        before[edited] = edited.read_bytes(), edited.stat().st_mtime_ns
    check(tree(project) == before, f"project changed after {reason}")


def exercise_publication(project, binary, hashes):
    def publish(**options):
        build(project, binary, MANIFESTS, BACKENDS, **options)

    def verify():
        publish(check=True)

    reject(project, "empty candidate outside project", lambda: publish(candidate=project / "internal"))
    prior = project.parent / "full"
    saved = tree(prior)
    reject(project, "empty candidate outside project", lambda: publish(candidate=prior))
    check(tree(prior) == saved, "previous candidate overwritten")
    reject(project, "missing or stale. Run", verify)
    publish()
    check(all(digest(project / name) == value for name, value in hashes.items()), "installed bytes differ")
    original = tree(project)
    verify()
    publish()
    check(tree(project) == original, "check or identical build modified project")
    generated = project / GENERATED[1]
    for name in sorted(hashes):
        path = project / name
        path.unlink()
        reject(project, path.name + " is missing or stale. Run", verify)
        path.write_bytes(original[path][0])

    manifest = project / MANIFESTS[1]
    config = json.loads(manifest.read_bytes())
    for output, reason in [("Game/SceneColor.g.cs", "duplicate output"), ("../Escape.g.cs", "invalid relative")]:
        manifest.write_text(json.dumps(dict(config, output=output)), encoding="utf8")
        reject(project, reason, publish)
    manifest.write_bytes(original[manifest][0])
    generated.write_bytes(original[generated][0] + b"// manual change\n")
    reject(project, "refusing to replace", publish)
    reject(project, "refusing to replace", verify)
    generated.write_bytes(original[generated][0])

    # Both native targets already succeeded. Even the output that needs no rewrite is protected.
    invoke = subprocess.run
    shaders = project / "CAResources/Shaders"
    for path in (shaders / "CameraData.hslang", shaders / "New.slang", manifest, generated):
        calls = []

        def edit(args, **kwargs):
            result = invoke(args, **kwargs)
            calls.append(args[2])
            if len(calls) == 2:
                with path.open("ab") as stream:
                    stream.write(b"\n")
            return result

        with patch.object(subprocess, "run", edit):
            reject(project, "output changed" if path == generated else "input changed", publish, path)
        check(sorted(calls) == ["dxil", "spirv"], calls)
        if path in original:
            path.write_bytes(original[path][0])
        else:
            path.unlink()
    print("PASS read-only, idempotence, collisions, manual edits and concurrent source/manifest/output edits")

    # Change both programs and both generated files. Count only completed real replacements.
    (project / "CAResources" / MODULE).write_text(scene_variants()["Shaders/ColorOnly.slang"], encoding="utf8")
    for name in MANIFESTS:
        path = project / name
        data = json.loads(path.read_bytes())
        path.write_text(json.dumps(dict(data, namespace="Changed")), encoding="utf8")
    replace = generator.install
    outputs = {project / name for name in hashes}
    installed = []

    def fail_last(source, destination, backup):
        dest = Path(destination)
        if dest not in outputs or dest in installed:
            return replace(source, destination, backup)
        if len(installed) == len(outputs) - 1:
            check(all(path.read_bytes() != original[path][0] for path in installed), installed)
            raise PermissionError("forced last replacement")
        replace(source, destination, backup)
        installed.append(dest)

    for missing in (False, True):
        fresh = next(path for path in installed if path.suffix == ".cs") if missing else None
        if fresh:
            fresh.unlink()
        before = tree(project)
        installed.clear()
        with patch.object(generator, "install", fail_last):
            try:
                publish()
            except PermissionError as error:
                check("forced last replacement" in str(error), error)
            else:
                raise AssertionError("last replacement failure ignored")
        check(tree(project) == before, "mixed publication or staging residue")
        if fresh:
            check(fresh in installed, "initially missing file never installed")
            fresh.write_bytes(original[fresh][0])
        print(f"PASS rollback after {len(installed)} replacements, initially missing={fresh}")

    first, victim = installed[:2]
    for missing in (False, True):
        if missing:
            victim.unlink()
        before = tree(project)
        saved = {}

        def save_at_install(source, destination, backup):
            if destination == victim:
                check(not saved, "duplicate save injection")
                check(first.read_bytes() != before[first][0] and victim.exists() != missing, "wrong race setup")
                check((backup is None) == missing, "wrong original state")
                scratch = project.parent / "external-save"
                scratch.write_bytes(b"user save between check and rename")
                check(scratch.read_bytes() != source.read_bytes(), "edit matches candidate")
                os.replace(scratch, victim)
                saved[victim] = victim.read_bytes(), victim.stat().st_mtime_ns
            replace(source, destination, backup)

        with patch.object(generator, "install", save_at_install):
            try:
                publish()
            except ValueError as error:
                check(str(victim) in str(error) and "output changed" in str(error), error)
            else:
                raise AssertionError("overwrote simultaneous save")
        check(saved and tree(project) == {**before, **saved}, "lost last-moment save or failed rollback")
        print(f"PASS atomic user save before real install of {victim}, initially missing={missing}")
        victim.write_bytes(original[victim][0])

    def edit_next(source, destination, backup):
        replace(source, destination, backup)
        if Path(destination) == first and first.read_bytes() != original[first][0]:
            with victim.open("ab") as stream:
                stream.write(b"\n")

    with patch.object(generator, "install", edit_next):
        reject(project, "output changed", publish, victim)
    print("PASS concurrent edit during installation retained and earlier publications rolled back")
    victim.write_bytes(original[victim][0])
    before = tree(project)
    edited = {}

    def edit_installed(source, destination, backup):
        replace(source, destination, backup)
        if Path(destination) == first and not edited:
            check(first.read_bytes() != original[first][0], "first replacement did not change content")
            first.write_bytes(first.read_bytes() + b"// edited after installation\n")
            edited[first] = first.read_bytes(), first.stat().st_mtime_ns

    with patch.object(generator, "install", edit_installed):
        try:
            publish()
        except ValueError as error:
            check("output changed" in str(error), error)
        else:
            raise AssertionError("overlooked edit after installation")
    check(edited and tree(project) == {**before, **edited}, "rollback overwrote concurrent edit")
    first.write_bytes(original[first][0])
    publish()
    verify()
    check(all(path.read_bytes() != original[path][0] for path in outputs), "retry did not install all outputs")
    print("PASS concurrent edit of installed file retained with other outputs restored, retry succeeded")


def exercise_index(project, binary):
    import build_project_shaders as joint
    from check_shader_compatibility import write_scene

    root = project / "CAResources"
    write_scene(root, scene_variants())
    for name in MANIFESTS:
        shutil.copyfile(SCENE.parent / name, project / name)
    other = project / MANIFESTS[1]
    config = json.loads(other.read_bytes())
    config["shaders"][0]["module"] = "Shaders/ColumnMajor.slang"
    other.write_text(json.dumps(config), encoding="utf8")
    build(project, binary, MANIFESTS)
    config["shaders"][0]["module"] = "Shaders/FieldDrift.slang"
    other.write_text(json.dumps(config), encoding="utf8")
    reject(project, "conflicting layout", lambda: build(project, binary, MANIFESTS))
    print("PASS cross-manifest logical conflict and legal matrix storage differences")

    # Feed real native results to the generator. Keep the returned receipt fixed for the
    # integrity case and recompute it for semantic faults so we reach the intended check.
    shutil.copyfile(SCENE.parent / MANIFESTS[1], other)
    for path in root.rglob("*.slang"):
        if path != root / MODULE:
            path.unlink()
    build(project, binary, MANIFESTS, BACKENDS)
    execute = joint.invoke
    for fault, reason in (
        ("receipt", "index digest mismatch"), ("request", "stale build identity"),
        ("input", "stale build identity"), ("module", "unexpected or duplicate module"),
        ("target", "wrong target or variant"), ("macros", "wrong target or variant"),
        ("assembled", "wrong assembly artifact"), ("missing", "missing projection"),
        ("content", "projection digest mismatch"), ("projection", "invalid projection identity"),
    ):
        calls = []

        def inject(*args):
            calls.append(args[1])
            receipt = execute(*args)
            folder = args[3]
            index = folder / "index.json"
            projection = folder / "0.json"
            data = json.loads(index.read_bytes())
            record = data["modules"][0]
            if fault in ("request", "input"):
                data[fault] = "0" * len(data[fault])
            elif fault == "missing":
                projection.unlink()
            elif fault == "content":
                projection.write_bytes(projection.read_bytes() + b"\n")
            elif fault == "projection":
                doc = json.loads(projection.read_bytes())
                doc["module"] = "Shaders/ColorOnly.slang"
                projection.write_text(json.dumps(doc), encoding="utf8")
                record["projection"] = digest(projection)
            elif fault != "receipt":
                record[fault] = dict(module="Shaders/ColorOnly.slang", target="dxil",
                                     macros={"TEST": "1"}, assembled="0" * 64)[fault]
            index.write_text(json.dumps(data, indent=2), encoding="utf8")
            return receipt if fault == "receipt" else digest(index)

        with patch.object(joint, "invoke", inject), patch("generate_shader_parameters.reflect_pair",
                                                        side_effect=AssertionError("unexpected fallback")):
            reject(project, reason, lambda: build(project, binary, MANIFESTS, BACKENDS))
        check(calls == ["spirv"], calls)
        print("PASS rejected", fault, reason)


def exercise_membership(project, binary):
    root = project / "CAResources"
    shaders = root / "Shaders"
    shutil.copytree(SCENE / "Shaders", shaders)
    for name in MANIFESTS:
        shutil.copyfile(SCENE.parent / name, project / name)
    header = shaders / "CameraData.g.h"
    shutil.copyfile(shaders / "CameraData.hslang", header)
    source = root / MODULE
    source.write_text(source.read_text("utf8").replace("CameraData.hslang", header.name), encoding="utf8")
    check('#include "CameraData.g.h"' in source.read_text("utf8"), source)
    extra = (shaders / ".shader-feature.slang", root / "CAAssets/Foo.slang")
    for path in extra:
        path.parent.mkdir(exist_ok=True)
        prefix = "." if path.parent == shaders else "../Shaders"
        path.write_text(f'#include "{prefix}/SceneColor.slang"\n', encoding="utf8")

    def rebuild():
        build(project, binary, MANIFESTS, BACKENDS)

    log = StringIO()
    with redirect_stdout(log):
        rebuild()
    for target, _ in TARGETS:
        for path in extra:
            message = f"ShaderBuild compile {target} {path.relative_to(root).as_posix()} links=1 layouts=1 entries=2"
            check(log.getvalue().count(message) == 1, message)
            print(message)
    execute = subprocess.run
    for path in (*extra, header):
        old = path.read_bytes()
        calls = []

        def during(args, **kwargs):
            result = execute(args, **kwargs)
            check(result.returncode == 0, result.stdout)
            calls.append(args[2])
            if len(calls) == 2:
                path.write_bytes(old + b"// concurrent source edit\n")
            return result

        before = tree(project)
        with patch.object(subprocess, "run", during):
            try:
                rebuild()
            except ValueError as error:
                check("input changed" in str(error), error)
            else:
                raise AssertionError(f"missed concurrent edit {path}")
        check(calls == ["spirv", "dxil"] and path.read_bytes() == old + b"// concurrent source edit\n", calls)
        before[path] = path.read_bytes(), path.stat().st_mtime_ns
        check(tree(project) == before, "failed request changed other files")
        path.write_bytes(old)
        print("PASS detected edit", path.relative_to(root))


def exercise_rollback_saves(folder):
    rename = Path.rename
    for missing in (False, True):
        for after_move in (False, True):
            root = folder / f"{missing}-{after_move}"
            root.mkdir(parents=True)
            path = root / "Material.g.cs"
            if not missing:
                path.write_bytes(b"initial")
            before = tree(root)
            saved = {}
            failure = RuntimeError("reject installed candidate")

            def save():
                check(not saved, "duplicate rollback injection")
                staging = root / "user-save"
                staging.write_bytes(b"latest user edit")
                os.replace(staging, path)
                saved[path] = path.read_bytes(), path.stat().st_mtime_ns

            def verify(installed=False, **_):
                if installed:
                    check(path.read_bytes() == b"candidate", "candidate not installed")
                    if not after_move:
                        save()
                    raise failure

            def move(source, dest):
                actual = rename(source, dest)
                if after_move and source == path:
                    check(not path.exists() and actual.read_bytes() == b"candidate", "wrong rollback boundary")
                    save()
                return actual

            with patch.object(Path, "rename", move):
                try:
                    generator.publish([(generator.Output.capture(path), b"candidate")], verify)
                except RuntimeError as error:
                    check(error is failure, "unexpected rollback error")
                else:
                    raise AssertionError("missed publication rejection")
            check(saved and tree(root) == {**before, **saved}, "rollback lost latest save or left temporary files")
            print(f"PASS rollback save missing={missing}, after_move={after_move}")


def exercise_joint(base, binary):
    exercise_rollback_saves(base / "rollback")
    exercise_membership(base / "membership", binary)
    exercise_index(base / "index", binary)
    project = base / "Mesh3D"
    shutil.copytree(SCENE / "Shaders", project / "CAResources/Shaders")
    for name in MANIFESTS:
        shutil.copyfile(SCENE.parent / name, project / name)
    full = candidate_case(project, binary, MANIFESTS, BACKENDS, base / "full")
    candidate_case(project, binary, MANIFESTS, ["vulkan"], base / "one")
    candidate_case(project, binary, [], ["d3d12"], base / "dynamic")
    candidate_case(project, binary, MANIFESTS, [], base / "parameters")
    exercise_publication(project, binary, full)
    check_managed(base / "parameters/CAResources/Game", binary, False, "")

    fixture = PROBE.parent / "Typed"
    project = base / "Typed"
    content = project / "CAResources"
    shutil.copytree(fixture / "Shaders", content / "Shaders")
    config = json.loads((fixture / MANIFESTS[0]).read_bytes())
    (project / MANIFESTS[0]).write_text(json.dumps(dict(config, root="CAResources")), encoding="utf8")
    build(project, binary, MANIFESTS[:1], BACKENDS)
    for name in ("Typed.g.cs", "Typed.g.h"):
        check((fixture / name).read_text("utf8") == (content / name).read_text("utf8"), name)
    check_managed(content, binary, False, """static class Consumer {
        static void Assign(Tester.Typed.Scene scene, Scripting.Generated.Bindings.GraphicsBackend.GPUBuffer buffer)
            => scene.Weights = buffer;
    }""")
    check_native(content, binary, """#include "Typed.g.h"
    void Assign(Tester::Typed::Scene& scene, castl::shared_ptr<graphics_backend::GPUBuffer> buffer)
        { scene.weights = buffer; }
    """, negative=False)
    print("PASS joint managed-only and dual-language consumer compilation")
