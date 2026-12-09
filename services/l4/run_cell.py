"""Поднятие полного экземпляра L3+L4 в юзерспейсе (один процесс-оркестратор).

Состав: сокеты -> cell-router (+ RA-тик) -> flow-gate (C, L4_GATE_BIN)
        -> diagnostics (UDP 4000 — паспорт/флаг L3, UDP 4001 — флаг L4 + upstream).
Службы слушают backend-UDP на 127.0.0.1, флоу-гейт — единственная дверь.
Вся сессийная логика (L5) — в отдельной коробке, до неё — через upstream.
Радио-сторона подменяется FakeLink; в реальном стенде — link-adapter + nRF.
"""
import json
import os
import re
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

_HERE = Path(__file__).resolve().parent           # services/l4
for _p in (_HERE, _HERE.parent / "l3"):           # пакеты: l4/ (run_cell), l3/cell
    if str(_p) not in sys.path:
        sys.path.insert(0, str(_p))

from cell import transport
from cell.diagnostics import DiagnosticsService
from cell.env import get as env_get
from cell.env import load_env
from cell.fake_link import FakeLink
from cell.gen_addrs import gen_addrs
from cell.router import RATick, Router

BACKEND_HOST = "127.0.0.1"
_GATE_EVENT_NAMES = {"ALLOW_NEW", "ALLOW_STATE", "DROP_NO_STATE", "DROP_FOREIGN",
                     "DROP_MALFORMED", "BACKEND_SEND_FAIL", "NO_BACKEND_REPLY",
                     "RELAY_UNRESOLVED", "RESPONSE_BUILD_FAIL"}
_GATE_EVENT_RE = re.compile(r"\[flow-gate\] (\w+)")


