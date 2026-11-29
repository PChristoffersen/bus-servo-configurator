"""Minimal Feetech STS/SMS protocol helpers shared by the scripts in this folder."""

import time

import serial

INST_PING = 0x01
INST_READ = 0x02
INST_WRITE = 0x03
INST_SYNC_READ = 0x82
BROADCAST_ID = 0xFE

MODEL = 0x03            # 2 bytes
TORQUE_ENABLE = 0x28    # 1 byte
GOAL_ACCELERATION = 0x29
PRESENT_POSITION = 0x38 # 2 bytes
TELEMETRY_START = 0x28  # torque enable .. present current, as polled by the board
TELEMETRY_LENGTH = 31
STATUS_START = 0x38     # present position .. present temperature
STATUS_LENGTH = 8       # position(2) speed(2) load(2) voltage(1) temperature(1)


def packet(servo_id, instruction, params=b""):
    body = bytes([servo_id, len(params) + 2, instruction]) + bytes(params)
    return b"\xff\xff" + body + bytes([~sum(body) & 0xFF])


def parse_replies(data):
    """Split received bytes into (id, error, params) tuples with valid checksums."""
    replies = []
    i = 0
    while i + 6 <= len(data):  # Shortest packet: FF FF ID LEN ERR CHK
        if data[i:i + 2] != b"\xff\xff":
            i += 1
            continue
        servo_id, length = data[i + 2], data[i + 3]
        end = i + 4 + length
        body = data[i + 2:end - 1]
        if length >= 2 and end <= len(data) and (~sum(body) & 0xFF) == data[end - 1]:
            replies.append((servo_id, body[2], bytes(body[3:])))
            i = end
        else:
            i += 1
    return replies


def signed(value, sign_bit):
    """Decode Feetech sign-magnitude values (sign in bit 15, or bit 10 for load)."""
    magnitude = value & ((1 << sign_bit) - 1)
    return -magnitude if value & (1 << sign_bit) else magnitude


def word(params, offset=0):
    return params[offset] | (params[offset + 1] << 8)


def open_port(port, baud):
    """Open a serial port without resetting an ESP32 dev board.

    Default DTR/RTS levels reset the board (EN) or hold its button pin
    (GPIO0) low; keeping both asserted leaves it running.
    """
    handle = serial.Serial()
    handle.port = port
    handle.baudrate = baud
    handle.timeout = 0.02
    handle.dtr = True
    handle.rts = True
    handle.open()
    return handle


def transact(handle, request, wait=0.03):
    """Send a request and return the replies received within `wait` seconds."""
    handle.reset_input_buffer()
    handle.write(request)
    handle.flush()
    deadline = time.monotonic() + wait
    received = b""
    while time.monotonic() < deadline:
        received += handle.read(256)
    return parse_replies(received)


def write(handle, servo_id, address, data):
    """Write registers; returns True when the servo acknowledges."""
    replies = transact(handle, packet(servo_id, INST_WRITE, [address, *data]))
    return any(reply[0] == servo_id for reply in replies)


def goal_data(position, speed, acceleration):
    """Register block from GOAL_ACCELERATION: acceleration, position, time (unused), speed."""
    return [acceleration, position & 0xFF, position >> 8, 0, 0, speed & 0xFF, speed >> 8]


def add_port_arguments(parser):
    parser.add_argument("--port", default="/dev/ttyUSB0",
                        help="serial port: the board console in passthrough, or a bus adapter")
    parser.add_argument("--baud", type=int, default=1000000,
                        help="baud rate (default 1000000; use 921600 for the board console)")
