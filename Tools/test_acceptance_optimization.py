"""Check real acceptance functions in isolated interpreters, including -OO."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from check_gpu_regression import FLUSH_SCRIPT, WINDOW_SCRIPT

TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
MODES = (
    ("plain", [], None, 0),
    ("-O", ["-O"], None, 1),
    ("-OO", ["-OO"], None, 2),
    ("env1", [], "1", 1),
    ("env2", [], "2", 2),
)


def run(folder, name, script, error=None, data=b""):
    for mode, flags, setting, level in MODES:
        env = dict(os.environ, PYTHONUTF8="1", CASCADED_REGRESSION_TOKEN="fixture")
        env.pop("PYTHONOPTIMIZE", None)
        if setting:
            env["PYTHONOPTIMIZE"] = setting
        preamble = ("import sys\nfrom pathlib import Path\n"
                    f"sys.path[:0] = {[str(TOOLS / 'CodeGen'), str(TOOLS)]!r}\n"
                    "print('optimization', sys.flags.optimize, flush=True)\n")
        proc = subprocess.run([sys.executable, *flags, "-B", "-c", preamble + script +
                               "\nprint('PASS', flush=True)"], cwd=folder, env=env,
                              input=data, capture_output=True, timeout=30)
        out = proc.stdout.decode("utf8", errors="replace")
        err = proc.stderr.decode("utf8", errors="replace")
        print(name, mode, "exit", proc.returncode, out.strip(), err.strip().splitlines()[-1:], flush=True)
        if not out.startswith(f"optimization {level}\r\n") and not out.startswith(f"optimization {level}\n"):
            raise RuntimeError(f"{name} {mode}: child did not run at optimization level {level}")
        if error is None:
            if proc.returncode or not out.rstrip().endswith("PASS"):
                raise RuntimeError(f"{name} {mode} unexpected failure: {err}")
        elif proc.returncode != 1 or "PASS" in out + err or not err.rstrip().endswith("AssertionError: " + error):
            raise RuntimeError(f"{name} {mode} did not detect the intended mismatch: {out} {err}")


def check_inputs(folder, tool, components):
    import importlib
    sys.path.insert(0, str(TOOLS / "CodeGen"))
    try:
        slots = importlib.import_module("check_binding_slots")
    finally:
        sys.path.pop(0)

    for source in ("Scripting/Managed/Editor/EditorProtocol.cs", "Scripting/Managed/Editor/PROTOCOL.md",
                   "Scripting/Managed/Editor/AssetAuthoring.cs", "EditorWeb/src/protocol.ts"):
        (folder / source).parent.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(ROOT / source, folder / source)
    protocol = "import check_asset_codecs as c\nc.check_protocol(Path.cwd())"
    run(folder, "asset", protocol)
    web = folder / "EditorWeb/src/protocol.ts"
    text = web.read_text("utf8")
    pos = text.index("kind: string", text.index("interface AssetEntry {"))
    web.write_text(text[:pos] + "category" + text[pos+4:], encoding="utf8")
    run(folder, "asset-field", protocol, "AssetEntry field mismatch")

    target = folder / "generated"
    for index, src in enumerate(components.rglob("Cascaded.SceneComponents.g.cs")):
        dest = target / str(index) / src.name
        dest.parent.mkdir(parents=True)
        shutil.copyfile(src, dest)
    generated = "import check_scene_components as c\nc.check_generated(Path('generated'))"
    run(folder, "components", generated)
    marker = b"static (c, v)"
    single = next((p for p in target.rglob("Cascaded.SceneComponents.g.cs")
                   if p.read_bytes().count(marker) == 1), None)
    if single is None:
        raise RuntimeError("no generated file with exactly one setter marker")
    single.write_bytes(single.read_bytes().replace(marker, b"static (x, v)", 1))
    run(folder, "missing-accessor", generated, "missing generated component accessors")

    slots.reverse_change(folder, tool)
    callbacks = "import check_binding_slots as c\nc.verify_callbacks(Path('callbacks'))"
    run(folder, "callbacks", callbacks)
    cs = folder / "callbacks/test__IEvents.Bindings.cs"
    original = cs.read_bytes()
    args = b"&OnTakeLastError, &OnNotify_2"
    for entry in ("CreateImplSlot", "CreateProxySlot"):
        start = original.index(entry.encode() + b"(")
        end = original.index(b";", start)
        if original.count(args, start, end) != 1:
            raise RuntimeError(f"ambiguous callback arguments in {entry}")
        call = original[start:end].replace(args, b"&OnNotify_2, &OnTakeLastError", 1)
        cs.write_bytes(original[:start] + call + original[end:])
        run(folder, f"bad-{entry}", callbacks, f"incorrect reverse callback slots in {entry}")

    (folder / "CAAssets").mkdir()
    scene = "import check_game_modules as c\nc.verify_saved_scene(Path('Custom.scene'), Path.cwd(), [])"
    for x in (2.25, 2.5):
        item = {"transform": {"position": [x, 2, 3]}, "components": []}
        encoded = json.dumps({"formatVersion": 4, "scene": {"entities": [item]}})
        for parent in (folder, folder / "CAAssets"):
            (parent / "Custom.scene").write_text(encoded, encoding="utf8")
        error = None if x == 2.25 else f"custom scene transform or components mismatch: {item}"
        run(folder, f"transform-{x}", scene, error)


def check_children(folder):
    # Inject a failed OS call without creating a visible window.
    run(folder, "window", "import ctypes\nfrom unittest.mock import Mock\n"
        "ctypes.windll.user32.CreateWindowExW = Mock(return_value=0)\n" + WINDOW_SCRIPT,
        "window creation failed")
    log = folder / "test_output/TestSync.log"
    log.parent.mkdir()
    log.write_bytes(b"A"*100 + b"\n")
    run(folder, "sync", FLUSH_SCRIPT, data=b"Y")
    run(folder, "bad-ack", FLUSH_SCRIPT, "missing log acknowledgement", b"N")
    log.write_bytes(b"A"*99 + b"B\n")
    run(folder, "bad-log", FLUSH_SCRIPT, "unexpected log contents", b"Y")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tool", type=Path, required=True)
    parser.add_argument("--components", type=Path, required=True,
                        help="fresh output directory printed by check_scene_components.py")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        check_inputs(root, args.tool.resolve(), args.components.resolve())
        check_children(root)
    print("PASS: Python optimization checks")
