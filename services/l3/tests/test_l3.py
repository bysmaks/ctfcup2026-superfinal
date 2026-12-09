"""Интеграционные тесты L3: T1–T5 + RA + идемпотентность."""
import json
import sys
import time
import os

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "l4"))

from cell.client_util import icmp6_echo, parse_udp6, udp6_packet
from run_cell import CellInstance

TEAM = 7
EPOCH = 17


def make_cell(tmpdir) -> CellInstance:
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                    "..", "..", "l4", "tests"))
    from gate_bin import ensure_gate_bin
    return CellInstance(TEAM, EPOCH, run_dir=tmpdir,
                        flag_l3="ctfcup{l3-test}", flag_l4="ctfcup{l4-test}",
                        gate_bin=ensure_gate_bin()).start()


def downlink(cell, timeout: float):
    """Очередной кадр даунлинка, кроме периодических Router Advertisement."""
    end = time.monotonic() + timeout
    while True:
        left = end - time.monotonic()
        if left <= 0:
            return None
        pkt = cell.link.poll_downlink(min(left, 0.5))
        if pkt is None:
            continue
        if len(pkt) > 40 and pkt[6] == 58 and pkt[40] == 134:
            continue
        return pkt


def rpc(cell, op, rid, args=None, sport=50000, port=4000):
    cfg = cell.cfg
    body = json.dumps({"rid": rid, "op": op, "args": args or {}}).encode()
    pkt = udp6_packet(cfg["radio"]["v6_pc"], cfg["controller"]["v6"], sport, port, body)
    cell.link.send_uplink(pkt)
    return cell.link.poll_downlink(2.0)


def ipv4_packet(src4: bytes, dst4: bytes, proto: int, payload: bytes = b"") -> bytes:
    import struct
    header = struct.pack(">BBHHHBBH", 0x45, 0, 20 + len(payload), 1, 0, 64, proto, 0) \
        + src4 + dst4
    return header + payload


def test_t1_ipv4_to_ctrl_blocked(cell):
    ip = ipv4_packet(bytes([10, 77, TEAM, 2]), bytes([10, 88, TEAM, 20]), 17, b"x")
    cell.link.send_uplink(ip)
    # роутер обрабатывает аплинк в своём потоке: событие появляется не мгновенно
    for _ in range(50):
        if any(e["event"] == "DROP_V4_CTRL" for e in cell.router.events):
            break
        time.sleep(0.02)
    assert any(e["event"] == "DROP_V4_CTRL" for e in cell.router.events)
    assert downlink(cell, 0.3) is None


