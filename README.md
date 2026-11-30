# Bus Servo Configurator

ESP32 firmware with a built-in web app for the
[Waveshare Servo Driver with ESP32](https://www.waveshare.com/product/servo-driver-with-esp32.htm).
It turns the board into a stand-alone tool for Feetech STS/SMS serial bus servos
(such as the ST3215): scan the bus, move servos, edit their settings and watch
live telemetry from a phone or laptop browser, with no PC software needed.

The board can also sit between a PC or another controller and the servos, to
pass traffic through or to listen in and log every packet on the bus.

![Status](/docs/screenshots/status.png)

## Servos

Scan the bus, toggle torque and move servos to a goal position.

![Servos](/docs/screenshots/servos.png)

Each servo has a configuration page for its EEPROM settings: angle limits,
position offset, PID gains, max torque and operating mode. A raw register
view is also available.

![Servo configuration](/docs/screenshots/servo-configuration.png)

The history tab plots position, load, current and temperature over the last 1 to 30 minutes.

![Servo history](/docs/screenshots/servo-history.png)

## Packet log

In **Passthrough** and **Snoop** mode the board decodes every packet on the bus.
The log can be downloaded as CSV, and telemetry that the PC or other controller
reads from the servos also updates the status page.

![Packet log](/docs/screenshots/packet-log.png)

## Settings

By default the board starts a WiFi access point:

| Setting | Default value |
|---|---|
| SSID | `FTServo` |
| Password | `12345678` |
| Address | http://192.168.4.1 |
| mDNS | http://servos.local |

It can also be configured to join an existing network. Switch between access
point and network mode on the settings page, or hold **BOOT** for 2 seconds;
either way the board restarts.

The left LED shows WiFi status:

| Left LED | WiFi status |
|---|---|
| blue | Access point |
| green | Connected to a network |
| yellow | Connecting |
| red | Error |

The settings page also sets the bus baud rate and telemetry poll rate, and
installs firmware updates.

![Settings](/docs/screenshots/settings.png)

## Bus modes

| Mode | Who drives the bus | Right LED |
|---|---|---|
| **Normal** | The board scans, polls and commands the servos | off |
| **Passthrough** | A PC tool (e.g. Feetech debug software) over the board's USB serial port | green |
| **Snoop** | Another controller; the board only listens and never transmits | magenta |

Switch modes in the web app, or triple-click **BOOT**, which also works when
the web app can't be reached.

![Mode selection](/docs/screenshots/mode.png)

### Normal

Power the board from the barrel jack or through the servo connector.

![Normal mode wiring](/docs/diagrams/normal.svg)

### Passthrough

Connect the PC to the USB-C port. Everything it sends is forwarded to the
servos, and their replies go back to the PC.

![Passthrough mode wiring](/docs/diagrams/passthrough.svg)

### Snoop

Connect the other controller to the bottom servo connector. The board is
powered from the bus.

![Snoop mode wiring](/docs/diagrams/snoop.svg)

## Utilities

[`utils/`](utils/README.md) has small Python scripts for scanning, moving and
monitoring servos over a serial port, useful for trying out Passthrough and
Snoop mode.