class CellInstance:
    def __init__(self, team_id: int | None = None, epoch: int | None = None,
                 flag_l3: str = "", flag_l4: str = "",
                 gate_bin: str | None = None, ttl_sec: float = 60.0,
                 upstream: dict[str, str] | None = None,
                 run_dir: str | None = None, dotenv: tuple[str, ...] = ()):
        env = load_env(dotenv) if dotenv else load_env()
        team_id = int(team_id or int(env_get(env, "TEAM_ID") or 7))
        epoch = int(epoch or int(env_get(env, "EPOCH") or 17))
        flag_l3 = flag_l3 or (env_get(env, "FLAG_L3") or "")
        flag_l4 = flag_l4 or (env_get(env, "FLAG_L4") or "")
        gate_bin = gate_bin or env_get(env, "L4_GATE_BIN") or None
        if not gate_bin:
            raise RuntimeError("нужен бинарь фильтра: L4_GATE_BIN в .env "
                               "или аргумент gate_bin (см. L4/src/flow-gate.c)")
        if not os.access(gate_bin, os.X_OK):
            raise RuntimeError(f"бинарь фильтра не исполняем: {gate_bin}")
        if upstream is None:
            upstream = {}
            if env_get(env, "L5_UPSTREAM"):
                upstream["l5"] = env_get(env, "L5_UPSTREAM")
            if env_get(env, "L6_UPSTREAM"):
                upstream["l6"] = env_get(env, "L6_UPSTREAM")
        self.env = {"flag_l3": flag_l3, "flag_l4": flag_l4, "gate_bin": gate_bin,
                    "upstream": upstream}

        self.cfg = gen_addrs(team_id)
        self.cfg["epoch"] = epoch
        self.cfg["flow_gate"] = {"allowed_v6_src": self.cfg["radio"]["v6_prefix"],
                                 "always_allow": [4000], "ttl_sec": ttl_sec}
        self.cfg["upstream"] = upstream
        self.run_dir = run_dir or f"/tmp/moveo/cell-{team_id}"
        os.makedirs(self.run_dir, exist_ok=True)
        self.paths = {name: os.path.join(self.run_dir, f"{name}.sock")
                      for name in ("link-out", "link-in", "fg-in", "fg-back")}

        # сокеты читателей (fg-in биндит сам flow-gate)
        self.router_uplink = transport.open_unix_dgram(self.paths["link-out"], create=True)
        self.router_fgback = transport.open_unix_dgram(self.paths["fg-back"], create=True)

        self.gate_bin = gate_bin
        self.gate_events: list[dict] = []   # решения фильтра из stderr процесса
        self._gate_proc = None

        self.diag_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.diag_sock.bind((BACKEND_HOST, 4000))
        self.sess_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sess_sock.bind((BACKEND_HOST, 4001))

        self.diag = DiagnosticsService(self.cfg, flag_l3, flag_l4)

        self.router = Router(self.cfg, self.router_uplink,
                             downlink_target=self.paths["link-in"],
                             fg_target=self.paths["fg-in"],
                             fg_back=self.router_fgback)
        self.ra = RATick(self.router, self.cfg)
        # радио-сторона: в тестах FakeLink сам читает свой даунлинк; на стенде
        # link-in.sock биндит настоящий L2 (L3_LINK_EXTERNAL=1) и читает его
        self.link = FakeLink(self.paths["link-out"], self.paths["link-in"],
                             bind_downlink=not os.environ.get("L3_LINK_EXTERNAL"))

        self._threads: list[threading.Thread] = []

    # --- фоновые потоки ---

    def _spawn(self, fn, *args) -> threading.Thread:
        t = threading.Thread(target=fn, args=args, daemon=True)
        t.start()
        self._threads.append(t)
        return t

    def start(self) -> "CellInstance":
        self._gate_proc = subprocess.Popen(
            [self.gate_bin,
             "--in", self.paths["fg-in"],
             "--out", self.paths["fg-back"],
             "--src", self.cfg["controller"]["v6"],
             "--backend", BACKEND_HOST,
             "--ttl", str(int(self.cfg["flow_gate"]["ttl_sec"]))] +
            self._upstream_args(),
            stderr=subprocess.PIPE, text=True, bufsize=1)
        # ждём bind fg-in — иначе первый аплинк уйдёт в несуществующий сокет
        deadline = time.time() + 3
        while not os.path.exists(self.paths["fg-in"]):
            if time.time() > deadline or self._gate_proc.poll() is not None:
                raise RuntimeError("flow-gate не поднялся")
            time.sleep(0.02)
        self._spawn(self._read_gate_events)
        self._spawn(self.router.serve_forever)
        self._spawn(self._serve_udp, self.diag_sock, self.diag, 4000)
        self._spawn(self._serve_udp, self.sess_sock, self.diag, 4001)
        self._spawn(self.ra.serve_forever)
        return self

    def _read_gate_events(self) -> None:
        for line in self._gate_proc.stderr:
            m = _GATE_EVENT_RE.search(line)
            if m and m.group(1) in _GATE_EVENT_NAMES:
                self.gate_events.append({"event": m.group(1), "line": line.strip()})

    def _upstream_args(self) -> list[str]:
        if not self.cfg.get("upstream"):
            return []
        aliases = self.cfg["controller"]["aliases"]
        pub_ports = self.cfg["upstream_ports"]
        entries = [f"{pub_ports[name]}={target}@{aliases[name]}"
                   for name, target in self.cfg["upstream"].items()]
        return ["--upstream", ",".join(entries)]

    @staticmethod
    def _serve_udp(sock: socket.socket, service, sport: int) -> None:
        sock.settimeout(0.05)
        while True:
            try:
                data, addr = sock.recvfrom(4096)
            except (socket.timeout, TimeoutError):
                continue
            except OSError:
                return
            body = data[8:]  # UDP-заголовок, проставленный flow-gate

            def _handler(op, args, _svc=service):
                try:
                    return _svc.handle(op, args)
                except Exception as exc:            # RPCError и прочее — в протокол
                    return {"ok": False, "error": str(exc)}

            reply = service.rpc.handle(body, _handler)
            udp_reply = struct_udp(sport, addr[1], reply)
            sock.sendto(udp_reply, addr)

    def stop(self) -> None:
        self.router.stop()
        if self._gate_proc is not None:
            self._gate_proc.terminate()
            try:
                self._gate_proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self._gate_proc.kill()
        for sock in (self.diag_sock, self.sess_sock,
                     self.router_uplink, self.router_fgback):
            try:
                sock.close()
            except OSError:
                pass
        self.link.close()

    # --- утилиты тестов ---

    def events(self) -> dict:
        return {"router": self.router.events, "flow_gate": self.gate_events}


def struct_udp(sport: int, dport: int, data: bytes) -> bytes:
    import struct as _s
    return _s.pack(">HHHH", sport, dport, 8 + len(data), 0) + data


def instance_config(team_id: int, epoch: int) -> dict:
    return gen_addrs(team_id) | {"epoch": epoch}


if __name__ == "__main__":
    import signal

    cell = CellInstance().start()
    print(f"cell-{cell.cfg['team_id']} поднят (epoch={cell.cfg['epoch']}); "
          f"gate: {cell.gate_bin}; link: "
          f"{'L2 external' if os.environ.get('L3_LINK_EXTERNAL') else 'FakeLink'}; "
          f"sockets: {cell.paths}", flush=True)
    signal.signal(signal.SIGINT, lambda *_: cell.stop())
    signal.pause()
