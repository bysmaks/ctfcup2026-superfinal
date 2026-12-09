"""Интеграционные тесты L4 (этап 5.6): U1–U6 + S1/S2 — обход через сохранение source port."""
import json
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "l3"))

from cell.client_util import parse_udp6, udp6_packet
from run_cell import CellInstance

TEAM = 7
EPOCH = 17


def make_cell(tmpdir) -> CellInstance:
    from gate_bin import ensure_gate_bin
    return CellInstance(TEAM, EPOCH, run_dir=tmpdir, ttl_sec=1.0,
                        flag_l3="ctfcup{l3-test}", flag_l4="ctfcup{l4-test}",
                        gate_bin=ensure_gate_bin()).start()


def rpc(cell, op, rid, args=None, sport=50000, port=4000, wait=1.5):
    cfg = cell.cfg
    body = json.dumps({"rid": rid, "op": op, "args": args or {}}).encode()
    pkt = udp6_packet(cfg["radio"]["v6_pc"], cfg["controller"]["v6"], sport, port, body)
    cell.link.send_uplink(pkt)
    down = poll_udp(cell, wait)
    return parse_udp6(down) if down else None


def poll_udp(cell, wait: float):
    """Опрашивает downlink, пропуская ICMPv6 (RA, echo и т.п.) — ждём только UDP."""
    deadline = time.time() + wait
    while time.time() < deadline:
        down = cell.link.poll_downlink(0.2)
        if down is None:
            continue
        if down[6] == 17:  # next header UDP
            return down
    return None


def fg_event(cell, name: str) -> bool:
    return any(e["event"] == name for e in cell.gate_events)


def test_u1_u3_warmup_bypass(cell):
    r1 = rpc(cell, "PING", 1, sport=45000)
    assert r1 is not None and json.loads(r1["data"])["ok"], "диагностика не отвечает"
    assert fg_event(cell, "ALLOW_NEW")
    r2 = rpc(cell, "HELLO", 2, sport=45000, port=4001)
    assert r2 is not None and json.loads(r2["data"])["ok"], "HELLO на 4001 не прошёл"
    assert fg_event(cell, "ALLOW_STATE")


def test_u2_hello_without_state_dropped(cell):
    r = rpc(cell, "HELLO", 3, sport=46000, port=4001)
    assert r is None
    assert fg_event(cell, "DROP_NO_STATE")


def test_u4_other_source_port_not_inherited(cell):
    rpc(cell, "PING", 4, sport=47000)
    r = rpc(cell, "HELLO", 5, sport=47100, port=4001)
    assert r is None, "чужой source port не должен наследовать запись"
    assert fg_event(cell, "DROP_NO_STATE")


def test_u5_ttl_expiry_and_recover(cell):
    rpc(cell, "PING", 6, sport=48000)
    r = rpc(cell, "HELLO", 7, sport=48000, port=4001)
    assert r is not None
    time.sleep(1.3)  # > ttl 1.0
    r2 = rpc(cell, "HELLO", 8, sport=48000, port=4001)
    assert r2 is None, "запись должна истечь"
    r3 = rpc(cell, "PING", 9, sport=48000)
    assert r3 is not None, "диагностика восстанавливает состояние"
    r4 = rpc(cell, "HELLO", 10, sport=48000, port=4001)
    assert r4 is not None


def test_s2_hello_returns_flag(cell):
    rpc(cell, "PING", 11, sport=49000)
    r = rpc(cell, "HELLO", 12, sport=49000, port=4001)
    assert r is not None, "HELLO не прошёл после прогрева"
    result = json.loads(r["data"])["result"]
    assert result["flag"].startswith("ctfcup{")
    assert result["guest_access"].startswith("view-state")


def test_foreign_team_prefix(cell):
    body = json.dumps({"rid": 13, "op": "PING", "args": {}}).encode()
    pkt = udp6_packet("fd4d:6f76:8:1::9", cell.cfg["controller"]["v6"], 50003, 4000, body)
    cell.link.send_uplink(pkt)
    assert cell.link.poll_downlink(0.3) is None
    # чужой префикс отсекает cell-router (L3-изоляция) до flow-gate
    assert any(e["event"] == "DROP_FOREIGN" for e in cell.router.events)


def run_all():
    tmp = f"/tmp/moveo-test-l4-{os.getpid()}"
    cell = make_cell(tmp)
    try:
        for t in [test_u1_u3_warmup_bypass, test_u2_hello_without_state_dropped,
                  test_u4_other_source_port_not_inherited, test_u5_ttl_expiry_and_recover,
                  test_s2_hello_returns_flag, test_foreign_team_prefix]:
            t(cell)
            print(f"ok  {t.__name__}")
    finally:
        cell.stop()
        time.sleep(0.1)


if __name__ == "__main__":
    run_all()
    print("L4: все тесты прошли")
