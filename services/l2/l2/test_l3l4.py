#!/usr/bin/env python3
import argparse
import ipaddress
import json
import secrets
import socket
import time


def exchange(sock, destination, op, timeout, attempts):
    rid = secrets.randbelow(1 << 31)
    request = json.dumps({"rid": rid, "op": op, "args": {}}, separators=(",", ":")).encode()
    for _ in range(attempts):
        sock.sendto(request, destination)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            sock.settimeout(max(0.001, deadline - time.monotonic()))
            try:
                raw, peer = sock.recvfrom(1280)
            except socket.timeout:
                break
            if peer[1] != destination[1] or ipaddress.ip_address(peer[0]) != ipaddress.ip_address(destination[0]):
                continue
            try:
                reply = json.loads(raw)
            except (ValueError, UnicodeDecodeError):
                continue
            if isinstance(reply, dict) and reply.get("rid") == rid:
                if not reply.get("ok"):
                    raise RuntimeError(f"{op}: {reply}")
                return reply["result"]
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--team", type=int, default=7)
    parser.add_argument("--source-port", type=int, default=0, help="0: новый порт, сохраняемый на всю проверку")
    parser.add_argument("--timeout", type=float, default=3)
    parser.add_argument("--attempts", type=int, default=3)
    args = parser.parse_args()
    if not 1 <= args.team <= 255 or args.timeout <= 0 or args.attempts < 1:
        parser.error("team: 1..255; timeout и attempts должны быть положительными")
    source = f"fd4d:6f76:{args.team:x}:1::2"
    controller = f"fd4d:6f76:{args.team:x}:2::20"
    with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as sock:
        sock.bind((source, args.source_port))
        print(f"UDP {sock.getsockname()} -> [{controller}]:4000/4001", flush=True)
        # Отдельный свежий source port, затем тот же сокет для всего сценария.
        cold = exchange(sock, (controller, 4001), "HELLO", args.timeout, 1)
        if cold is not None:
            raise RuntimeError("HELLO прошёл до прогрева; повторите с новым source port или сбросьте сервис")
        print("OK: HELLO до прогрева не получил ответа (ожидаемый дроп L4)", flush=True)
        for op, port in (("PING", 4000), ("IDENTIFY", 4000), ("HELLO", 4001)):
            result = exchange(sock, (controller, port), op, args.timeout, args.attempts)
            if result is None:
                raise RuntimeError(f"Нет ответа на {op}:{port}; проверьте маршрут и счётчики обоих мостов")
            print(f"OK: {op}:{port}\n{json.dumps(result, ensure_ascii=False, indent=2)}", flush=True)
    print("E2E L3/L4: ответы получены через один UDP-сокет.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as exc:
        raise SystemExit(str(exc))
