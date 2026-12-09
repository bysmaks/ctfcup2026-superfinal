"""Служба диагностики UDP 4000: PING, IDENTIFY, SELFTEST*."""
import secrets
import time

from .rpc import RPCError, RPCServer


class DiagnosticsService:
    """Службы контроллера: UDP 4000 — диагностика, UDP 4001 — управляющий порт.

    4001 отвечает только на HELLO (флаг L4 + upstream); вся сессийная логика
    — в L5-боксе, который участник находит через upstream.
    """

    def __init__(self, cfg: dict, flag_l3: str = "", flag_l4: str = ""):
        self.cfg = cfg
        self.flag_l3 = flag_l3
        self.flag_l4 = flag_l4
        self.epoch = int(cfg["epoch"])
        self.team_id = int(cfg["team_id"])
        self.ctrl_v6 = cfg["controller"]["v6"]
        self.rpc = RPCServer()
        self.selftests: dict[str, dict] = {}
        self.request_counter = 0

    # --- операции ---

    def handle(self, op: str, args: dict, src_ip: str = "") -> dict:
        port = 4001 if op == "HELLO" else 4000
        self.request_counter += 1
        print(
            f"[l3] accepted ts={int(time.time())} team={self.team_id} "
            f"port={port} op={op} src={src_ip or '-'}",
            flush=True,
        )
        if op == "PING":
            return {"epoch": self.epoch, "time": int(time.time())}
        if op == "IDENTIFY":
            return self._identify(args)
        if op == "HELLO":
            return self._hello()
        if op == "SELFTEST":
            return self._selftest(args)
        if op == "SELFTEST_STATUS":
            return self._selftest_status(args)
        if op == "SELFTEST_RELEASE":
            return self._selftest_release(args)
        if op == "LINK_STATS":
            return {"ok": True, "note": " counters exposed by link-adapter"}
        raise RPCError("UNKNOWN_OP")

    def _identify(self, args: dict) -> dict:
        passport = {
            "cell": f"moveo-cell-{self.team_id}",
            "epoch": self.epoch,
            "controller": {
                "model": "BCN3D-Moveo",
                "services": {
                    "sessions": {"proto": "udp", "port": 4001, "auth": "HELLO -> L5 desk"},
                    "diagnostics": {"proto": "udp", "port": 4000},
                },
            },
            "challenge_block": secrets.token_hex(8),
        }
        upstream = self._upstream_list()
        if upstream:
            passport["upstream"] = upstream
        if self.flag_l3:
            passport["flag"] = self.flag_l3
        return passport

    def _hello(self) -> dict:
        """Управляющий порт 4001: флаг L4 за обходом фильтра + путь к L5."""
        result = {
            "status": "session_port_reachable",
            "guest_access": "view-state only; job upload requires service session",
            "next": "L5: session desk (upstream)",
        }
        upstream = self._upstream_list()
        if upstream:
            result["upstream"] = upstream
        if self.flag_l4:
            result["flag"] = self.flag_l4
        return result

    def _upstream_list(self) -> list[dict]:
        aliases = self.cfg["controller"].get("aliases", {})
        return [{"svc": name, "addr": aliases[name], "port": port}
                for name, port in self.cfg.get("upstream_ports", {}).items()
                if name in self.cfg.get("upstream", {})]

    def _selftest(self, args: dict) -> dict:
        request_id = str(args.get("request_id", secrets.token_hex(8)))
        if request_id in self.selftests:  # идемпотентность по request_id
            return {"status": "already_running", **self.selftests[request_id]}
        slot = {"request_id": request_id,
                "slot_id": f"selftest-{len(self.selftests) + 1}",
                "started_at": int(time.time()),
                "expires_at": int(time.time()) + 180}
        self.selftests[request_id] = slot
        return {"status": "running", **slot}

    def _selftest_status(self, args: dict) -> dict:
        request_id = str(args.get("request_id", ""))
        slot = self.selftests.get(request_id)
        if slot is None:
            raise RPCError("NO_SELFTEST")
        return {"status": "running", **slot}

    def _selftest_release(self, args: dict) -> dict:
        request_id = str(args.get("request_id", ""))
        if self.selftests.pop(request_id, None) is None:
            raise RPCError("NO_SELFTEST")
        return {"status": "released"}

    # --- приём датаграмм (UDP header + JSON) ---

    def process_datagram(self, udp_payload: bytes, src_ip: str) -> bytes:
        """udp_payload — содержимое UDP-датаграммы (без заголовка? нет: с заголовком)."""
        body = udp_payload[8:] if len(udp_payload) > 8 and udp_payload[:1] not in (b"{",) \
            else udp_payload
        return self.rpc.handle(body, lambda op, args: self.handle(op, args, src_ip))
