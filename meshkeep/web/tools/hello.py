#!/usr/bin/env python3
"""Sends HELLO over a radio's /mk WebSocket and prints the reply, for the bench.

Join the radio's access point first, then:
    python3 meshkeep/web/tools/hello.py [host]
host defaults to 192.168.4.1. Standard library only. Transmits nothing on
LoRa: HELLO only opens a session.
"""
import base64
import os
import socket
import struct
import sys

CMD_MESHKEEP = 0xD0
OP_HELLO = 0x01
# HELLO: tag 1, magic "MK", protocol version 1, event version 1, frame budget 173.
HELLO = bytes([CMD_MESHKEEP, OP_HELLO, 0x01]) + b"MK" + bytes([1, 1, 173])


def recv_exact(s, n):
    data = b""
    while len(data) < n:
        chunk = s.recv(n - len(data))
        if not chunk:
            raise ConnectionError("closed")
        data += chunk
    return data


def send_frame(s, opcode, payload):
    mask = os.urandom(4)
    head = bytes([0x80 | opcode])
    n = len(payload)
    head += bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack(">H", n)
    s.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))


def read_frame(s):
    b0, b1 = recv_exact(s, 2)
    n = b1 & 0x7F
    if n == 126:
        n = struct.unpack(">H", recv_exact(s, 2))[0]
    elif n == 127:
        n = struct.unpack(">Q", recv_exact(s, 8))[0]
    return b0 & 0x0F, recv_exact(s, n)


def main():
    host = sys.argv[1] if len(sys.argv) > 1 else "192.168.4.1"
    s = socket.create_connection((host, 80), timeout=5)
    key = base64.b64encode(os.urandom(16)).decode()
    s.sendall(
        (
            f"GET /mk HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n"
        ).encode()
    )
    head = b""
    while b"\r\n\r\n" not in head:
        head += recv_exact(s, 1)
    status = head.split(b"\r\n", 1)[0].decode()
    print(status)
    if " 101 " not in status:
        return 1
    send_frame(s, 0x2, HELLO)
    print("sent", HELLO.hex(" "))
    while True:
        op, payload = read_frame(s)
        if op == 0x2:
            print("reply", payload.hex(" "))
            break
        if op == 0x8:
            code = struct.unpack(">H", payload[:2])[0] if len(payload) >= 2 else None
            print("closed", code)
            return 1
        if op == 0x9:
            send_frame(s, 0xA, payload)
    send_frame(s, 0x8, struct.pack(">H", 1000))
    s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
