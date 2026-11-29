# Bus Servo Configurator

A WiFi control app for the [Waveshare ESP32 Servo Driver Expansion Board](https://www.waveshare.com/product/servo-driver-with-esp32.htm)

![Servos](/docs/screenshots/status.png)

## Servo configuration

Servos can be controlled and configured through the app.

![Servos](/docs/screenshots/servos.png)

![Servo configuration](/docs/screenshots/servo-configuration.png)

![Servo history](/docs/screenshots/servo-history.png)

## Packet snppoing

When in **Passthrough** or **Snoop** mode the controller listens passively on the bus.
The board logs and decodes bus packets and makes them available as `CVS` download. If 
the PC or another controller queries telemetry from the servos the board also updates the 
status page.

![Package log](/docs/screenshots/packet-log.png)


## Settings

### WiFi

By default the board creats a WiFi AP with the following settings: 

* SSID: FTServo
* Password: 12345678
* IP: 192.168.4.1

The board can be configured to join an existing network.

### Other settings

Bus baud rate and telemetry poll rate can changed.

### Firmware update

The board also supports updating the firmware from this page.


![Servos](/docs/screenshots/settings.png)


## Servo bus modes

The contol app can be in on of three modes:

* **Normal**: the controller scans, polls and commands the servos.
* **Passthrough**: a PC tool (for example the Feetech debug software) talks to
  the servos directly through the console serial port.
* **Snoop**: another controller owns the bus and this board only listens. It
  never transmits on the servo UART.

A triple click on GPIO0 cycles normal → passthrough → snoop →
normal, which also works when the web UI is unreachable.

![Mode selection](/docs/screenshots/mode.png)

### Standalone (Normal mode)

In standalone mode the board only needs power either from the barrel jack or servo connector.

![Servos](/docs/photos/standalone.jpg)

### Passthrough

In passthrough mode the servos can be controlled from a PC, and all traffic from the USB serial port is forwarded to the bus.

![Servos](/docs/photos/passthrough.jpg)

### Snoop

In snoop mode another controller on the bus can control the servos, and the board is powered from the bus.

![Servos](/docs/photos/snoop.jpg)
