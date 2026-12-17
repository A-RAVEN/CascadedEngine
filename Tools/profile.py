"""Command-line entry point for CascadedEngine Tracy recordings."""
if __name__ == "__main__":
    from tracy_cli.cli import main
    raise SystemExit(main())
else:
    # Tools/ can precede the standard library on sys.path. Preserve cProfile's
    # normal dependency on the stdlib profile module in other Python tools.
    import runpy
    import sysconfig
    from pathlib import Path

    globals().update(runpy.run_path(str(Path(sysconfig.get_path("stdlib")) / "profile.py"), run_name="profile"))
