"""Refresh or verify the Mesh3D shader records shared by the sample and render fixtures."""
import argparse
from pathlib import Path
import subprocess

from CodeGen.shader_parameters import generate, reflect_pair, write_if_changed


ROOT = Path(__file__).resolve().parents[1]
CONTENT = ROOT / "Samples/Mesh3D/CAResources"
OUTPUT = CONTENT / "Game/SceneColor.g.cs"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo/bin")
    parser.add_argument("--check", action="store_true", help="Fail on drift without updating files")
    parser.add_argument("--output", type=Path, default=OUTPUT)
    args = parser.parse_args()
    try:
        docs = reflect_pair(args.bin / "ShaderLibraryCompiler.exe", CONTENT, "Shaders/SceneColor.slang")
        content = generate(*docs, "Cascaded.Samples.Mesh3D.Shaders", "SceneColor")
        if args.check:
            if not args.output.is_file() or args.output.read_text(encoding="utf-8") != content:
                parser.error(f'{args.output} is stale. Run python -B Tools/generate_mesh3d_parameters.py '
                             f'--bin "{args.bin}" --output "{args.output}"')
            print("Mesh3D shader parameters match both targets.")
        else:
            write_if_changed(args.output, content)
            print(f"Mesh3D shader parameters ready at {args.output}")
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
