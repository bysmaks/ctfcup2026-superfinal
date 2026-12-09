"""Сборка/разбор IPv6 и ICMPv6-пакетов (RA, echo, NS/NA)."""
import struct

from . import transport

ICMPV6_ECHO_REQUEST = 128
ICMPV6_ECHO_REPLY = 129
ICMPV6_ND_RA = 134
ICMPV6_ND_NS = 135
ICMPV6_ND_NA = 136


def ipv6_header(src: bytes, dst: bytes, next_header: int, payload_len: int, hop_limit: int = 64) -> bytes:
    return struct.pack(">IHBB", 0x60000000, payload_len, next_header, hop_limit) + src + dst


def icmpv6_packet(src: bytes, dst: bytes, icmp_type: int, body: bytes,
                  hop_limit: int = 64) -> bytes:
    icmp = struct.pack(">BBH", icmp_type, 0, 0) + body
    cksum = transport.ip6_pseudo_checksum(src, dst, 58, icmp)
    icmp = icmp[:2] + struct.pack(">H", cksum) + icmp[4:]
    return ipv6_header(src, dst, 58, len(icmp), hop_limit) + icmp


def build_ra(src6: str, prefix6: str, router_lifetime: int = 180,
             valid_lifetime: int = 300, preferred_lifetime: int = 200) -> bytes:
    """Router Advertisement: src fe80::1, dst ff02::1, Prefix Information L=1 A=1.

    Hop limit 255 обязателен (RFC 4861 §6.1.1): иначе принимающая сторона
    молча отбрасывает объявление. Тело — Cur Hop Limit, флаги, Router Lifetime,
    Reachable Time (8 байт) и сразу опции. Длина опции в поле Length кратна 8
    и должна совпадать с её реальным размером (32 байта).
    """
    import ipaddress
    src = ipaddress.IPv6Address(src6).packed
    dst = ipaddress.IPv6Address("ff02::1").packed
    ra_body = struct.pack(">BBHI", 64, 0x00, router_lifetime, 0)
    prefix = ipaddress.IPv6Network(prefix6).network_address.packed
    pi_option = struct.pack(">BBHIII", 3, 4, 64, 0xC0, valid_lifetime, preferred_lifetime) + prefix
    return icmpv6_packet(src, dst, ICMPV6_ND_RA, ra_body + pi_option, hop_limit=255)


def build_echo_reply_v4(request: bytes) -> bytes:
    """Echo reply на IPv4 echo request: отправитель и получатель меняются местами,
    тип ICMP становится 0, обе суммы пересчитаны."""
    header_len = (request[0] & 15) * 4
    icmp = b"\x00" + request[header_len + 1:]
    header = bytearray(request[:header_len])
    header[2:4] = struct.pack(">H", header_len + len(icmp))
    header[12:16], header[16:20] = bytes(header[16:20]), bytes(header[12:16])
    header[10:12] = b"\x00\x00"
    header[10:12] = struct.pack(">H", transport.ones_complement_sum(bytes(header)))
    icmp = icmp[:2] + struct.pack(">H", transport.ones_complement_sum(icmp)) + icmp[4:]
    return bytes(header) + icmp


def build_echo_reply(src6: str, dst6: str, request: bytes) -> bytes:
    """Echo reply на echo request: копирует id/seq/data, меняет тип на 129."""
    import ipaddress
    src = ipaddress.IPv6Address(src6).packed
    dst = ipaddress.IPv6Address(dst6).packed
    ident, seq = struct.unpack(">HH", request[4:8])
    body = struct.pack(">HH", ident, seq) + request[8:]
    return icmpv6_packet(src, dst, ICMPV6_ECHO_REPLY, body)


def build_na(src6: str, dst6: str, target6: str) -> bytes:
    import ipaddress
    src = ipaddress.IPv6Address(src6).packed
    dst = ipaddress.IPv6Address(dst6).packed
    target = ipaddress.IPv6Address(target6).packed
    body = struct.pack(">B", 0x20) + b"\x00" * 3 + target  # флаг O
    body += struct.pack(">BB", 2, 1) + b"\x00" * 6         # TL-опция, MAC=0 (L3 TUN)
    return icmpv6_packet(src, dst, ICMPV6_ND_NA, body)


def parse_icmpv6(ip_packet: bytes) -> tuple[int, bytes, bytes, bytes]:
    """Возвращает (icmp_type, src, dst, icmp_body)."""
    src = ip_packet[8:24]
    dst = ip_packet[24:40]
    payload = ip_packet[40:]
    icmp_type = payload[0]
    return icmp_type, src, dst, payload
