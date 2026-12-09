"""Фейковый link-adapter для тестов и отладки (замена L2-стороны).

Bind-ит сокет, из которого читает downlink; uplink отправляет sendto в сокет
cell-router. В реальном стенде его место занимает связка link-adapter + радио.
"""
import socket

from . import transport


class FakeLink:
    def __init__(self, uplink_target: str, downlink_path: str,
                 bind_downlink: bool = True):
        self.uplink_target = uplink_target      # путь сокета cell-router
        self.downlink_path = downlink_path      # сокет, который мы bind-им
        self.downlink = None
        if bind_downlink:                 # иначе сокет даунлинка биндит L2
            self.downlink = transport.open_unix_dgram(downlink_path, create=True)
            self.downlink.settimeout(0.05)
        self._sender = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)

    def send_uplink(self, ip_packet: bytes) -> None:
        raw = transport.pack_datagram(ip_packet, transport.DIR_UPLINK, 0)
        self._sender.sendto(raw, self.uplink_target)

    def poll_downlink(self, timeout: float = 0.5) -> bytes | None:
        self.downlink.settimeout(timeout)
        try:
            raw = self.downlink.recv(4096)
        except (socket.timeout, TimeoutError):
            return None
        _dir, _src, ip_packet = transport.unpack_datagram(raw)
        return ip_packet

    def close(self) -> None:
        if self.downlink is not None:
            self.downlink.close()
        self._sender.close()
