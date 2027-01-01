#!/usr/bin/env python3
"""End-to-end verification suite for CLI-01 (Engine Command Bus, CVar & Thin CLI).

Zero bare `assert` statements (`python -B -O` safe).
Uses an isolated temporary `CASCADED_INSTANCE_DIR` so live desktop editor instances
are never touched or polluted.
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from typing import Any

for _stream in (sys.stdout, sys.stderr):
    if hasattr(_stream, "reconfigure"):
        _stream.reconfigure(encoding="utf-8", errors="replace")

REPO_ROOT = Path(__file__).resolve().parents[1]
CASCADED_PY = REPO_ROOT / "Tools" / "cascaded.py"


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(f"FAIL: {msg}")


def run_cli(
    args: list[str],
    env: dict[str, str],
    *,
    timeout: float = 30.0,
    cli_path: Path = CASCADED_PY,
) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, "-B", str(cli_path), *args],
        cwd=str(REPO_ROOT),
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
    )


def wait_for_instance(
    env: dict[str, str],
    *,
    role: str | None = None,
    pid: int | None = None,
    timeout_s: float = 25.0,
) -> dict[str, Any]:
    deadline = time.monotonic() + timeout_s
    last_out = ""
    while time.monotonic() < deadline:
        res = run_cli(["ps", "--json"], env, timeout=10.0)
        last_out = res.stdout + res.stderr
        if res.returncode == 0:
            try:
                data = json.loads(res.stdout)
                for inst in data.get("instances", []):
                    if role and inst.get("role") != role:
                        continue
                    if pid is not None and int(inst.get("pid", 0)) != pid:
                        continue
                    return inst
            except Exception:
                pass
        time.sleep(0.25)
    raise RuntimeError(f"FAIL: Timed out waiting for {role or 'any'} instance (pid={pid}). Last ps output:\n{last_out}")


def test_native_unit_suite(bin_dir: Path) -> None:
    exe = bin_dir / "CommandBusTests.exe"
    require(exe.is_file(), f"Missing native test binary: {exe}")
    proc = subprocess.run(
        [str(exe)],
        cwd=str(bin_dir),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=60.0,
    )
    require(proc.returncode == 0, f"CommandBusTests failed (rc={proc.returncode}):\n{proc.stdout}\n{proc.stderr}")
    print("[PASS] 1/5 Native CommandBusTests passed (RAII, schema, flags, managed peek/timeout, Named Pipe RPC)")


def test_offline_manifest_and_sdk_filtering(env: dict[str, str], tmp_root: Path) -> None:
    top_help = run_cli(["--help"], env)
    require(top_help.returncode == 0, f"cascaded --help failed: {top_help.stderr}")
    for grp in ("project", "export", "profiler", "assets", "shaders", "sdk"):
        require(grp in top_help.stdout, f"Source repo --help missing offline group '{grp}'")

    # Forwarded offline subcommand --help
    for grp in ("project", "profiler", "assets"):
        r = run_cli([grp, "--help"], env)
        require(r.returncode == 0, f"cascaded {grp} --help failed (rc={r.returncode}): {r.stderr}")

    # Simulated staged read-only SDK tools/ directory: sourceRepoOnly ('sdk') must NOT be exposed
    fake_sdk_tools = tmp_root / "fake_sdk" / "tools"
    fake_sdk_tools.mkdir(parents=True, exist_ok=True)
    for name in ("cascaded.py", "cli_manifest.json", "cascaded_project.py", "profiler_cli.py"):
        shutil.copy2(REPO_ROOT / "Tools" / name, fake_sdk_tools / name)
    sdk_help = run_cli(["--help"], env, cli_path=fake_sdk_tools / "cascaded.py")
    require(sdk_help.returncode == 0, f"SDK cascaded --help failed: {sdk_help.stderr}")
    require("project" in sdk_help.stdout and "profiler" in sdk_help.stdout, "SDK help missing standard offline groups")
    require("stage_engine_sdk" not in sdk_help.stdout and "\n  sdk " not in sdk_help.stdout,
            f"SDK help must not expose sourceRepoOnly 'sdk' group:\n{sdk_help.stdout}")
    print("[PASS] 2/5 Offline manifest forwarding & sourceRepoOnly SDK filtering passed")


def test_live_editor_and_multi_instance(bin_dir: Path, build_dir: Path, env: dict[str, str], tmp_root: Path) -> None:
    editor_exe = bin_dir / "CascadedEditor.exe"
    player_exe = bin_dir / "CascadedPlayer.exe"
    require(editor_exe.is_file(), f"Missing {editor_exe}")
    require(player_exe.is_file(), f"Missing {player_exe}")

    sample_proj = REPO_ROOT / "Samples" / "PhysicsSandbox3D"
    require(sample_proj.is_dir(), f"Missing sample project: {sample_proj}")

    # Clean stripped CASCADED_* env except our isolated CASCADED_INSTANCE_DIR
    child_env = {k: v for k, v in env.items() if not k.upper().startswith("CASCADED_")}
    child_env["CASCADED_INSTANCE_DIR"] = env["CASCADED_INSTANCE_DIR"]

    ed_log = open(tmp_root / "editor_live.log", "w", encoding="utf-8")
    pl_log = open(tmp_root / "player_live.log", "w", encoding="utf-8")
    editor_proc = subprocess.Popen(
        [
            str(editor_exe),
            "--project", str(sample_proj),
            "--backend", "vulkan",
            "--headless", "500000",
            "--exec", "ui.panel.open name=command_palette",
        ],
        cwd=str(REPO_ROOT),
        env=child_env,
        stdout=ed_log,
        stderr=subprocess.STDOUT,
    )
    player_proc: subprocess.Popen[str] | None = None
    try:
        ed_inst = wait_for_instance(env, role="editor", pid=editor_proc.pid, timeout_s=30.0)
        require(Path(ed_inst["instanceFile"]).name == f"inst-{editor_proc.pid}.json",
                f"Expected inst-<pid>.json naming, got {ed_inst.get('instanceFile')}")

        # Wait briefly so editor ImGui shell binds and registers ui.panel.* + runs --exec
        deadline = time.monotonic() + 15.0
        cmd_names: set[str] = set()
        while time.monotonic() < deadline:
            r_list = run_cli(["list", "--pid", str(editor_proc.pid), "--json"], env)
            if r_list.returncode == 0:
                payload = json.loads(r_list.stdout)
                cmd_names = {c["name"] for c in payload.get("commands", [])}
                if "ui.panel.open" in cmd_names and "scene.info" in cmd_names:
                    break
            time.sleep(0.25)

        for expected_cmd in ("meta.info", "meta.list", "meta.describe", "cvar.list", "profiler.status",
                             "ui.panel.list", "ui.panel.open", "ui.panel.close", "scene.info"):
            require(expected_cmd in cmd_names, f"Editor command list missing '{expected_cmd}' (got {sorted(cmd_names)})")

        # Verify --exec opened command_palette
        r_panels = run_cli(["call", "ui.panel.list", "--pid", str(editor_proc.pid), "--json"], env)
        require(r_panels.returncode == 0, f"ui.panel.list failed: {r_panels.stdout}\n{r_panels.stderr}")
        panels_map = {p["name"]: p["open"] for p in json.loads(r_panels.stdout)["result"]["panels"]}
        require(panels_map.get("command_palette") is True, f"Expected --exec to open command_palette: {panels_map}")

        # Verify dynamic describe + call + schema validation rejection
        r_desc = run_cli(["describe", "ui.panel.open", "--pid", str(editor_proc.pid), "--json"], env)
        require(r_desc.returncode == 0, f"describe ui.panel.open failed: {r_desc.stderr}")
        desc_data = json.loads(r_desc.stdout)
        require(any(p["name"] == "name" and p["required"] for p in desc_data.get("params", [])),
                f"describe missing required 'name' param: {desc_data}")

        # Missing required param -> exit code 2 (schema validation rejected by thin CLI)
        r_bad = run_cli(["call", "ui.panel.open", "--pid", str(editor_proc.pid), "--json"], env)
        require(r_bad.returncode == 2, f"Expected rc=2 for missing required arg, got {r_bad.returncode}: {r_bad.stdout}")

        # Toggle console close -> open via thin CLI
        r_close = run_cli(["call", "ui.panel.close", "--arg", "name=console", "--pid", str(editor_proc.pid), "--json"], env)
        require(r_close.returncode == 0 and json.loads(r_close.stdout)["result"]["open"] is False,
                f"ui.panel.close failed: {r_close.stdout}")
        r_open = run_cli(["call", "ui.panel.open", "--json-args", '{"name":"console"}', "--pid", str(editor_proc.pid), "--json"], env)
        require(r_open.returncode == 0 and json.loads(r_open.stdout)["result"]["open"] is True,
                f"ui.panel.open failed: {r_open.stdout}")

        # Query native profiler.status, managed scene.info, and P6 monitor.* commands (stripped env -> gpuMemoryStatus="disabled")
        r_prof = run_cli(["call", "profiler.status", "--pid", str(editor_proc.pid), "--json"], env)
        require(r_prof.returncode == 0 and "state" in json.loads(r_prof.stdout)["result"],
                f"profiler.status failed: {r_prof.stdout}")
        r_scene = run_cli(["call", "scene.info", "--pid", str(editor_proc.pid), "--json"], env)
        require(r_scene.returncode == 0 and json.loads(r_scene.stdout)["result"]["hasScene"] is True,
                f"scene.info failed: {r_scene.stdout}")

        r_mon_open = run_cli(["call", "monitor.open", "--pid", str(editor_proc.pid), "--json"], env)
        require(r_mon_open.returncode == 0 and json.loads(r_mon_open.stdout)["result"]["open"] is True,
                f"monitor.open failed: {r_mon_open.stdout}")
        mon_snap = None
        for _ in range(25):
            r_snap = run_cli(["call", "monitor.snapshot", "--pid", str(editor_proc.pid), "--json"], env)
            if r_snap.returncode == 0:
                mon_snap = json.loads(r_snap.stdout)["result"]
                if int(mon_snap.get("sampleCount", 0)) >= 2:
                    break
            time.sleep(0.15)
        require(mon_snap is not None and int(mon_snap.get("sampleCount", 0)) >= 2,
                f"monitor.snapshot did not accumulate frames: {mon_snap}")
        require(mon_snap.get("gpuMemoryStatus") == "disabled",
                f"Stripped env must report gpuMemoryStatus=='disabled', got: {mon_snap}")
        r_mon_pause = run_cli(["call", "monitor.pause", "--pid", str(editor_proc.pid), "--json"], env)
        require(r_mon_pause.returncode == 0 and json.loads(r_mon_pause.stdout)["result"]["paused"] is True,
                f"monitor.pause failed: {r_mon_pause.stdout}")
        r_mon_close = run_cli(["call", "monitor.close", "--pid", str(editor_proc.pid), "--json"], env)
        require(r_mon_close.returncode == 0 and json.loads(r_mon_close.stdout)["result"]["open"] is False,
                f"monitor.close failed: {r_mon_close.stdout}")

        # Start a second instance: CascadedPlayer with --enable-command-bus for multi-instance discovery
        player_proc = subprocess.Popen(
            [
                str(player_exe),
                "--project", str(sample_proj),
                "--backend", "vulkan",
                "--headless", "500000",
                "--enable-command-bus",
            ],
            cwd=str(REPO_ROOT),
            env=child_env,
            stdout=pl_log,
            stderr=subprocess.STDOUT,
        )
        pl_inst = wait_for_instance(env, role="player", pid=player_proc.pid, timeout_s=30.0)
        require(pl_inst["role"] == "player", f"Expected player role: {pl_inst}")

        r_ps = run_cli(["ps", "--json"], env)
        require(r_ps.returncode == 0, f"cascaded ps failed: {r_ps.stderr}")
        ps_pids = {int(i["pid"]) for i in json.loads(r_ps.stdout)["instances"]}
        require(editor_proc.pid in ps_pids and player_proc.pid in ps_pids,
                f"Expected both editor ({editor_proc.pid}) and player ({player_proc.pid}) in ps: {ps_pids}")

        # Verify player does NOT expose EditorOnly commands
        r_plist = run_cli(["list", "--role", "player", "--json"], env)
        require(r_plist.returncode == 0, f"player list failed: {r_plist.stderr}")
        p_cmds = {c["name"] for c in json.loads(r_plist.stdout)["commands"]}
        require("ui.panel.open" not in p_cmds and "profiler.status" not in p_cmds,
                f"Player leaked EditorOnly commands: {p_cmds}")
        print("[PASS] 3/5 Live Editor + Multi-Instance Player introspection, --exec & schema validation passed")
    finally:
        for p in (player_proc, editor_proc):
            if p is not None and p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=8.0)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait(timeout=5.0)
        ed_log.close()
        pl_log.close()


def test_release_vs_development_player_export(build_dir: Path, env: dict[str, str], tmp_root: Path) -> None:
    sample_proj = REPO_ROOT / "Samples" / "PhysicsSandbox3D"
    rel_out = tmp_root / "export_release"
    dev_out = tmp_root / "export_dev"

    for profile, out_dir in (("release", rel_out), ("development", dev_out)):
        cmd = [
            sys.executable, "-B", str(REPO_ROOT / "Tools" / "export_standalone.py"),
            "--project", str(sample_proj),
            "--output", str(out_dir),
            "--build-dir", str(build_dir),
            "--backend", "vulkan",
            "--profile", profile,
            "--no-prune-assets",
        ]
        res = subprocess.run(cmd, cwd=str(REPO_ROOT), capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=180.0)
        require(res.returncode == 0, f"export ({profile}) failed:\n{res.stdout}\n{res.stderr}")
        manifest = json.loads((out_dir / "PlayerManifest.json").read_text(encoding="utf-8"))
        require(manifest.get("profile") == profile, f"PlayerManifest.json missing profile={profile}: {manifest}")

    # Launch release package -> MUST create ZERO instance files in isolated CASCADED_INSTANCE_DIR
    rel_inst_dir = tmp_root / "rel_instances"
    rel_inst_dir.mkdir(parents=True, exist_ok=True)
    rel_env = {k: v for k, v in env.items() if not k.upper().startswith("CASCADED_")}
    rel_env["CASCADED_INSTANCE_DIR"] = str(rel_inst_dir)
    rel_log = open(tmp_root / "rel_player.log", "w", encoding="utf-8")
    rel_proc = subprocess.Popen(
        [str(rel_out / "CascadedPlayer.exe"), "--headless", "120"],
        cwd=str(rel_out),
        env=rel_env,
        stdout=rel_log,
        stderr=subprocess.STDOUT,
    )
    try:
        # Poll while running to verify no pipe/instance file ever appears
        for _ in range(15):
            if rel_proc.poll() is not None:
                break
            files = list(rel_inst_dir.glob("inst-*.json"))
            require(len(files) == 0, f"Release player must NOT create instance file: {files}")
            time.sleep(0.15)
        rel_proc.wait(timeout=30.0)
        require(rel_proc.returncode == 0, f"Release player failed (rc={rel_proc.returncode})")
        require(len(list(rel_inst_dir.glob("inst-*.json"))) == 0, "Release player left instance file")
    finally:
        if rel_proc.poll() is None:
            rel_proc.kill()
        rel_log.close()

    # Launch development package -> MUST auto-enable CommandBus from PlayerManifest.json profile="development"
    dev_inst_dir = tmp_root / "dev_instances"
    dev_inst_dir.mkdir(parents=True, exist_ok=True)
    dev_env = dict(env)
    dev_env["CASCADED_INSTANCE_DIR"] = str(dev_inst_dir)
    dev_child_env = {k: v for k, v in env.items() if not k.upper().startswith("CASCADED_")}
    dev_child_env["CASCADED_INSTANCE_DIR"] = str(dev_inst_dir)
    dev_log = open(tmp_root / "dev_player.log", "w", encoding="utf-8")
    dev_proc = subprocess.Popen(
        [str(dev_out / "CascadedPlayer.exe"), "--headless", "500000"],
        cwd=str(dev_out),
        env=dev_child_env,
        stdout=dev_log,
        stderr=subprocess.STDOUT,
    )
    try:
        inst = wait_for_instance(dev_env, role="player", pid=dev_proc.pid, timeout_s=25.0)
        require("DevOnly" in inst.get("capabilities", []), f"Development player missing DevOnly capability: {inst}")
    finally:
        if dev_proc.poll() is None:
            dev_proc.terminate()
            try:
                dev_proc.wait(timeout=8.0)
            except subprocess.TimeoutExpired:
                dev_proc.kill()
        dev_log.close()
    print("[PASS] 4/5 Release (zero pipe) vs Development (auto-enabled pipe) PlayerManifest profile gating passed")


def test_managed_game_script_cvar_and_hot_reload(build_dir: Path, env: dict[str, str], tmp_root: Path) -> None:
    """Stage a real Engine SDK, create a standalone project, register a managed command + CVar
    from GameScripts, verify single side-effect execution (no double-call), CVar get/set,
    and version-isolated hot reload."""
    sdk_dir = tmp_root / "engine_sdk"
    config = "Debug" if "debug" in build_dir.name.lower() else "RelWithDebInfo"
    stage_res = subprocess.run(
        [sys.executable, "-B", str(REPO_ROOT / "Tools" / "stage_engine_sdk.py"),
         "--build-dir", str(build_dir), "--output", str(sdk_dir), "--config", config],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=180.0,
    )
    require(stage_res.returncode == 0, f"stage_engine_sdk failed:\n{stage_res.stdout}\n{stage_res.stderr}")
    sdk_cli = sdk_dir / "tools" / "cascaded.py"
    require(sdk_cli.is_file() and (sdk_dir / "tools" / "cascaded.cmd").is_file() and (sdk_dir / "tools" / "cli_manifest.json").is_file(),
            f"Staged SDK missing cascaded CLI files in {sdk_dir / 'tools'}")
    sdk_help = run_cli(["--help"], env, cli_path=sdk_cli)
    require(sdk_help.returncode == 0 and "\n  sdk " not in sdk_help.stdout,
            f"Staged SDK cascaded --help should omit sourceRepoOnly sdk group:\n{sdk_help.stdout}")

    proj_dir = tmp_root / "cmd_game_proj"
    create_res = subprocess.run(
        [sys.executable, "-B", str(sdk_dir / "tools" / "cascaded_project.py"),
         "new", "--name", "CmdGameProj", "--template", "empty", "--engine-sdk", str(sdk_dir), str(proj_dir)],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=60.0,
    )
    require(create_res.returncode == 0, f"cascaded_project new failed:\n{create_res.stdout}\n{create_res.stderr}")

    game_cs = proj_dir / "CAResources" / "Game" / "GameProject.cs"
    require(game_cs.is_file(), f"Expected GameProject.cs in empty template: {game_cs}")

    v1_source = """using System.Text.Json;
