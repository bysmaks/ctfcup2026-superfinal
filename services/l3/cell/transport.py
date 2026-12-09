"""Сокетный транспорт L2<->L3: обвязка датаграмм AF_UNIX.

Формат датаграммы:
  offset 0: версия (1)
  offset 1: направление (0 = uplink от участника, 1 = downlink к участнику)
  offset 2: источник решения (0 = link-adapter, 1 = cell-router)
  offset 3: reserved
  offset 4: длина IP-пакета, LE uint16
  offset 6: полный IP-пакет (IPv4 или IPv6, без Ethernet)
"""
import os
import socket
import struct

TRANSPORT_VERSION = 1
DIR_UPLINK = 0
DIR_DOWNLINK = 1
MAX_IP_PACKET = 1280
HEADER_FMT = "<BBBBH"
HEADER_SIZE = struct.calcsize(HEADER_FMT)


def pack_datagram(ip_packet: bytes, direction: int, source: int) -> bytes:
    if len(ip_packet) > MAX_IP_PACKET:
        raise ValueError(f"IP-пакет {len(ip_packet)} байт превышает MTU {MAX_IP_PACKET}")
    return struct.pack(HEADER_FMT, TRANSPORT_VERSION, direction, source, 0, len(ip_packet)) + ip_packet


def unpack_datagram(raw: bytes) -> tuple[int, int, bytes]:
    ver, direction, source, _rsv, length = struct.unpack(HEADER_FMT, raw[:HEADER_SIZE])
    if ver != TRANSPORT_VERSION:
        raise ValueError(f"неизвестная версия транспорта {ver}")
    ip_packet = raw[HEADER_SIZE:HEADER_SIZE + length]
    if len(ip_packet) != length:
        raise ValueError("обрезанная датаграмма")
    return direction, source, ip_packet


def ip_version(ip_packet: bytes) -> int:
    return ip_packet[0] >> 4


def open_unix_dgram(path: str, create: bool = False) -> socket.socket:
    if create and os.path.exists(path):
        os.unlink(path)
    s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    # пачки датаграмм (ARQ-канал L6 даёт очереди) не должны теряться
    # на малых буферах по умолчанию — ставим щедрые лимиты очередей
    try:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1 << 20)
    except OSError:
        pass                       # платформа может ограничить — не критично
    if create:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        s.bind(path)
        os.chmod(path, 0o600)
    return s


def ip6_pseudo_checksum(src: bytes, dst: bytes, next_header: int, payload: bytes) -> int:
    pseudo = src + dst + struct.pack(">I", len(payload)) + b"\x00" * 3 + bytes([next_header])
    return ones_complement_sum(pseudo + payload)


def ones_complement_sum(data: bytes) -> int:
    if len(data) % 2:
        data += b"\x00"
    total = 0
    for i in range(0, len(data), 2):
        total += (data[i] << 8) | data[i + 1]
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return (~total) & 0xFFFF


def udp_checksum(src: bytes, dst: bytes, udp_packet: bytes) -> int:
    return ip6_pseudo_checksum(src, dst, 17, udp_packet)
