#!/usr/bin/env python3
"""Point the web viewer's "Source code" link at the commit a package is built from.

AGPL-3.0 section 13 asks for the source of the running version, so a link to the
repository's latest state is not enough. Usage: set-source-link.py <packaged Web directory>
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LINK = re.compile(r'(class="sourceLink" href="https://github\.com/[\w.-]+/[\w.-]+)(?:/tree/[0-9a-f]{40})?"')


def git(*args):
    return subprocess.run(["git", "-C", str(ROOT), *args], check=True, capture_output=True, text=True).stdout.strip()


def main():
    page = Path(sys.argv[1]) / "index.html"
    if page.resolve() == ROOT / "web" / "index.html":
        sys.exit("Refusing to change the repository's own web/index.html; pass the packaged copy.")
    try:
        commit = git("rev-parse", "HEAD")
        changed = git("status", "--porcelain")
    except (OSError, subprocess.CalledProcessError):
        print("warning: not a git checkout; the source link stays on the repository page", file=sys.stderr)
        return
    text, count = LINK.subn(rf'\1/tree/{commit}"', page.read_text(encoding="utf-8"))
    if count != 1:
        sys.exit(f"Expected one source link in {page}, found {count}")
    page.write_text(text, encoding="utf-8", newline="")
    print(f"Source link: {commit}")
    if changed:
        print("warning: uncommitted changes are not in that commit; do not distribute this build", file=sys.stderr)


if __name__ == "__main__":
    main()
