"""Сборка host-бинарника flow-gate для тестов (архитектура = текущая машина).

Порядок: env FLOW_GATE_BIN -> кеш /tmp/flow-gate-host -> компиляция cc.
arm64-бинарь из public/ не годится, если машина другая — собираем из src/.
"""
import os
import subprocess
import sys
from pathlib import Path

_SRC = Path(__file__).resolve().parents[1] / "src" / "flow-gate.c"


def ensure_gate_bin() -> str:
    env = os.environ.get("FLOW_GATE_BIN")
    if env and os.access(env, os.X_OK):
        return env
    cached = "/tmp/flow-gate-host"
    if os.path.isfile(cached) and os.access(cached, os.X_OK):
        if os.path.getmtime(cached) >= os.path.getmtime(_SRC):
            return cached
    out = subprocess.run(["cc", "-O0", "-Wall", "-o", cached, str(_SRC)],
                         capture_output=True, text=True)
    if out.returncode != 0:
        print(out.stderr, file=sys.stderr)
        raise RuntimeError("не удалось собрать flow-gate для тестов (нет cc?)")
    return cached