using Scripting.Managed;

namespace CmdGameProj;

public sealed class GameEntry : IGameScript
{
    private int _counter;

    public void OnEngineReady()
    {
        EngineCommands.Register(
            "game.inc",
            "Increment counter once and return value",
            _ => EngineCommandResult.SuccessObject(new { version = 1, count = ++_counter }),
            EngineCommandFlags.Mutating);
        EngineCommands.Register(
            "game.only_v1",
            "V1-only command",
            _ => EngineCommandResult.SuccessObject(new { ok = true }),
            EngineCommandFlags.ReadOnly);
        EngineCommands.RegisterCVar(
            "game.speed",
            "double",
            "1.25",
            "Player movement speed");
    }

    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}
"""
    game_cs.write_text(v1_source, encoding="utf-8")

    # Attach demo.spinner (defined in v2 hot-reload) to Main.scene BEFORE editor opens it;
    # v5 lossless script preservation keeps the attachment until v2 activates it for P6 Play attribution.
    main_scene = proj_dir / "CAAssets" / "Scenes" / "Main.scene"
    if main_scene.is_file():
        sc = json.loads(main_scene.read_text(encoding="utf-8"))
        sc["formatVersion"] = 5
        ents = sc.get("scene", {}).get("entities", [])
        if not ents:
            ents.append({
                "id": "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee",
                "name": "SpinnerEntity",
                "transform": {"position": [0, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]},
                "components": [],
                "meshRenderer": None,
            })
            sc.setdefault("scene", {})["entities"] = ents
        ents[0]["scripts"] = [{"id": "demo.spinner", "enabled": True, "fields": {}}]
        main_scene.write_text(json.dumps(sc, indent=2), encoding="utf-8")

    # Build initial GameScripts.dll using staged SDK
    build_res = subprocess.run(
        [sys.executable, "-B", str(sdk_dir / "tools" / "cascaded_project.py"),
         "build", "--engine-sdk", str(sdk_dir), str(proj_dir)],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=120.0,
    )
    require(build_res.returncode == 0, f"Initial project build failed:\n{build_res.stdout}\n{build_res.stderr}")

    inst_dir = tmp_root / "game_reload_instances"
    inst_dir.mkdir(parents=True, exist_ok=True)
    test_env = dict(env)
    test_env["CASCADED_INSTANCE_DIR"] = str(inst_dir)
    child_env = {k: v for k, v in env.items() if not k.upper().startswith("CASCADED_")}
    child_env["CASCADED_INSTANCE_DIR"] = str(inst_dir)

    game_ed_log = open(tmp_root / "game_reload_editor.log", "w", encoding="utf-8")
    editor_proc = subprocess.Popen(
        [
            str(sdk_dir / "bin" / "CascadedEditor.exe"),
            "--project", str(proj_dir),
            "--backend", "vulkan",
            "--headless", "500000",
        ],
        cwd=str(REPO_ROOT),
        env=child_env,
        stdout=game_ed_log,
        stderr=subprocess.STDOUT,
    )
    try:
        wait_for_instance(test_env, role="editor", pid=editor_proc.pid, timeout_s=30.0)

        # Wait until game.inc is registered
        deadline = time.monotonic() + 15.0
        while time.monotonic() < deadline:
            r = run_cli(["list", "--prefix", "game.", "--pid", str(editor_proc.pid), "--json"], test_env)
            if r.returncode == 0 and any(c["name"] == "game.inc" for c in json.loads(r.stdout).get("commands", [])):
                break
            time.sleep(0.25)

        # Call game.inc ONCE -> count MUST be 1 (never 2 from double-call hazard!)
        r_inc1 = run_cli(["call", "game.inc", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_inc1.returncode == 0, f"game.inc failed: {r_inc1.stdout}\n{r_inc1.stderr}")
        d1 = json.loads(r_inc1.stdout)["result"]
        require(d1.get("version") == 1 and d1.get("count") == 1, f"Expected version=1 count=1, got {d1}")

        # Managed CVar read + write
        r_cv1 = run_cli(["call", "cvar.get", "--arg", "name=game.speed", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_cv1.returncode == 0 and abs(float(json.loads(r_cv1.stdout)["result"]["value"]) - 1.25) < 1e-6,
                f"cvar.get game.speed failed: {r_cv1.stdout}")
        r_cv_set = run_cli(
            ["call", "cvar.set", "--json-args", '{"name":"game.speed","value":3.5}', "--pid", str(editor_proc.pid), "--json"],
            test_env,
        )
        require(r_cv_set.returncode == 0 and abs(float(json.loads(r_cv_set.stdout)["result"]["value"]) - 3.5) < 1e-6,
                f"cvar.set game.speed failed: {r_cv_set.stdout}")

        # Trigger live hot reload to v2 (keeps game.inc, removes game.only_v1, adds game.only_v2)
        v2_source = """using System.Diagnostics;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace CmdGameProj;

