"""Add the Git revision to both PlatformIO firmware images."""
from pathlib import Path
import subprocess

Import("env")


def git(*args: str) -> str:
    return subprocess.check_output(
        ["git", *args],
        cwd=Path(env.subst("$PROJECT_DIR")),
        text=True,
        stderr=subprocess.DEVNULL,
    ).strip()


try:
    revision = git("rev-parse", "HEAD")
    if git("status", "--porcelain", "--", "../common", "."):
        revision += "-dirty"
except (OSError, subprocess.CalledProcessError):
    revision = "unknown"

env.Append(CPPDEFINES=[("TESTER_BUILD_REVISION", env.StringifyMacro(revision))])
