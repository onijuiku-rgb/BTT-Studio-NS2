#!/usr/bin/env python3
# UDP log receiver for BTT-Studio's Switch 2 build (src/s2/UdpLog.cpp).
#
# The console buffers log lines in RAM and flushes them over UDP once the network is up. This server is a
# plain, standalone UDP listener: it is NOT tied to a running game, so if the game crashes, everything that
# already reached the wire is already on disk here. Each datagram is one log line; we print it and write it
# (flushed) to a timestamped file under logs/.
#
# Run it before booting the game:  python3 udp_logserver.py
# Make sure cLogServerIp in src/s2/S2.h is THIS machine's LAN address, and that UDP :8171 is allowed through the
# firewall.

import os
import socket
from datetime import datetime

os.chdir(os.path.dirname(os.path.abspath(__file__)))

PORT = 8171
RECV_SIZE = 0x800  # a single line is <= 0x400 on the console

LOG_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "logs")
os.makedirs(LOG_DIR, exist_ok=True)
LOG_PATH = os.path.join(LOG_DIR, datetime.now().strftime("btt-udp-%Y%m%d-%H%M%S.log"))


def main() -> None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("0.0.0.0", PORT))

    print(f"UDP log server listening on :{PORT}")
    print(f"saving to {LOG_PATH}")
    print("waiting for datagrams (Ctrl-C to stop)...")

    with open(LOG_PATH, "a", encoding="utf-8", buffering=1) as logfile:
        while True:
            try:
                data, addr = sock.recvfrom(RECV_SIZE)
            except KeyboardInterrupt:
                print("\nclosing server...")
                return
            if not data:
                continue
            text = data.decode("utf-8", "replace")
            # The console already terminates each line with '\n'.
            print(text, end="", flush=True)
            logfile.write(text)
            logfile.flush()


if __name__ == "__main__":
    main()