[EntityScript("demo.spinner")]
public sealed class SpinnerBehavior : EntityBehavior
{
    public override void OnUpdate(GameUpdateContext update)
    {
        long target = Stopwatch.GetTimestamp() + (long)(Stopwatch.Frequency * 0.0005);
        while (Stopwatch.GetTimestamp() < target) { }
    }
}

public sealed class GameEntry : IGameScript
{
    private int _counter;

    public void OnEngineReady()
    {
        EngineCommands.Register(
            "game.inc",
            "Increment counter once (v2)",
            _ => EngineCommandResult.SuccessObject(new { version = 2, count = ++_counter }),
            EngineCommandFlags.Mutating);
        EngineCommands.Register(
            "game.only_v2",
            "V2-only command",
            _ => EngineCommandResult.SuccessObject(new { ok = true }),
            EngineCommandFlags.ReadOnly);
        EngineCommands.Register(
            "game.slow",
            "Intentionally slow command for CLI timeout (rc=5) verification",
            _ =>
            {
                System.Threading.Thread.Sleep(600);
                return EngineCommandResult.SuccessObject(new { slept = true });
            },
            EngineCommandFlags.ReadOnly);
        EngineCommands.RegisterCVar(
            "game.speed",
            "double",
            "2.5",
            "Player movement speed v2");
    }

    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}
