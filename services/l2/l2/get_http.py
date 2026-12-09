#!/usr/bin/env python3

import argparse
import socket
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ip", default="10.77.0.1")
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--path", default="/")
    parser.add_argument("--timeout", type=float, default=60)
    args = parser.parse_args()
    request = (f"GET {args.path} HTTP/1.0\r\nHost: {args.ip}:{args.port}\r\n"
               "Connection: close\r\n\r\n").encode("ascii")

    with socket.create_connection((args.ip, args.port), timeout=args.timeout) as sock:
        print(f"TCP connected: {sock.getsockname()} -> {sock.getpeername()}", file=sys.stderr)
        sock.sendall(request)
        while True:
            data = sock.recv(4096)
            if not data:
                break
            sys.stdout.buffer.write(data)
            sys.stdout.buffer.flush()


if __name__ == "__main__":
    main()
