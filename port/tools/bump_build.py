#!/usr/bin/env python3
"""Increments the third component of every MARKETING_VERSION in the Apple app projects.

Run by the pre-commit hook in port/tools/git-hooks (enable once per clone with
`git config core.hooksPath port/tools/git-hooks`). Pippin 1.4.0 becomes 1.4.1,
Osprey 1.0.0 becomes 1.0.1, Peregrine 0.1 becomes 0.1.1. Every configuration line
is bumped from its own value, so targets that share a version stay in agreement.

The bump is written to the index directly (not with `git add`), so unstaged edits
to a project file are never swept into the commit; the working tree gets the same
bump. Set FV_NO_BUMP=1 to skip it for one commit.
"""
import os
import re
import subprocess
import sys

PROJECTS = [
    "port/apps/Pippin/Pippin.xcodeproj/project.pbxproj",
    "port/apps/Peregrine/Peregrine.xcodeproj/project.pbxproj",
]

VERSION_RE = re.compile(r"(MARKETING_VERSION = )(\d+)\.(\d+)(?:\.(\d+))?;")


def bump(text: str) -> str:
    """Returns `text` with each MARKETING_VERSION's third component incremented."""
    def repl(m: re.Match) -> str:
        build = int(m.group(4)) + 1 if m.group(4) is not None else 1
        return f"{m.group(1)}{m.group(2)}.{m.group(3)}.{build};"
    return VERSION_RE.sub(repl, text)


def git(*args: str, data: bytes | None = None) -> bytes:
    return subprocess.run(["git", *args], input=data, check=True,
                          capture_output=True).stdout


def bump_project(path: str) -> str | None:
    """Bumps one project in the index and the working tree; returns its new versions."""
    try:
        entry = git("ls-files", "--stage", "--", path).decode().split()
    except subprocess.CalledProcessError:
        return None
    if not entry:
        return None
    mode = entry[0]
    staged = git("show", f":{path}").decode()
    bumped = bump(staged)
    if bumped == staged:
        return None
    sha = git("hash-object", "-w", "--stdin", data=bumped.encode()).decode().strip()
    git("update-index", "--cacheinfo", f"{mode},{sha},{path}")

    # Unstaged edits in the working copy keep their own content, bumped the same way.
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            work = f.read()
        with open(path, "w", encoding="utf-8") as f:
            f.write(bumped if work == staged else bump(work))

    versions = sorted({".".join(g for g in m.groups()[1:] if g)
                       for m in VERSION_RE.finditer(bumped)})
    return ", ".join(versions)


def main() -> int:
    if os.environ.get("FV_NO_BUMP"):
        return 0
    os.chdir(git("rev-parse", "--show-toplevel").decode().strip())
    for path in PROJECTS:
        versions = bump_project(path)
        if versions:
            print(f"bump_build: {path.split('/')[2]} -> {versions}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