def ones_sum(data: bytes) -> int:
    """Сумма дополнений до единицы: у пакета с верной контрольной суммой даёт 0xFFFF."""
    import struct
    if len(data) % 2:
        data += b"\x00"
    total = sum(struct.unpack(">%dH" % (len(data) // 2), data))
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return total


def test_t2_ipv4_gateway_alive(cell):
    """Ответ обязан пройти проверку стека участника: иначе его ping шлюзу молчит."""
    payload = b"abcdefghijklmnopqrstuvwabcdefghi"
    request = bytes([8, 0, 0, 0, 0x12, 0x34, 0, 7]) + payload
    cell.link.send_uplink(ipv4_packet(bytes([10, 77, TEAM, 2]), bytes([10, 77, TEAM, 1]), 1, request))
    reply = downlink(cell, 1.0)
    assert reply is not None, "шлюз не ответил на echo"
    assert reply[0] >> 4 == 4
    assert reply[12:20] == bytes([10, 77, TEAM, 1]) + bytes([10, 77, TEAM, 2]), \
        "ответ идёт не от шлюза к компьютеру"
    assert int.from_bytes(reply[2:4], "big") == len(reply), "общая длина не сходится с пакетом"
    assert ones_sum(reply[:20]) == 0xFFFF, "неверная контрольная сумма заголовка IP"
    assert reply[20] == 0, "тип ICMP не echo reply"
    assert reply[24:28] == request[4:8], "id и seq не сохранены"
    assert reply[28:] == payload, "тело echo не сохранено"
    assert ones_sum(reply[20:]) == 0xFFFF, "неверна контрольная сумма ICMP"


def test_t3_ra_emitted(cell):
    """RA по RFC 4861: hop limit 255, тело 8 байт, сразу опция Prefix Information."""
    pkt = None
    for _ in range(60):
        pkt = cell.link.poll_downlink(1.0)
        if pkt is not None and len(pkt) > 40 and pkt[6] == 58 and pkt[40] == 134:
            break
    assert pkt is not None, "RA не пришёл за интервал тика"
    from cell import icmp6
    icmp_type, src, dst, body = icmp6.parse_icmpv6(pkt)
    assert icmp_type == icmp6.ICMPV6_ND_RA
    assert str(__import__("ipaddress").ip_address(src)) == "fe80::1"
    assert str(__import__("ipaddress").ip_address(dst)) == "ff02::1"
    assert body[-16:] == __import__("ipaddress").ip_network(
        cell.cfg["radio"]["v6_prefix"]).network_address.packed
    assert pkt[7] == 255, "hop limit не 255: ядро участника отбросит RA"
    # parse_icmpv6 отдаёт всё ICMP-сообщение целиком: заголовок 4 байта, тело RA 8, опция 32
    assert len(body) == 4 + 8 + 32, "в RA лишние байты до опций"
    assert int.from_bytes(body[6:8], "big") > 0, "Router Lifetime нулевой"
    assert body[12:14] == bytes([3, 4]), "первая опция не Prefix Information"


def test_t4_ipv6_reach_ctrl(cell):
    cfg = cell.cfg
    pkt = icmp6_echo(cfg["radio"]["v6_pc"], cfg["controller"]["v6"])
    cell.link.send_uplink(pkt)
    reply = downlink(cell, 1.0)
    assert reply is not None
    from cell import icmp6
    assert icmp6.parse_icmpv6(reply)[0] == icmp6.ICMPV6_ECHO_REPLY


def test_t5_identify_passport_and_flag(cell):
    reply = rpc(cell, "IDENTIFY", 123)
    assert reply is not None, "IDENTIFY без ответа"
    parsed = parse_udp6(reply)
    result = json.loads(parsed["data"])["result"]
    assert result["cell"] == f"moveo-cell-{TEAM}"
    assert result["controller"]["services"]["sessions"]["port"] == 4001
    assert result["flag"].startswith("ctfcup{")


def test_s5_rid_idempotency(cell):
    first = rpc(cell, "IDENTIFY", 777)
    second = rpc(cell, "IDENTIFY", 777)
    assert parse_udp6(first)["data"] == parse_udp6(second)["data"]
    conflict = rpc(cell, "IDENTIFY", 777, args={"rid": 777, "x": 1})
    result = json.loads(parse_udp6(conflict)["data"])
    assert result["ok"] is False and result["error"] == "REQUEST_CONFLICT"


def test_t7_foreign_prefix_dropped(cell):
    reply = rpc(cell, "PING", 1, sport=50001)
    assert reply is not None
    # чужой src
    body = json.dumps({"rid": 2, "op": "PING", "args": {}}).encode()
    pkt = udp6_packet("fd4d:6f76:8:1::9", cell.cfg["controller"]["v6"], 50002, 4000, body)
    cell.link.send_uplink(pkt)
    assert cell.link.poll_downlink(0.3) is None
    assert any(e["event"] == "DROP_FOREIGN" for e in cell.router.events)


def run_all():
    tmp = f"/tmp/moveo-test-l3-{os.getpid()}"
    cell = make_cell(tmp)
    try:
        tests = [test_t1_ipv4_to_ctrl_blocked, test_t2_ipv4_gateway_alive,
                 test_t4_ipv6_reach_ctrl, test_t5_identify_passport_and_flag,
                 test_s5_rid_idempotency, test_t7_foreign_prefix_dropped]
        # RA-тест отдельным экземпляром, чтобы не мешать остальным (интервал 15 c)
        tests = [test_t3_ra_emitted] + tests
        for t in tests:
            t(cell)
            print(f"ok  {t.__name__}")
    finally:
        cell.stop()
        time.sleep(0.1)


if __name__ == "__main__":
    run_all()
    print("L3: все тесты прошли")
