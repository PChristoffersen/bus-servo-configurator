#!/usr/bin/env python3
"""Enable torque and move a servo to a goal position (0-4095).

    python move.py --port /dev/ttyUSB0 --baud 921600 --id 1 --position 2048
    python move.py --id 1 --torque-off
"""

import argparse
import sys

from feetech import GOAL_ACCELERATION, TORQUE_ENABLE, add_port_arguments, goal_data, open_port, write


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_port_arguments(parser)
    parser.add_argument("--id", type=int, required=True, help="servo ID")
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--position", type=int, help="goal position 0-4095")
    target.add_argument("--torque-off", action="store_true", help="only disable torque")
    parser.add_argument("--speed", type=int, default=1000, help="goal speed in steps/s (default 1000)")
    parser.add_argument("--acceleration", type=int, default=50, help="acceleration 0-254 (default 50)")
    args = parser.parse_args()

    with open_port(args.port, args.baud) as port:
        if args.torque_off:
            ok = write(port, args.id, TORQUE_ENABLE, [0])
            print("torque disabled" if ok else "no reply")
            return 0 if ok else 1
        if not 0 <= args.position <= 4095:
            sys.exit("position must be 0-4095")
        data = goal_data(args.position, args.speed, args.acceleration)
        ok = write(port, args.id, TORQUE_ENABLE, [1]) and write(port, args.id, GOAL_ACCELERATION, data)
        print(f"servo {args.id} moving to {args.position}" if ok else "no reply")
        return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
