"""E2E-тест транзита L4 → L5: релей к фейковым l5/l6 + публикация upstream.

Сценарий:
  1. IDENTIFY/HELLO публикуют upstream (::a5:7777, ::a6:7778);
  2. доступ к ::a5:7777 без прогрева диагностики — дроп;
  3. прогрев 4000 тем же source port → AUTH к ::a5:7777 проходит, ответ от l5;
  4. то же для ::a6:7778;
  5. чужой source port к ::a5 — дроп.
"""
import json
import os
import socket
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "l3"))

from cell.client_util import parse_udp6, udp6_packet
from run_cell import CellInstance

TEAM = 7
L5_PORT = 17777   # фейковый l5 на локалхосте
L6_PORT = 17778


def start_fake_desk(port: int, reply: bytes) -> socket.socket:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", port))
    s.settimeout(0.1)

    def serve():
        while True:
            try:
                data, addr = s.recvfrom(4096)
            except socket.timeout:
                continue
            s.sendto(reply, addr)

    t = threading.Thread(target=serve, daemon=True)
    t.start()
    return s


def rpc(cell, dst_alias, op, rid, args=None, port=None, sport=50000, wait=1.5):
    cfg = cell.cfg
    dport = port if port else cfg["upstream_ports"].get("l5", 7777)
    dst = cfg["controller"]["aliases"][dst_alias]
    body = json.dumps({"rid": rid, "op": op, "args": args or {}}).encode()
    pkt = udp6_packet(cfg["radio"]["v6_pc"], dst, sport, dport, body)
    cell.link.send_uplink(pkt)
    deadline = time.time() + wait
    while time.time() < deadline:
        down = cell.link.poll_downlink(0.2)
        if down is not None and down[6] == 17:
            return parse_udp6(down)
    return None


def run_all():
    tmp = f"/tmp/moveo-test-transit-{os.getpid()}"
    l5 = start_fake_desk(L5_PORT, b"OK sid 4242\n")
    l6 = start_fake_desk(L6_PORT, b"OK bridge ready\n")
    from gate_bin import ensure_gate_bin
    cell = CellInstance(TEAM, 17, run_dir=tmp, ttl_sec=10.0,
                        gate_bin=ensure_gate_bin(),
                        upstream={"l5": f"127.0.0.1:{L5_PORT}",
                                  "l6": f"127.0.0.1:{L6_PORT}"}).start()
    try:
        # 1. upstream публикуется в паспорте
        cfg = cell.cfg
        body = json.dumps({"rid": 2, "op": "IDENTIFY", "args": {}}).encode()
        pkt = udp6_packet(cfg["radio"]["v6_pc"], cfg["controller"]["v6"], 50001, 4000, body)
        cell.link.send_uplink(pkt)
        deadline = time.time() + 2
        ident = None
        while time.time() < deadline:
            down = cell.link.poll_downlink(0.2)
            if down is not None and down[6] == 17:
                ident = json.loads(parse_udp6(down)["data"])
                break
        up = ident["result"]["upstream"]
        assert {"svc": "l5", "addr": cfg["controller"]["aliases"]["l5"], "port": 7777} in up
        assert {"svc": "l6", "addr": cfg["controller"]["aliases"]["l6"], "port": 7778} in up
        print("ok  upstream_published")

        # 2. без прогрева — дроп
        r = rpc(cell, "l5", "AUTH", 3, args={"name": "alice"}, port=7777, sport=50100)
        assert r is None, "доступ к l5 без прогрева должен дропаться"
        print("ok  no_state_dropped")

        # 3. прогрев диагностики на самом алиасе (::a5:4000) тем же sport
        #    → запись с dst=::a5 → AUTH к l5 (::a5:7777) проходит
        r = rpc(cell, "l5", "PING", 4, port=4000, sport=50200)
        assert r is not None and json.loads(r["data"])["ok"]
        r = rpc(cell, "l5", "AUTH", 5, args={"name": "alice"}, port=7777, sport=50200)
        assert r is not None and r["data"] == b"OK sid 4242\n", r
        print("ok  l5_transit")

        # 4. то же для l6: прогрев ::a6:4000 → ::a6:7778
        r = rpc(cell, "l6", "PING", 6, port=4000, sport=50200)
        assert r is not None and json.loads(r["data"])["ok"]
        r = rpc(cell, "l6", "PONG", 7, port=7778, sport=50200)
        assert r is not None and r["data"] == b"OK bridge ready\n", r
        print("ok  l6_transit")

        # 5. чужой source port — дроп
        r = rpc(cell, "l5", "AUTH", 8, args={"name": "mallory"}, port=7777, sport=50300)
        assert r is None
        print("ok  other_sport_dropped")
    finally:
        cell.stop()
        l5.close()
        l6.close()


if __name__ == "__main__":
    run_all()
    print("Транзит L4→L5: все тесты прошли")
