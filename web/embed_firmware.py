"""Embed two PlatformIO DFU packages in the standalone tester HTML."""
import argparse
import base64
import gzip
from pathlib import Path
import re
import subprocess
import textwrap
from zipfile import ZipFile


def git_revision(repo_dir: Path) -> str:
    try:
        return subprocess.check_output(
            ["git", "rev-parse", "--short", "HEAD"],
            cwd=repo_dir,
            text=True,
            stderr=subprocess.DEVNULL,
        ).strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def embed(html: str, role: str, package: Path) -> str:
    with ZipFile(package) as archive:
        image = archive.read("firmware.bin")
        metadata = archive.read("firmware.dat")
    if not image or len(image) % 4 or len(metadata) != 14:
        raise ValueError(f"{package}: invalid application DFU package")

    for kind, data in (("IMAGE", image), ("INIT", metadata)):
        name = f"{role}_{kind}"
        encoded = base64.b64encode(gzip.compress(data, mtime=0)).decode("ascii")
        block = "\n".join(textwrap.wrap(encoded, width=96))
        html, count = re.subn(
            rf"^const {name} = `[^`]*`;$",
            f"const {name} = `\n{block}\n`;",
            html,
            flags=re.MULTILINE,
        )
        if count != 1:
            raise ValueError(f"Expected exactly one embedded {name} block")
    return html


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("template", "master", "target", "output"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()

    html = args.template.read_text(encoding="utf-8")
    revision = git_revision(args.template.resolve().parent)
    html = re.sub(
        r"^const PAGE_REVISION = '[^']*';$",
        f"const PAGE_REVISION = '{revision}';",
        html,
        count=1,
        flags=re.MULTILINE,
    )
    html = embed(html, "MASTER", args.master)
    html = embed(html, "TARGET", args.target)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(html, encoding="utf-8")


if __name__ == "__main__":
    main()
