#!/usr/bin/env python3

import argparse
import socket
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--ip", default="10.77.1.1")
    parser.add_argument("--port", type=int, default=9000)
    parser.add_argument("--size", type=int, default=32, help="UDP payload bytes, 1..1472")
    parser.add_argument("--interval", type=float, default=1.0, help="seconds; 0 = flood")
    args = parser.parse_args()
    if not 1 <= args.size <= 1472 or not 1 <= args.port <= 65535 or args.interval < 0:
        parser.error("size must be 1..1472, port 1..65535, interval >= 0")

    text = b"CTFCUP radio UDP test | "
    message = (text * ((args.size + len(text) - 1) // len(text)))[:args.size]
    destination = (args.ip, args.port)
    print(f"Sending fixed {len(message)}-byte UDP messages to {destination}; Ctrl+C to stop.")
    sent = 0
    started = time.monotonic()
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            while True:
                sock.sendto(message, destination)
                sent += 1
                if args.interval:
                    print(f"sent #{sent}: {message!r}", flush=True)
                    time.sleep(args.interval)
    except KeyboardInterrupt:
        elapsed = max(time.monotonic() - started, 0.001)
        print(f"\nSubmitted to local UDP stack: {sent} packets, "
              f"{sent * len(message) * 8 / elapsed / 1e6:.3f} Mbit/s. "
              "This is not a measurement of radio delivery.")


if __name__ == "__main__":
    main()
