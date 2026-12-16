"""Cross-check offscreen captures for both backends and both viewport factories (requires Pillow)."""
import argparse
import hashlib
from pathlib import Path
import subprocess
import sys

from PIL import Image, ImageChops

from run_render_gallery import BACKENDS, BUILD, EXAMPLES, SIZES, invocation, new_folder, run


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


def capture(folder, backend, example, purpose, size):
    path = folder / f"{backend}-{example}-{purpose}/test_output/{example}-{size}.png"
    with Image.open(path) as image:
        if image.mode != "RGBA" or image.size != tuple(map(int, size.split("x"))):
            raise RuntimeError(f"Invalid PNG: {path}")
        if image.getextrema()[3] != (255, 255):
            raise RuntimeError(f"Unexpected alpha in {path}")
        return image.copy()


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


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=BUILD)
    check(parser.parse_args().build)
