#!/usr/bin/env python3
"""Continuously read servo telemetry with sync reads. Stop with Ctrl+C.

Useful as steady bus traffic for watching snoop or passthrough mode.

    python monitor.py --port /dev/ttyACM0 --ids 1 2
"""

import argparse
import time

from feetech import (BROADCAST_ID, INST_SYNC_READ, STATUS_LENGTH, STATUS_START, add_port_arguments,
                     open_port, packet, signed, transact, word)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_port_arguments(parser)
    parser.add_argument("--ids", type=int, nargs="+", default=[1], help="servo IDs to read (default 1)")
    parser.add_argument("--interval", type=float, default=0.1, help="seconds between reads (default 0.1)")
    args = parser.parse_args()

    request = packet(BROADCAST_ID, INST_SYNC_READ, [STATUS_START, STATUS_LENGTH, *args.ids])
    with open_port(args.port, args.baud) as port:
        try:
            while True:
                replies = {r[0]: r for r in transact(port, request, 0.02 + 0.005 * len(args.ids))}
                parts = []
                for servo_id in args.ids:
                    reply = replies.get(servo_id)
                    if not reply or len(reply[2]) != STATUS_LENGTH:
                        parts.append(f"#{servo_id}: no reply")
                        continue
                    data = reply[2]
                    parts.append(f"#{servo_id}: pos {signed(word(data, 0), 15):5d} "
                                 f"spd {signed(word(data, 2), 15):5d} load {signed(word(data, 4), 10):5d} "
                                 f"{data[6] / 10:4.1f} V {data[7]:3d} C"
                                 + (f" err 0x{reply[1]:02x}" if reply[1] else ""))
                print(" | ".join(parts), flush=True)
                time.sleep(args.interval)
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
