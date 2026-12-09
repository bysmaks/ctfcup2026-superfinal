"""Сборка UDP-пакетов участника и разбор ответов (для тестов и клиента-эталона)."""
import ipaddress
import struct

from . import icmp6
from . import transport
from .icmp6 import ipv6_header


def udp6_packet(src6: str, dst6: str, sport: int, dport: int, data: bytes) -> bytes:
    udp = struct.pack(">HHHH", sport, dport, 8 + len(data), 0) + data
    src = ipaddress.ip_address(src6).packed
    dst = ipaddress.ip_address(dst6).packed
    cksum = transport.udp_checksum(src, dst, udp)
    udp = udp[:6] + struct.pack(">H", cksum) + udp[8:]
    return ipv6_header(src, dst, 17, len(udp)) + udp


def parse_udp6(ip_packet: bytes) -> dict:
    src = str(ipaddress.ip_address(ip_packet[8:24]))
    dst = str(ipaddress.ip_address(ip_packet[24:40]))
    udp = ip_packet[40:]
    sport, dport, length, _ck = struct.unpack(">HHHH", udp[:8])
    return {"src": src, "dst": dst, "sport": sport, "dport": dport,
            "data": udp[8:length] if length >= 8 else udp[8:]}


def icmp6_echo(src6: str, dst6: str, ident: int = 1, seq: int = 1,
               data: bytes = b"ping") -> bytes:
    src = ipaddress.ip_address(src6).packed
    dst = ipaddress.ip_address(dst6).packed
    body = struct.pack(">HH", ident, seq) + data
    return icmp6.icmpv6_packet(src, dst, icmp6.ICMPV6_ECHO_REQUEST, body)
