"""Cross-check offscreen captures for both backends and both viewport factories (requires Pillow)."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
import time

from PIL import Image, ImageChops

from run_render_gallery import BACKENDS, BUILD, ECS_STATES, EXAMPLES, SIZES, invocation, new_folder, run


def check_launch(build):
    for args in (["--window"], ["--example", "unknown"], ["--example", "texture", "--window", "--purpose", "preview"]):
        bad = subprocess.run([sys.executable, "-B", Path(__file__).with_name("run_render_gallery.py"), *args],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=10)
        if bad.returncode != 2 or b"Gallery output:" in bad.stdout:
            raise RuntimeError(f"Invalid gallery selection was not rejected: {args}")
    for live in (False, True):
        args, env = invocation(build, "vulkan", "triangle", "game", live)
        if (("--headless" in args) == live or ("CASCADED_TEST_OFFSCREEN" in env) == live
                or (env.get("CASCADED_GALLERY_WINDOW") == "1") != live):
            raise RuntimeError("Invalid gallery window selection")


def check_window(build, backend, folder):
    """Exercise the actual managed window and its close path on an interactive Windows desktop."""
    import ctypes
    from ctypes import wintypes as w
    from gpu_window_watch import bind, user, window_thread

    callback = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    windows = bind(user, "EnumWindows", w.BOOL, callback, w.LPARAM)
    visible = bind(user, "IsWindowVisible", w.BOOL, w.HWND)
    title = bind(user, "GetWindowTextW", ctypes.c_int, w.HWND, w.LPWSTR, ctypes.c_int)
    post = bind(user, "PostMessageW", w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
    command, env = invocation(build, backend, "triangle", "game", True)
    folder.mkdir()
    log = folder / "host.log"
    with log.open("wb") as output:
        process = subprocess.Popen(command, env=env, cwd=folder, stdout=output, stderr=subprocess.STDOUT)
        try:
            found = []

            @callback
            def collect(hwnd, _):
                pid = w.DWORD()
                window_thread(hwnd, ctypes.byref(pid))
                if pid.value == process.pid and visible(hwnd):
                    name = ctypes.create_unicode_buffer(128)
                    title(hwnd, name, len(name))
                    if name.value == "C# 场景窗口":
                        found.append(hwnd)
                return True

            deadline = time.monotonic() + 30
            while process.poll() is None and time.monotonic() < deadline:
                found.clear()
                windows(collect, 0)
                if len(found) == 1 and b"Tick #3" in log.read_bytes():
                    if not post(found[0], 0x0010, 0, 0):  # WM_CLOSE
                        raise ctypes.WinError(ctypes.get_last_error())
                    if process.wait(timeout=10) == 0:
                        print(f"PASS {backend} game window opened, ticked and closed", flush=True)
                        return
                    break
                time.sleep(0.1)
            raise RuntimeError(f"{backend} game window failed, see {log}")
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()


def capture(folder, backend, example, purpose, size):
    path = folder / f"{backend}-{example}-{purpose}/test_output/{example}-{size}.png"
    with Image.open(path) as image:
        if image.mode != "RGBA" or image.size != tuple(map(int, size.split("x"))):
            raise RuntimeError(f"Invalid PNG: {path}")
        if image.getextrema()[3] != (255, 255):
            raise RuntimeError(f"Unexpected alpha in {path}")
        return image.copy()


def check_ecs(folder, order):
    rows = (folder / "ecs.txt").read_text(encoding="utf8").splitlines()
    if [r.split("|")[0] for r in rows] != list(ECS_STATES):
        raise RuntimeError(f"Missing, duplicate or out-of-order ECS frame: {folder}")
    frames = {}
    first_slot = rows[0].split("|")[2]
    keys = list(map(str, range(1, 10)))
    if order == "reverse":
        keys.reverse()
    for row in rows:
        state, creation, slot, hits, draws, outlines, errors, rgb = row.split("|")
        swapped = state in ("swap", "mark", "unmark")
        changed = state in ("shared", "tint", "clear", "stale")
        stale = state == "stale"
        expected = ["standard:2", "standard:5", "standard:9", "foliage:3", "foliage:9", "inline:4",
                    "foliage:1" if swapped else "standard:1"]
        if (slot != first_slot or creation.split(",") != keys
                or sorted(hits.split(",")) != sorted(expected)
                or sorted(draws.split(",")) != (["1", "2", "4"] if stale else ["1", "2", "3", "4"])
                or sorted(outlines.split(",")) != (["1", "2", "3"] if state == "mark" else ["2", "3"])
                or sorted(errors.split(",")) != (["conflict:9", "stale-foliage:3"] if stale else ["conflict:9"])
                or rgb != ("0,0,1" if changed else "1,0,0")):
            raise RuntimeError(f"Unexpected ECS matches, multiplicity, diagnostics or shared value: {folder} {row}")

        size = (400 if state == "small" else 640, 400)
        with Image.open(folder / f"test_output/ecs-{state}.png") as image:
            if image.mode != "RGBA" or image.size != size or image.getextrema()[3] != (255, 255):
                raise RuntimeError(f"Bad image: {folder} {state}")
            frames[state] = image.copy()
        image = frames[state]
        colors = ["G" if swapped else "B" if changed else "R",
                  "B" if changed and state != "tint" else "R", "-" if stale else "G", "RG"]
        background = image.getpixel((1, 1))
        if max(abs(a-b) for a, b in zip(background, (10, 18, 33, 255))) > 1:
            raise RuntimeError(f"Bad clear color: {folder} {state} {background}")
        for i, channels in enumerate(colors):
            x = (2 * i + 1) * size[0] // 8
            pixel = image.getpixel((x, 200))
            if channels == "-":
                valid = pixel == background
            else:
                valid = all(v > 130 if c in channels else v < 40 for c, v in zip("RGB", pixel))
            if not valid or any(image.getpixel((x, y)) != background for y in (80, 320)):
                raise RuntimeError(f"Wrong surface or leaked control: {folder} {state} {i+1} {pixel}")
    for before, after in (("base", "restored"), ("swap", "mark"), ("mark", "unmark"),
                          ("base", "reset"), ("shared", "clear")):
        if frames[before].tobytes() != frames[after].tobytes():
            raise RuntimeError(f"Unexpected visual change: {folder} {before} -> {after}")
    return frames


def check_routes(build, folder):
    reference = {}
    for order in ("forward", "reverse"):
        target = folder / order
        target.mkdir()
        for backend in BACKENDS:
            for purpose in ("game", "preview"):
                run(build, backend, "ecs", purpose, False, target, order)
                frames = check_ecs(target / f"{backend}-ecs-{purpose}", order)
                for state, pixels in frames.items():
                    original = reference.setdefault((backend, state), pixels)
                    if original.tobytes() != pixels.tobytes():
                        raise RuntimeError(f"Order or viewport changed {backend} {state}")
                print(f"PASS ECS {order} {backend} {purpose} {len(frames)} states", flush=True)
    for state in ECS_STATES:
        delta = ImageChops.difference(*(reference[b, state] for b in BACKENDS))
        if max(high for _, high in delta.getextrema()) > 1:
            raise RuntimeError(f"ECS backend mismatch: {state}")


def check(build):
    check_launch(build)
    folder = new_folder()
    print(folder, flush=True)
    for example in EXAMPLES:
        for backend in BACKENDS:
            for purpose in ("game", "preview"):
                run(build, backend, example, purpose, False, folder)
        for size in SIZES:
            images = []
            for backend in BACKENDS:
                game = capture(folder, backend, example, "game", size)
                preview = capture(folder, backend, example, "preview", size)
                if game.tobytes() != preview.tobytes():
                    raise RuntimeError(f"Different viewport pixels: {example} {size} {backend}")
                images.append(game)
            delta = ImageChops.difference(*images)
            peak = max(high for low, high in delta.getextrema())
            changed = sum(bool(byte) for byte in delta.tobytes())
            if peak > 1 or (example == "texture" and changed):
                raise RuntimeError(f"Backend mismatch: {example} {size}, maximum delta {peak}")
            hashes = [hashlib.sha256(img.tobytes()).hexdigest() for img in images]
            print(f"PASS {example} {size} peak={peak} changedChannels={changed}", *hashes, flush=True)
    check_routes(build, folder)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=BUILD)
    parser.add_argument("--window", action="store_true", help="Also open and close each backend's game window")
    args = parser.parse_args()
    check(args.build)
    if args.window:
        results = new_folder()
        for backend in BACKENDS:
            check_window(args.build, backend, results / backend)
