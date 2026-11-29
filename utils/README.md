# Serial utilities

Small command-line programs for talking to Feetech STS/SMS servos over a serial
port, for example to exercise the board's bus modes:

- **Passthrough:** run them against the board's console port (`/dev/ttyUSB0`,
  921600 baud with a CP2102 bridge) to talk to the servos through the board.
- **Snoop:** run them against a second bus adapter (`/dev/ttyACM0`, the servo bus
  rate) and watch the board pick up the traffic.

| Program | What it does |
|---|---|
| `scan.py` | Pings IDs 0-253 and lists the servos that answer |
| `monitor.py` | Sync-reads position, speed, load, voltage and temperature in a loop |
| `move.py` | Enables torque and moves a servo, or turns torque off |
| `sweep.py` | Moves a servo between positions in a loop, one every `--interval` seconds; `--read` or `--telemetry` also reads the servo in between so snoop mode sees values |

```sh
pip install -r requirements.txt
python scan.py --port /dev/ttyUSB0 --baud 921600
python monitor.py --port /dev/ttyACM0 --ids 1 2
python move.py --port /dev/ttyUSB0 --baud 921600 --id 1 --position 2048
python sweep.py --port /dev/ttyACM0 --id 1 --positions 1024 2048 3072 --telemetry
```

Ports are opened with DTR and RTS asserted, so an ESP32 dev board on the port is
not reset and its GPIO0 button pin is not pulled low.
