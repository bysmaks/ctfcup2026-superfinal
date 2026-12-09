#!/usr/bin/env python3
"""Симулятор armd (angular G-code TCP :9000) для локальной разработки L7.

Зеркалит поведение живого арmd на орандже (см. L7/docs/armd-protocol.md):
баннер при подключении, `ok`/`error:` на каждую команду, M114 выдаёт позу.
Движения мгновенные (без физики). На закрытие гриппера (M5) печатает
[BTN]-событие — это маркер «кнопка нажата» для референс-решения.

Запуск:  python armd_sim.py [--port 9000]
"""

from __future__ import annotations

import argparse
import socketserver
import threading
import time

BANNER = (
    "; ArmCTF angular G-code TCP ready "
    "(X=base A=shoulder Z=elbow Y=wrist deg; "
    "G0/G1/G28/G90/G91/G92/G4/M3/M5/M17/M18/M114/M112)"
)

CLAW_OPEN = 100.0
CLAW_CLOSED = 0.0


class ArmState:
    """Состояние руки симулятора, защищённое блокировкой.

    RLock: методы состояния вызываются внутри уже захваченного execute().
    """

    def __init__(self) -> None:
        self.lock = threading.RLock()
        self.pos = {"X": 0.0, "A": 0.0, "Z": 0.0, "Y": 0.0}
        self.claw = CLAW_OPEN
        self.absolute = True
        self.drivers = False
        self.estop = False

    def apply_move(self, target: dict[str, float]) -> None:
        with self.lock:
            for axis, value in target.items():
                self.pos[axis] = self.pos[axis] + value if self.absolute else value
                self.pos[axis] = max(-180.0, min(180.0, self.pos[axis]))

    def snapshot(self) -> str:
        with self.lock:
            return (
                f"X:{self.pos['X']:.2f} A:{self.pos['A']:.2f} "
                f"Z:{self.pos['Z']:.2f} Y:{self.pos['Y']:.2f} "
                f"CLAW:{self.claw:g}"
            )

    def log(self, message: str) -> None:
        print(f"[armd-sim] {message}", flush=True)


STATE = ArmState()


def parse_command(line: str) -> tuple[str, dict[str, float], float]:
    """Разобрать строку gcode: команда, словарь осей, параметр P.

    Возвращает (code, axes, p_value). Бросает ValueError при мусоре.
    """
    parts = line.split()
    code = parts[0].upper()
    axes: dict[str, float] = {}
    p_value = 0.0
    for token in parts[1:]:
        key, sep, raw = token.partition(":")
        if not sep:
            key, sep, raw = token[0], "=", token[1:]
        if not sep or not raw:
            raise ValueError(f"bad token {token!r}")
        value = float(raw)
        if key == "P":
            p_value = value
        elif key in ("X", "A", "Z", "Y"):
            axes[key] = value
        elif key == "F":
            continue
        else:
            raise ValueError(f"unknown arg {key!r}")
    return code, axes, p_value


def execute(line: str) -> str:
    """Исполнить одну команду gcode, вернуть строку ответа."""
    code, axes, p_value = parse_command(line)

    with STATE.lock:
        if code == "M112":
            STATE.estop = True
            return "ok"
        if STATE.estop and code in ("G0", "G1", "G28"):
            return "error: estop active"

        if code in ("G0", "G1"):
            if not axes:
                return "error: no axes given"
            STATE.apply_move(axes)
            STATE.log(f"move {axes}")
            return "ok"
        if code == "G28":
            STATE.pos = dict.fromkeys(("X", "A", "Z", "Y"), 0.0)
            STATE.log("home G28")
            return "ok"
        if code == "G90":
            STATE.absolute = True
            return "ok"
        if code == "G91":
            STATE.absolute = False
            return "ok"
        if code == "G92":
            for axis, value in axes.items():
                STATE.pos[axis] = value
            return "ok"
        if code == "G4":
            time.sleep(min(p_value / 1000.0, 10.0))
            return "ok"
        if code == "M3":
            STATE.claw = CLAW_OPEN
            STATE.log("claw open 100")
            return "ok"
        if code == "M5":
            STATE.claw = CLAW_CLOSED
            STATE.log("claw closed 0")
            print("[BTN] claw closed -> BUTTON PRESSED", flush=True)
            return "ok"
        if code == "M17":
            STATE.drivers = True
            STATE.estop = False
            return "ok"
        if code == "M18":
            STATE.drivers = False
            return "ok"
        if code == "M114":
            return STATE.snapshot()
        return f"error: unknown command {code}"


class GcodeHandler(socketserver.StreamRequestHandler):
    """Обработчик TCP-сессии: баннер + построчное исполнение."""

    def handle(self) -> None:
        peer = self.client_address[0]
        STATE.log(f"connection from {peer}")
        self.wfile.write((BANNER + "\n").encode())
        self.wfile.flush()
        try:
            for raw in self.rfile:
                line = raw.decode(errors="replace").strip()
                if not line:
                    continue
                if "\x00" in line:
                    break
                STATE.log(f"recv {line!r} from {peer}")
                try:
                    reply = execute(line)
                except ValueError as exc:
                    reply = f"error: cannot parse: {line}"
                    STATE.log(f"parse failure ({exc})")
                self.wfile.write((reply + "\n").encode())
                if not reply.startswith(("ok", "error:")):
                    self.wfile.write(b"ok\n")
                self.wfile.flush()
        except BrokenPipeError:
            STATE.log(f"client {peer} dropped connection")
        STATE.log(f"connection closed for {peer}")


class GcodeServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


def main() -> None:
    parser = argparse.ArgumentParser(description="armd gcode simulator")
    parser.add_argument("--port", type=int, default=9000)
    args = parser.parse_args()

    STATE.log(f"listening on 0.0.0.0:{args.port}")
    with GcodeServer(("0.0.0.0", args.port), GcodeHandler) as server:
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            server.shutdown()


if __name__ == "__main__":
    main()
