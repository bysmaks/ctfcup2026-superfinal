"""Радио-сторона ячейки — внешний L2 на unix-сокетах (как на стенде).

С L3_LINK_EXTERNAL=1 ячейка не занимает link-in.sock: его биндит L2 и читает
даунлинк. Пока L2 нет, ячейка обязана продолжать работать.
"""
import json
import os
import shutil
import socket
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "l3"))

from cell.client_util import parse_udp6, udp6_packet
from cell import transport
from run_cell import CellInstance

from gate_bin import ensure_gate_bin

TEAM = 7
SPORT = 50001


def identify(cell, sock):
    cfg = cell.cfg
    body = json.dumps({"rid": 1, "op": "IDENTIFY", "args": {}}).encode()
    packet = udp6_packet(cfg["radio"]["v6_pc"], cfg["controller"]["v6"], SPORT, 4000, body)
    sock.sendto(transport.pack_datagram(packet, transport.DIR_UPLINK, 0), cell.paths["link-out"])


def test_l2_owns_downlink_and_cell_survives_without_it(monkeypatch):
    monkeypatch.setenv("L3_LINK_EXTERNAL", "1")
    run_dir = tempfile.mkdtemp(prefix="cell-", dir="/tmp")
    cell = CellInstance(TEAM, 17, run_dir=run_dir, ttl_sec=5,
                        gate_bin=ensure_gate_bin()).start()
    player = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    player.bind(os.path.join(run_dir, "player.sock"))
    l2 = None
    try:
        assert cell.link.downlink is None            # link-in.sock свободен для L2

        identify(cell, player)                        # L2 ещё нет: ячейка не падает
        l2 = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        l2.bind(cell.paths["link-in"])
        l2.settimeout(2)

        identify(cell, player)                        # теперь даунлинк приходит L2
        direction, source, ip_packet = transport.unpack_datagram(l2.recv(4096))
        assert direction == transport.DIR_DOWNLINK
        assert source == 1
        reply = parse_udp6(ip_packet)
        assert reply["sport"] == 4000 and json.loads(reply["data"])["ok"]
    finally:
        player.close()
        if l2 is not None:
            l2.close()
        cell.stop()
        shutil.rmtree(run_dir, ignore_errors=True)
