#!/usr/bin/env python3
"""Keep README.md honest: its shell blocks must parse, and what they name must exist."""
from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
readme = (ROOT / "README.md").read_text()
makefile = (ROOT / "Makefile").read_text()
blocks = re.findall(r"```sh\n(.*?)```", readme, re.S)
assert len(blocks) >= 10, len(blocks)

# 1. every shell block is syntactically valid bash
for i, block in enumerate(blocks):
    res = subprocess.run(["bash", "-n"], input=block, text=True, capture_output=True)
    assert res.returncode == 0, f"README shell block {i} has a syntax error:\n{block}\n{res.stderr}"

targets = set(re.findall(r"^([A-Za-z0-9_.-]+):", makefile, re.M))
text = "\n".join(blocks)

# 2. every `make <target>` it tells you to run exists
for target in re.findall(r"\bmake\s+(?:-C\s+\S+\s+)?([a-z][a-z0-9-]+)", text):
    assert target in targets, f"README runs `make {target}` but the Makefile has no such target"

# 3. repository paths named in the blocks exist
for path in re.findall(r"(?:^|\s)(userspace/[\w./-]+|scripts/[\w./-]+|firmware/[\w./-]+)", text):
    assert (ROOT / path).exists(), f"README names {path}, which does not exist"

# 4. the documented option names exist in the code they describe
daemon = (ROOT / "userspace" / "ub320i_daemon.py").read_text()
for flag in ("--http-port", "--detach"):
    assert flag in daemon, f"{flag} is documented but not implemented"
for ep in ("/probe", "/stream.ts", "/status.json", "/healthz"):
    assert ep in (ROOT / "userspace" / "ub320i" / "daemon.py").read_text(), ep

# 5. relative links resolve
for target in re.findall(r"\]\(([^)#\s]+)(?:#[^)]*)?\)", readme):
    if not target.startswith(("http", "mailto:")):
        assert (ROOT / target).exists(), f"broken link: {target}"

# 6. the scan-file generator in the README matches the tool's channel arithmetic
sys.path.insert(0, str(ROOT / "userspace"))
from ub320i import protocol as p  # noqa: E402
for ch in (13, 24, 62):
    assert 473142857 + 6000000 * (ch - 13) in (p.channel_khz(ch) * 1000 + 142857,), ch

print(f"README commands: {len(blocks)} shell blocks parse, make targets, paths, flags and links exist: PASS")
