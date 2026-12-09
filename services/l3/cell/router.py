"""Юзерспейс cell-router: политика, ICMP/NS, диспетчеризация."""
import ipaddress
import socket
import struct
import threading
import time

from . import icmp6
from . import transport


class RouterPolicy:
    def __init__(self, cfg: dict):
        self.v4_src = ipaddress.ip_network(cfg["radio"]["v4_net"])
        self.v6_src = ipaddress.ip_network(cfg["radio"]["v6_prefix"])
        self.ctrl_v4 = ipaddress.ip_address(cfg["controller"]["v4"])
        self.ctrl_v4_net = ipaddress.ip_network(
            f'{cfg["controller"]["v4"]}/24', strict=False)
        self.ctrl_v6 = ipaddress.ip_address(cfg["controller"]["v6"])
        self.ctrl_v6_prefix = ipaddress.ip_network(cfg["controller"]["v6_prefix"])
        self.gw_v4 = ipaddress.ip_address(cfg["radio"]["v4_gateway"])
        self.gw_v6 = f'{cfg["radio"]["router_linklocal"]}'
        self.ra = cfg.get("ra", {"interval_sec": 15, "lifetime_sec": 180})


class Router:
    """Обрабатывает uplink из link_out.sock, отвечает ICMPv6/ICMPv4,
    UDP на контроллер передаёт дальше (flow-gate, если подключён)."""

    def __init__(self, cfg: dict, uplink_sock: socket.socket,
                 downlink_target: str, fg_target: str | None = None,
                 fg_back: socket.socket | None = None):
        """Роутер bind-ит сокеты, которые он читает (uplink_sock, fg_back);
        писать он может только sendto по путям читателей (downlink_target, fg_target)."""
        self.cfg = cfg
        self.policy = RouterPolicy(cfg)
        self.link_out = uplink_sock        # bind: радио -> службы (читаем)
        self.downlink_target = downlink_target  # путь сокета link-adapter
        self.fg_target = fg_target         # путь сокета flow-gate
        self.fg_back = fg_back             # bind: downlink-ответы от flow-gate
        self._sender = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        # отдельный неблокирующий сокет для радио-стороны: L2 может отсутствовать
        # или не успевать читать — ячейка обязана продолжать работать
        self._downlink = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        self._downlink.setblocking(False)
        self.events = []                   # журнал решений
        self._stop = threading.Event()

    # --- журнал ---

    def _event(self, name: str, **kw):
        ev = {"ts": time.time(), "event": name, **kw}
        self.events.append(ev)

    # --- обработка uplink ---

    def handle_uplink(self, ip_packet: bytes) -> None:
        ver = transport.ip_version(ip_packet)
        try:
            if ver == 4:
                self._handle_v4(ip_packet)
            elif ver == 6:
                self._handle_v6(ip_packet)
            else:
                self._event("DROP_MALFORMED", version=ver)
        except (struct.error, IndexError):
            self._event("DROP_MALFORMED")

    def _check_src(self, src: ipaddress._BaseAddress) -> bool:
        ok = (src in self.policy.v4_src) if src.version == 4 else (src in self.policy.v6_src)
        if not ok:
            self._event("DROP_FOREIGN", src=str(src))
        return ok

    def _handle_v4(self, pkt: bytes) -> None:
        src = ipaddress.ip_address(pkt[12:16])
        dst = ipaddress.ip_address(pkt[16:20])
        if not self._check_src(src):
            return
        proto = pkt[9]
        if dst == self.policy.gw_v4:
            header_len = (pkt[0] & 15) * 4
            if proto == 1 and pkt[header_len] == 8:  # ICMP echo request
                self._send_downlink(icmp6.build_echo_reply_v4(pkt))
                self._event("ICMP4_REPLY", src=str(src))
                return
            self._event("FORWARD_V4_GW", dst=str(dst))
            return
        if dst in self.policy.ctrl_v4_net:
            self._event("DROP_V4_CTRL", src=str(src), dst=str(dst))
            return
        self._event("DROP_V4_NO_ROUTE", src=str(src), dst=str(dst))

    def _handle_v6(self, pkt: bytes) -> None:
        src = ipaddress.ip_address(pkt[8:24])
        dst = ipaddress.ip_address(pkt[24:40])
        if not self._check_src(src):
            return
        next_header = pkt[6]

        if next_header == 58:  # ICMPv6
            self._handle_icmp6(pkt, src, dst)
            return
        if next_header != 17:  # UDP
            self._event("DROP_MALFORMED", proto=next_header)
            return

        if dst == self.policy.ctrl_v6 or dst in self.policy.ctrl_v6_prefix:
            udp = pkt[40:]
            dport = struct.unpack(">H", udp[2:4])[0]
            if self.fg_target is not None:
                self._sender.sendto(pkt, self.fg_target)  # полный IP-пакет в flow-gate
            self._event("FORWARD_V6", src=str(src), dst=str(dst), dport=dport)
            return
        self._event("DROP_V6_NO_ROUTE", src=str(src), dst=str(dst))

    def _handle_icmp6(self, pkt: bytes, src, dst) -> None:
        icmp_type, s, d, body = icmp6.parse_icmpv6(pkt)
        ours = {self.policy.ctrl_v6, ipaddress.ip_address(self.policy.gw_v6)}
        if icmp_type == icmp6.ICMPV6_ECHO_REQUEST and dst in ours:
            reply = icmp6.build_echo_reply(str(dst), str(src), body)
            self._send_downlink(reply)
            self._event("ICMP6_REPLY", src=str(src), dst=str(dst))
            return
        if icmp_type == icmp6.ICMPV6_ND_NS and dst.packed[:2] == b"\xff\x02":
            target = ipaddress.ip_address(body[8:24])
            if target in ours:
                na = icmp6.build_na(str(target), str(src), str(target))
                self._send_downlink(na)
                self._event("NA_REPLY", target=str(target))
            return
        self._event("DROP_ICMP6", type=icmp_type)

    # --- downlink ---

    def _send_downlink(self, ip_packet: bytes) -> None:
        raw = transport.pack_datagram(ip_packet, transport.DIR_DOWNLINK, 1)
        try:
            self._downlink.sendto(raw, self.downlink_target)
        except OSError as exc:
            self._event("DOWNLINK_UNSENT", reason=type(exc).__name__)

    def send_downlink(self, ip_packet: bytes) -> None:
        self._send_downlink(ip_packet)

    # --- служебный цикл ---

    def serve_forever(self, poll_interval: float = 0.05) -> None:
        import select
        self.link_out.settimeout(poll_interval)
        if self.fg_back is not None:
            self.fg_back.settimeout(poll_interval)
        while not self._stop.is_set():
            readers = [self.link_out]
            if self.fg_back is not None:
                readers.append(self.fg_back)
            try:
                ready, _, _ = select.select(readers, [], [], poll_interval)
            except OSError:
                return
            for s in ready:
                raw = s.recv(4096)
                if s is self.link_out:
                    try:
                        direction, _src, ip_packet = transport.unpack_datagram(raw)
                    except ValueError:
                        self._event("DROP_MALFORMED_FRAME")
                        continue
                    if direction != transport.DIR_UPLINK:
                        continue
                    self.handle_uplink(ip_packet)
                else:  # downlink от flow-gate
                    self._send_downlink(raw)

    def stop(self) -> None:
        self._stop.set()


class RATick:
    """Периодический unsolicited RA в downlink."""

    def __init__(self, router: Router, cfg: dict):
        self.router = router
        self.interval = float(cfg.get("ra", {}).get("interval_sec", 15))
        self.lifetime = int(cfg.get("ra", {}).get("lifetime_sec", 180))
        self.src6 = cfg["radio"]["router_linklocal"]
        self.prefix6 = cfg["radio"]["v6_prefix"]

    def build(self) -> bytes:
        return icmp6.build_ra(self.src6, self.prefix6, self.lifetime)

    def send_once(self) -> None:
        self.router.send_downlink(self.build())

    def serve_forever(self) -> None:
        while not self.router._stop.is_set():
            self.send_once()
            time.sleep(self.interval)
