#!/usr/bin/env python3
"""List the servos that answer on a serial port.

    python scan.py --port /dev/ttyUSB0 --baud 921600
"""

import argparse

from feetech import INST_PING, INST_READ, MODEL, add_port_arguments, open_port, packet, transact


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    add_port_arguments(parser)
    parser.add_argument("--first", type=int, default=0, help="first ID to ping (default 0)")
    parser.add_argument("--last", type=int, default=253, help="last ID to ping (default 253)")
    args = parser.parse_args()

    found = 0
    with open_port(args.port, args.baud) as port:
        for servo_id in range(args.first, args.last + 1):
            if not any(reply[0] == servo_id for reply in transact(port, packet(servo_id, INST_PING), 0.01)):
                continue
            found += 1
            model = transact(port, packet(servo_id, INST_READ, [MODEL, 2]))
            model_text = f"model {model[0][2][1]}.{model[0][2][0]}" if model and len(model[0][2]) == 2 else "model ?"
            print(f"servo {servo_id:3d}  {model_text}")
    print(f"{found} servo(s) found on {args.port} at {args.baud} baud")


if __name__ == "__main__":
    main()
