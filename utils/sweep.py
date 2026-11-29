#!/usr/bin/env python3
"""Move a servo between positions in a loop. Stop with Ctrl+C.

A new goal position is sent every --interval seconds. With --read or
--telemetry the servo is also read in between, so a board in snoop mode sees
live values (it only learns values from replies to reads).

    python sweep.py --port /dev/ttyUSB0 --baud 921600 --id 1 --positions 1024 2048 3072
"""

import argparse
import sys
import time

from feetech import (GOAL_ACCELERATION, INST_READ, PRESENT_POSITION, TELEMETRY_LENGTH, TELEMETRY_START,
                     TORQUE_ENABLE, add_port_arguments, goal_data, open_port, packet, transact, write)


def wait(port, seconds, read_request, read_interval):
    """Sleep for `seconds`, sending `read_request` every `read_interval` if given."""
    end = time.monotonic() + seconds
    while (remaining := end - time.monotonic()) > 0:
        if read_request is None:
            time.sleep(remaining)
            return
        started = time.monotonic()
        transact(port, read_request)
        time.sleep(max(0.0, min(read_interval - (time.monotonic() - started), end - time.monotonic())))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_port_arguments(parser)
    parser.add_argument("--id", type=int, required=True, help="servo ID")
    parser.add_argument("--positions", type=int, nargs="+", default=[1024, 3072],
                        help="goal positions 0-4095 to visit in order (default 1024 3072)")
    parser.add_argument("--interval", type=float, default=1.0,
                        help="seconds between goal positions (default 1.0)")
    parser.add_argument("--speed", type=int, default=1000, help="goal speed in steps/s (default 1000)")
    parser.add_argument("--acceleration", type=int, default=50, help="acceleration 0-254 (default 50)")
    parser.add_argument("--cycles", type=int, default=0, help="number of loops; 0 runs until Ctrl+C")
    parser.add_argument("--torque-off", action="store_true", help="disable torque when stopping")
    reads = parser.add_mutually_exclusive_group()
    reads.add_argument("--read", action="store_true", help="read the present position between goals")
    reads.add_argument("--telemetry", action="store_true",
                       help="read all telemetry (torque, position, speed, load, voltage, temperature, "
                            "status, moving, current) between goals")
    parser.add_argument("--read-interval", type=float, default=0.1,
                        help="seconds between reads with --read/--telemetry (default 0.1)")
    args = parser.parse_args()
    if any(not 0 <= p <= 4095 for p in args.positions):
        sys.exit("positions must be 0-4095")

    read_request = None
    if args.read:
        read_request = packet(args.id, INST_READ, [PRESENT_POSITION, 2])
    elif args.telemetry:
        read_request = packet(args.id, INST_READ, [TELEMETRY_START, TELEMETRY_LENGTH])

    with open_port(args.port, args.baud) as port:
        if not write(port, args.id, TORQUE_ENABLE, [1]):
            sys.exit(f"servo {args.id} does not answer")
        cycle = 0
        try:
            while args.cycles == 0 or cycle < args.cycles:
                cycle += 1
                for position in args.positions:
                    ok = write(port, args.id, GOAL_ACCELERATION,
                               goal_data(position, args.speed, args.acceleration))
                    print(f"cycle {cycle}: -> {position:4d}" + ("" if ok else " (no reply)"), flush=True)
                    wait(port, args.interval, read_request, args.read_interval)
        except KeyboardInterrupt:
            pass
        finally:
            if args.torque_off:
                write(port, args.id, TORQUE_ENABLE, [0])
                print("torque disabled")


if __name__ == "__main__":
    main()