"""
        game_cs.write_text(v2_source, encoding="utf-8")

        # Wait for editor live script hot-reload to activate v2
        deadline = time.monotonic() + 30.0
        reloaded = False
        while time.monotonic() < deadline:
            r_list = run_cli(["list", "--prefix", "game.", "--pid", str(editor_proc.pid), "--json"], test_env)
            if r_list.returncode == 0:
                names = {c["name"] for c in json.loads(r_list.stdout).get("commands", [])}
                if "game.only_v2" in names and "game.only_v1" not in names:
                    reloaded = True
                    break
            time.sleep(0.5)
        require(reloaded, "Timed out waiting for hot-reload to replace game.only_v1 with game.only_v2")

        r_inc2 = run_cli(["call", "game.inc", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_inc2.returncode == 0, f"v2 game.inc failed: {r_inc2.stdout}")
        d2 = json.loads(r_inc2.stdout)["result"]
        require(d2.get("version") == 2 and d2.get("count") == 1, f"Expected v2 count=1 after reload, got {d2}")

        r_old = run_cli(["call", "game.only_v1", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_old.returncode != 0, f"Retired v1 command should fail, got rc=0: {r_old.stdout}")

        r_cv2 = run_cli(["call", "cvar.get", "--arg", "name=game.speed", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_cv2.returncode == 0 and abs(float(json.loads(r_cv2.stdout)["result"]["value"]) - 2.5) < 1e-6,
                f"Expected v2 CVar default 2.5 after reload, got: {r_cv2.stdout}")

        # Thin CLI timeout exit code 5 (E_CMD_TIMEOUT) end-to-end verification
        r_to = run_cli(["call", "game.slow", "--timeout-ms", "150", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_to.returncode == 5, f"Expected CLI timeout rc=5, got rc={r_to.returncode}: {r_to.stdout}\n{r_to.stderr}")
        to_data = json.loads(r_to.stdout)
        require(to_data.get("errorCode") == "E_CMD_TIMEOUT", f"Expected E_CMD_TIMEOUT, got: {to_data}")

        # Adversarial CLI validation: invalid --timeout-ms <= 0 and unpaired UTF-16 surrogate -> rc=2 (no traceback!)
        r_bad_to = run_cli(["call", "meta.info", "--timeout-ms", "0", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_bad_to.returncode == 2 and "E_CMD_INVALID_ARGS" in r_bad_to.stdout,
                f"Expected rc=2 for --timeout-ms 0, got rc={r_bad_to.returncode}: {r_bad_to.stdout}")
        r_surr = run_cli(["call", "meta.describe", "--json-args", '{"name":"\\uD800"}', "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_surr.returncode == 2 and "E_CMD_INVALID_ARGS" in r_surr.stdout and "Traceback" not in r_surr.stderr,
                f"Expected clean rc=2 for unpaired surrogate, got rc={r_surr.returncode}: {r_surr.stdout}\n{r_surr.stderr}")

        # Adversarial profiler.start checks: negative maxBytes rejected (no unsigned wrap) + Windows backslash path unescaped cleanly
        r_neg_max = run_cli(["call", "profiler.start", "--json-args", '{"maxBytes":-1}', "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_neg_max.returncode == 2 and "E_CMD_INVALID_ARGS" in r_neg_max.stdout,
                f"Expected rc=2 for maxBytes=-1, got rc={r_neg_max.returncode}: {r_neg_max.stdout}")
        win_capf = str(tmp_root / "win_path_trace.capf")
        r_pstart = run_cli(
            ["call", "profiler.start", "--json-args", json.dumps({"path": win_capf, "maxBytes": 4194304}), "--pid", str(editor_proc.pid), "--json"],
            test_env,
        )
        require(r_pstart.returncode == 0, f"profiler.start with Windows path failed: {r_pstart.stdout}\n{r_pstart.stderr}")
        pstart_res = json.loads(r_pstart.stdout)["result"]
        require(pstart_res.get("capfPath") == win_capf, f"Windows capfPath was corrupted: got {pstart_res.get('capfPath')!r} expected {win_capf!r}")
        r_pstop = run_cli(["call", "profiler.stop", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_pstop.returncode == 0, f"profiler.stop failed: {r_pstop.stdout}")

        # P6 live Play-mode EntityBehavior attribution verification via monitor.open + scene.play + monitor.snapshot
        r_mopen = run_cli(["call", "monitor.open", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_mopen.returncode == 0, f"monitor.open failed: {r_mopen.stdout}")
        r_play = run_cli(["call", "scene.play", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(r_play.returncode == 0, f"scene.play failed: {r_play.stdout}")
        beh_found = None
        beh_deadline = time.monotonic() + 15.0
        while time.monotonic() < beh_deadline:
            r_snap = run_cli(["call", "monitor.snapshot", "--pid", str(editor_proc.pid), "--json"], test_env)
            if r_snap.returncode == 0:
                beh_list = json.loads(r_snap.stdout)["result"].get("behaviors", [])
                for b in beh_list:
                    if b.get("scriptId") == "demo.spinner" and float(b.get("durationMs", 0.0)) > 0.0:
                        beh_found = b
                        break
                if beh_found is not None:
                    break
            time.sleep(0.2)
        _ = run_cli(["call", "scene.stop", "--pid", str(editor_proc.pid), "--json"], test_env)
        require(beh_found is not None, "P6 live Play-mode monitor.snapshot did not capture demo.spinner EntityBehavior timing")
        print(f"[PASS] 5/5 Managed GameScript single-exec, CVar, hot-reload & live Play EntityBehavior attribution passed ({beh_found['scriptId']} {beh_found['durationMs']:.3f}ms)")
    finally:
        if editor_proc.poll() is None:
            editor_proc.terminate()
            try:
                editor_proc.wait(timeout=8.0)
            except subprocess.TimeoutExpired:
                editor_proc.kill()
        game_ed_log.close()


def test_p6_gpu_memory_stats_enabled(bin_dir: Path, env: dict[str, str], tmp_root: Path) -> None:
    """Verify P6 EngineStatsMonitor reports real non-zero VRAM readouts when CASCADED_GPU_MEMORY_STATS=1."""
    mem_inst_dir = tmp_root / "p6_gpumem_instances"
    mem_inst_dir.mkdir(parents=True, exist_ok=True)
    test_env = dict(env)
    test_env["CASCADED_INSTANCE_DIR"] = str(mem_inst_dir)
    child_env = {k: v for k, v in env.items() if not k.upper().startswith("CASCADED_")}
    child_env["CASCADED_INSTANCE_DIR"] = str(mem_inst_dir)
    child_env["CASCADED_GPU_MEMORY_STATS"] = "1"

    logf = open(tmp_root / "p6_gpumem_editor.log", "w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(bin_dir / "CascadedEditor.exe"),
            "--project", str(REPO_ROOT / "Samples" / "PhysicsSandbox3D"),
            "--backend", "vulkan",
            "--headless", "500000",
            "--exec", "monitor.open",
        ],
        cwd=str(REPO_ROOT),
        env=child_env,
        stdout=logf,
        stderr=subprocess.STDOUT,
    )
    try:
        wait_for_instance(test_env, role="editor", pid=proc.pid, timeout_s=30.0)
        snap = None
        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline:
            r = run_cli(["call", "monitor.snapshot", "--pid", str(proc.pid), "--json"], test_env)
            if r.returncode == 0:
                snap = json.loads(r.stdout)["result"]
                if snap.get("open") is True and snap.get("gpuMemoryStatus") == "ok":
                    mem = snap.get("gpuMemory", {})
                    if int(mem.get("allocatedBytes", 0)) > 0 or int(mem.get("usageBytes", 0)) > 0:
                        break
            time.sleep(0.25)
        require(snap is not None and snap.get("gpuMemoryStatus") == "ok",
                f"Expected gpuMemoryStatus=='ok' with CASCADED_GPU_MEMORY_STATS=1, got: {snap}")
        mem = snap.get("gpuMemory", {})
        require(int(mem.get("allocatedBytes", 0)) > 0 or int(mem.get("usageBytes", 0)) > 0,
                f"Expected non-zero VRAM bytes with CASCADED_GPU_MEMORY_STATS=1, got: {mem}")
        print(f"[PASS] 6/6 P6 monitor.snapshot with CASCADED_GPU_MEMORY_STATS=1 returned real VRAM ({mem.get('allocatedBytes')} alloc / {mem.get('usageBytes')} usage)")
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=8.0)
            except subprocess.TimeoutExpired:
                proc.kill()
        logf.close()


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify CLI-01 Command Bus, CVar & Thin CLI")
    parser.add_argument("--build-dir", default="out/build/x64-debug", help="Build directory containing bin/")
    args = parser.parse_args()

    build_dir = (REPO_ROOT / args.build_dir).resolve()
    bin_dir = build_dir / "bin"
    require(bin_dir.is_dir(), f"Build bin directory not found: {bin_dir}")

    with tempfile.TemporaryDirectory(prefix="cascaded_cli01_test_") as tmp_str:
        tmp_root = Path(tmp_str)
        inst_dir = tmp_root / "instances"
        inst_dir.mkdir(parents=True, exist_ok=True)
        env = dict(os.environ)
        env["CASCADED_INSTANCE_DIR"] = str(inst_dir)

        test_native_unit_suite(bin_dir)
        test_offline_manifest_and_sdk_filtering(env, tmp_root)
        test_live_editor_and_multi_instance(bin_dir, build_dir, env, tmp_root)
        test_release_vs_development_player_export(build_dir, env, tmp_root)
        test_managed_game_script_cvar_and_hot_reload(build_dir, env, tmp_root)
        test_p6_gpu_memory_stats_enabled(bin_dir, env, tmp_root)

    print("ALL CLI-01 CHECKS PASSED.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
