#!/usr/bin/env python3
"""Generate the wiring diagrams for the three servo bus modes.

Run from anywhere:  python3 docs/diagrams/generate.py
Writes normal.svg, passthrough.svg and snoop.svg next to this script.
"""
from pathlib import Path
import math

W, H = 940, 505
H_TALL = 635                               # passthrough and snoop need room below the board

# Board geometry (proportions follow the Waveshare top-view photo, ~2.15:1)
BX, BY, BW, BH = 320, 215, 300, 140
STUB = 22                                  # length of the 3-wire stub leaving a connector
TOP_PORT = (BX + 75, BY + 3 - STUB)        # servo connector, top-left, opens upward
BOTTOM_PORT = (BX + 75, BY + BH - 3 + STUB)  # servo connector, bottom-left, opens downward
DC_JACK = (BX - 12, BY + 70)               # barrel jack sticking out of the left edge
USB_C = (BX + 241, BY + BH + 4)            # USB-C, bottom-right, opens downward
WIFI = (BX + BW + 22, BY + 6)

SERVOS = [(712, 72, -50), (852, 72, -20)]  # hub centre x, y and horn angle (deg, 0 = right)
SERVO_SCALE = 0.33
BUS_Y = 160                                # height of the daisy-chain cable run

STYLE = """
<style>
  :root { --bg:#ffffff; --fg:#1f2328; --muted:#59636e; --card:#f6f8fa; --stroke:#d1d9e0;
          --bus:#2f6fd6; --pwr:#d1242f; --usb:#6e7781; --wifi:#1a7f37; --note:#9a6700; }
  @media (prefers-color-scheme: dark) {
    :root { --bg:#0d1117; --fg:#e6edf3; --muted:#9198a1; --card:#161b22; --stroke:#3d444d;
            --bus:#4d8ff0; --pwr:#f85149; --usb:#9198a1; --wifi:#3fb950; --note:#d29922; }
  }
  text { font-family: -apple-system, "Segoe UI", Helvetica, Arial, sans-serif; fill: var(--fg); }
  .title { font-size: 22px; font-weight: 700; }
  .sub { font-size: 14px; fill: var(--muted); }
  .lbl { font-size: 13px; }
  .small { font-size: 11px; fill: var(--muted); }
  .pcb { font-size: 9px; fill: #c9d1d9; }
  .note { font-size: 12px; fill: var(--note); font-style: italic; }
  .card { fill: var(--card); stroke: var(--stroke); stroke-width: 1.5; }
  .bus { fill: none; stroke: var(--bus); stroke-width: 6; stroke-linecap: round; stroke-linejoin: round; }
  .pwr { fill: none; stroke: var(--pwr); stroke-width: 4; stroke-linecap: round; stroke-linejoin: round; }
  .usb { fill: none; stroke: var(--usb); stroke-width: 5; stroke-linecap: round; stroke-linejoin: round; }
  .wifi { fill: none; stroke: var(--wifi); stroke-width: 2.5; stroke-dasharray: 7 6; stroke-linecap: round; }
  .flow { fill: none; stroke: var(--fg); stroke-width: 1.5; marker-end: url(#arrow); }
  .flow2 { fill: none; stroke: var(--fg); stroke-width: 1.5; marker-end: url(#arrow); marker-start: url(#arrow-start); }
</style>
<defs>
  <filter id="glow" x="-50%" y="-50%" width="200%" height="200%"><feGaussianBlur stdDeviation="3"/></filter>
  <marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" markerHeight="7" orient="auto">
    <path d="M0,0 L10,5 L0,10 z" style="fill: var(--fg)"/>
  </marker>
  <marker id="arrow-start" viewBox="0 0 10 10" refX="1" refY="5" markerWidth="7" markerHeight="7" orient="auto">
    <path d="M10,0 L0,5 L10,10 z" style="fill: var(--fg)"/>
  </marker>
</defs>
"""


def path(pts, cls):
    d = "M" + " L".join(f"{x},{y}" for x, y in pts)
    return f'<path class="{cls}" d="{d}"/>'


def text(x, y, s, cls="lbl", anchor="start"):
    return f'<text x="{x}" y="{y}" class="{cls}" text-anchor="{anchor}">{s}</text>'


def connector(cx, y, up, used=True):
    """3-pin JST connector (S V G) centred on cx; the opening faces up or down."""
    w, h = 46, 18
    top = y if up else y - h
    out = [f'<rect x="{cx - w / 2}" y="{top}" width="{w}" height="{h}" rx="2" fill="#f2f2f2" stroke="#9a9a9a"/>',
           f'<rect x="{cx - w / 2 + 4}" y="{top + (2 if up else 6)}" width="{w - 8}" height="10" rx="1" fill="#dcdcdc"/>']
    for i, col in enumerate(("#ffffff", "#d1242f", "#111111")):   # S V G
        px = cx - 13 + i * 13
        out.append(f'<circle cx="{px}" cy="{top + h / 2}" r="2.6" fill="#b08d57"/>')
        if used:
            y0, y1 = (top + h / 2, top - STUB + 3) if up else (top + h / 2, top + h + STUB - 3)
            out.append(f'<line x1="{px}" y1="{y0}" x2="{px}" y2="{y1}" stroke="#444" stroke-width="5" stroke-linecap="round"/>')
            out.append(f'<line x1="{px}" y1="{y0}" x2="{px}" y2="{y1}" stroke="{col}" stroke-width="3" stroke-linecap="round"/>')
    return out


MONO = "fill: #4fc3f7; font-family: 'DejaVu Sans Mono', Menlo, Consolas, monospace"


def oled(x, y, mode):
    """128x32 screen as main/display.cpp draws it in the default AP mode.

    Mode label in helvB12 at baseline 12, Wi-Fi status in 6x10 at baseline 21,
    SSID left and IP right-aligned at baseline 30 (all in display pixels).
    """
    k = 132 / 128
    mono = 'font-size="10" lengthAdjust="spacingAndGlyphs"'
    return [f'<g transform="translate({x} {y}) scale({k})" style="fill: #4fc3f7">',
            f'<text x="0" y="12" font-size="12.5" font-weight="700" '
            f'style="fill: #4fc3f7; font-family: Helvetica, Arial, sans-serif">{mode}</text>',
            f'<text x="0" y="21" {mono} textLength="{8 * 6}" style="{MONO}">AP READY</text>',
            f'<text x="0" y="30" {mono} textLength="{7 * 6}" style="{MONO}">FTServo</text>',
            f'<text x="128" y="30" {mono} textLength="{11 * 6}" text-anchor="end" style="{MONO}">192.168.4.1</text>',
            '</g>']


def board(mode, top_used=True, bottom_used=False, dc_used=True):
    x, y = BX, BY
    o = lambda dx, dy: (x + dx, y + dy)
    out = [
        f'<rect x="{x}" y="{y}" width="{BW}" height="{BH}" rx="14" fill="#16191d" stroke="#57606a" stroke-width="1.5"/>',
    ]
    # mounting holes (four corners)
    for dx, dy in ((13, 13), (BW - 13, 13), (13, BH - 13), (BW - 13, BH - 13)):
        cx, cy = o(dx, dy)
        out += [f'<circle cx="{cx}" cy="{cy}" r="9.5" fill="#c9cdd2"/>',
                f'<circle cx="{cx}" cy="{cy}" r="5.5" style="fill: var(--bg)"/>']
    # barrel jack
    out += [f'<rect x="{x - 12}" y="{y + 46}" width="58" height="48" rx="2" fill="#050505" stroke="#3a3a3a"/>',
            f'<rect x="{x - 12}" y="{y + 52}" width="10" height="36" fill="#1e1e1e"/>',
            text(x + 6, y + 106, "DC 6~12V", "pcb")]
    # OLED strip with flex cable
    out += [f'<rect x="{x + 111}" y="{y + 9}" width="142" height="50" rx="2" fill="#2a2d33"/>',
            f'<rect x="{x + 115}" y="{y + 13}" width="134" height="42" fill="#04121f"/>',
            f'<rect x="{x + 253}" y="{y + 12}" width="7" height="44" fill="#b9772b"/>',
            *oled(x + 116, y + 17, mode)]
    # servo connectors
    out += connector(x + 75, y + 3, up=True, used=top_used)
    out += [text(x + 75, y + 32, "S  V  G", "pcb", "middle")]
    out += connector(x + 75, y + BH - 3, up=False, used=bottom_used)
    out += [text(x + 49, y + BH - 6, "S V G", "pcb", "end")]
    # CP2102 USB-serial chip, buck inductor and a few passives
    out += [f'<rect x="{x + 166}" y="{y + 76}" width="24" height="24" fill="#22252a" stroke="#555"/>',
            f'<rect x="{x + 84}" y="{y + 80}" width="14" height="14" rx="2" fill="#2b2b2b" stroke="#555"/>']
    for dx, dy in ((58, 52), (58, 60), (64, 82), (64, 92), (122, 76), (122, 86), (205, 80), (226, 66), (240, 66)):
        cx, cy = o(dx, dy)
        out.append(f'<rect x="{cx}" y="{cy}" width="8" height="4" fill="#8a6a44"/>')
    # RGB LEDs as main/status_led.cpp drives them: LED 1 (left) = Wi-Fi, blue in AP mode;
    # LED 2 (right) = bus mode, off in normal, green in passthrough, magenta in snoop.
    mode_colour = {"PASSTHROUGH": "#2ee05a", "SNOOP": "#e040fb"}.get(mode)
    for dx, colour in ((116, "#3d8bff"), (152, mode_colour)):
        cx, cy = o(dx, 112)
        out.append(f'<rect x="{cx}" y="{cy}" width="18" height="18" rx="2" fill="#f4f4f4"/>')
        if colour:
            out += [f'<circle cx="{cx + 9}" cy="{cy + 9}" r="13" fill="{colour}" opacity="0.35" filter="url(#glow)"/>',
                    f'<circle cx="{cx + 9}" cy="{cy + 9}" r="6" fill="{colour}"/>',
                    f'<circle cx="{cx + 9}" cy="{cy + 9}" r="2.5" fill="#ffffff" opacity="0.8"/>']
        else:
            out.append(f'<circle cx="{cx + 9}" cy="{cy + 9}" r="5" fill="#d9d9d9"/>')
    # PWR LED
    out += [f'<rect x="{x + 208}" y="{y + 117}" width="5" height="8" fill="#d1242f"/>',
            text(x + 210, y + 134, "PWR", "pcb", "middle")]
    # USB-C (opening downward, overhanging the bottom edge)
    out += [f'<rect x="{x + 228}" y="{y + 104}" width="27" height="40" rx="3" fill="#b7bcc3" stroke="#6b7078"/>',
            f'<rect x="{x + 233}" y="{y + 128}" width="17" height="12" rx="4" fill="#3a3f46"/>',
            f'<text x="{x + 270}" y="{y + 126}" class="pcb" transform="rotate(-90 {x + 270} {y + 126})">USB</text>']
    # BOOT (GPIO0) and EN buttons
    for dy, label in ((39, "BOOT"), (101, "EN")):
        cx, cy = o(BW - 16, dy)
        out += [f'<rect x="{cx - 9}" y="{cy - 9}" width="18" height="18" rx="2" fill="#c9cdd2"/>',
                f'<circle cx="{cx}" cy="{cy}" r="5" fill="#2b2f35"/>',
                text(cx, cy + 20, label, "pcb", "middle") if label == "BOOT"
                else text(cx - 13, cy + 3, label, "pcb", "end")]
    out.append(text(x + 115, y - 10, "ESP32 Servo Driver board", "lbl"))
    # WiFi symbol (the ESP32 module sits on the back of the board)
    wx, wy = WIFI
    for r in (6, 11, 16):
        out.append(f'<path d="M{wx - r * 0.7},{wy - r * 0.7 + 8} A{r},{r} 0 0 1 {wx + r * 0.7},{wy - r * 0.7 + 8}" '
                   f'fill="none" style="stroke: var(--wifi)" stroke-width="2"/>')
    out.append(f'<circle cx="{wx}" cy="{wy + 8}" r="2" style="fill: var(--wifi)"/>')
    return out


def servo(cx, cy, angle, ident):
    """Feetech STS servo seen from the horn side, ported from web/src/components/ServoPositionGraphic.svelte."""
    hub, tip = 72, 225
    ta = math.acos(hub / tip)
    tx, ty = hub * math.cos(ta), hub * math.sin(ta)
    horn = f"M {tip} 0 L {tx:.1f} {ty:.1f} A {hub} {hub} 0 1 1 {tx:.1f} -{ty:.1f} Z"
    k = SERVO_SCALE
    g = [f'<g transform="translate({cx} {cy}) scale({k})">',
         '<rect x="-88" y="-102" width="176" height="310" rx="9" fill="#1b1d1c" stroke="#57606a" stroke-width="3"/>',
         '<rect x="-82" y="-96" width="164" height="168" rx="6" fill="#232625" stroke="#303432" stroke-width="2"/>',
         '<line x1="-88" y1="78" x2="88" y2="78" stroke="#0d0e0d" stroke-width="3"/>']
    for x, y in ((-70, -82), (70, -82), (-70, 192), (70, 192)):
        g += [f'<circle cx="{x}" cy="{y}" r="7" fill="#3a3e3b"/>', f'<circle cx="{x}" cy="{y}" r="3" fill="#121312"/>']
    g += ['<g transform="translate(-6 148)">',
          '<rect x="-36" y="-56" width="72" height="112" rx="3" fill="#151716" stroke="#4b504c" stroke-width="2"/>',
          '<line x1="-2" y1="-48" x2="-2" y2="48" stroke="#7d9c35" stroke-width="1.5"/>',
          '<text transform="translate(-12 0) rotate(-90)" text-anchor="middle" dominant-baseline="middle" '
          'font-size="15" font-weight="700" letter-spacing="1.5" style="fill: #a8c84a">BUS SERVO</text>',
          '<text transform="translate(16 0) rotate(-90)" text-anchor="middle" dominant-baseline="middle" '
          'font-size="15" font-weight="700" font-style="italic" style="fill: #7d9c35">Smart Servo</text>',
          '</g>',
          f'<g transform="rotate({angle})">',
          f'<path d="{horn}" fill="#e2333f" stroke="#b51f2c" stroke-width="4" stroke-linejoin="round"/>']
    for a in (0, 90, 180, 270):
        g += [f'<g transform="rotate({a}) translate(53 0)">',
              '<circle r="14" fill="#3d3a2f"/><circle r="10" fill="#2a2820" stroke="#6d6857" stroke-width="2"/>',
              '<path d="M 5 0 L 2.5 4.3 L -2.5 4.3 L -5 0 L -2.5 -4.3 L 2.5 -4.3 Z" fill="#0e0e0b"/></g>']
    g += ['</g>', '</g>']
    g.append(text(cx - 36, cy + 40, f"ID {ident}", "lbl", "end"))
    return g


def servo_sockets(cx, cy):
    """Bus attachment points (left, right); the cable ends hidden behind the servo body."""
    y = cy + 170 * SERVO_SCALE
    return (cx - 40 * SERVO_SCALE, y), (cx + 40 * SERVO_SCALE, y)


def servos_and_bus():
    (s1x, s1y, a1), (s2x, s2y, a2) = SERVOS
    (l1, r1), (l2, _) = servo_sockets(s1x, s1y), servo_sockets(s2x, s2y)
    return [
        path([TOP_PORT, (TOP_PORT[0], BUS_Y), (l1[0], BUS_Y), l1], "bus"),
        path([r1, (r1[0], BUS_Y), (l2[0], BUS_Y), l2], "bus"),
        *servo(s1x, s1y, a1, 1),
        *servo(s2x, s2y, a2, 2),
        text((TOP_PORT[0] + l1[0]) / 2, BUS_Y - 10, "servo bus", "small", "middle"),
    ]


def psu(x, y, label="6–12 V DC supply"):
    return [
        f'<rect class="card" x="{x}" y="{y}" width="150" height="56" rx="8"/>',
        text(x + 75, y + 24, "Power supply", "lbl", "middle"),
        text(x + 75, y + 42, label, "small", "middle"),
    ]


def phone(x, y, caption):
    return [
        f'<rect class="card" x="{x}" y="{y}" width="46" height="84" rx="8"/>',
        f'<rect x="{x + 5}" y="{y + 10}" width="36" height="58" rx="2" style="fill: var(--wifi); opacity: .25"/>',
        f'<circle cx="{x + 23}" cy="{y + 76}" r="3" style="fill: var(--muted)"/>',
        text(x + 60, y + 34, "Web UI", "lbl"),
        text(x + 60, y + 52, caption, "small"),
    ]


def laptop(x, y, title, caption):
    return [
        f'<rect class="card" x="{x}" y="{y}" width="120" height="74" rx="6"/>',
        f'<rect x="{x + 8}" y="{y + 8}" width="104" height="58" rx="2" style="fill: var(--usb); opacity: .25"/>',
        f'<path d="M{x - 14},{y + 74} L{x + 134},{y + 74} L{x + 124},{y + 86} L{x - 4},{y + 86} z" class="card"/>',
        text(x + 60, y + 104, title, "lbl", "middle"),
        text(x + 60, y + 120, caption, "small", "middle"),
    ]


def legend(items, h=H):
    out = []
    x = 30
    y = h - 22
    for cls, label in items:
        if cls == "wifi":
            out.append(f'<line class="wifi" x1="{x}" y1="{y}" x2="{x + 34}" y2="{y}"/>')
        else:
            out.append(f'<line class="{cls}" x1="{x}" y1="{y}" x2="{x + 34}" y2="{y}"/>')
        out.append(text(x + 44, y + 4, label, "small"))
        x += 44 + len(label) * 6.4 + 30
    return out


def wifi_link(px, py):
    wx, wy = WIFI
    return f'<path class="wifi" d="M{wx + 18},{wy + 4} Q{px + 60},{wy} {px + 23},{py - 6}"/>'


def header(title, sub):
    return [text(30, 40, title, "title"), text(30, 64, sub, "sub")]


def svg(body, desc, h=H):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {h}" width="{W}" height="{h}" '
            f'role="img" aria-label="{desc}">\n<title>{desc}</title>\n{STYLE}\n'
            f'<rect width="{W}" height="{h}" rx="12" style="fill: var(--bg)"/>\n'
            + "\n".join(body) + "\n</svg>\n")


LEGEND_BASE = [("bus", "Servo bus (S/V/G)"), ("pwr", "Power"), ("wifi", "WiFi")]

PHONE_POS = (760, 370)


def normal():
    body = header("Normal (standalone)", "The board scans, polls and commands the servos itself.")
    body += [path([(190, DC_JACK[1]), DC_JACK], "pwr")]
    body += psu(40, DC_JACK[1] - 28)
    body += servos_and_bus()
    body += board("NORMAL")
    body += [wifi_link(*PHONE_POS)]
    body += phone(*PHONE_POS, "control &amp; configure")
    body += [text(30, 92, "Power from the barrel jack or through the servo connector.", "note")]
    body += legend(LEGEND_BASE)
    return svg(body, "Normal mode wiring: power supply into the board, servos daisy-chained on the servo bus, web UI over WiFi")


def passthrough():
    body = header("Passthrough", "A PC tool talks to the servos through the board's USB serial port.")
    body += [path([(190, DC_JACK[1]), DC_JACK], "pwr")]
    body += psu(40, DC_JACK[1] - 28)
    body += servos_and_bus()
    body += board("PASSTHROUGH")
    lx, ly = 501, 450
    body += [path([USB_C, (USB_C[0], ly)], "usb")]
    body += laptop(lx, ly, "PC", "Feetech debug software")
    body += [path([(USB_C[0] + 24, ly - 4), (USB_C[0] + 24, USB_C[1] + 4)], "flow2"),
             text(USB_C[0] + 32, USB_C[1] + 24, "USB serial", "small")]
    body += [path([(TOP_PORT[0] - 24, BY - 24), (TOP_PORT[0] - 24, BUS_Y - 34)], "flow2"),
             text(TOP_PORT[0] - 32, BUS_Y - 4, "forwarded", "small", "end")]
    body += [wifi_link(*PHONE_POS)]
    body += phone(*PHONE_POS, "packet log &amp; status")
    body += [text(30, 92, "USB traffic is forwarded to the bus, replies are sent back to the PC.", "note")]
    body += legend(LEGEND_BASE + [("usb", "USB")], H_TALL)
    return svg(body, "Passthrough mode wiring: PC on USB-C, power supply into the board, servos on the servo bus", H_TALL)


def snoop():
    body = header("Snoop", "Another controller owns the bus; the board only listens.")
    ax, ay, aw, ah = 40, 450, 200, 100
    lx, ly = 350, 463
    bus_y = BOTTOM_PORT[1] + 18
    # power into the other controller
    body += [path([(115, DC_JACK[1] + 28), (115, ay)], "pwr")]
    body += psu(40, DC_JACK[1] - 28)
    # bus from the other controller to the board's bottom servo connector
    body += [path([(ax + aw - 30, ay), (ax + aw - 30, bus_y), (BOTTOM_PORT[0], bus_y), BOTTOM_PORT], "bus")]
    body += servos_and_bus()
    body += board("SNOOP", bottom_used=True, dc_used=False)
    # other controller
    body += [f'<rect x="{ax}" y="{ay}" width="{aw}" height="{ah}" rx="8" fill="#16191d" stroke="#57606a"/>',
             f'<rect x="{ax + aw - 53}" y="{ay - 6}" width="46" height="16" rx="2" fill="#f2f2f2" stroke="#9a9a9a"/>',
             text(ax + aw / 2, ay + 40, "Other controller", "pcb", "middle").replace('class="pcb"', 'class="pcb" font-size="13"'),
             text(ax + aw / 2, ay + 58, "e.g. Bus Servo Adapter", "pcb", "middle"),
             text(ax + aw / 2, ay + 74, "(PC, robot, ...)", "pcb", "middle")]
    body += [path([(ax + aw, ly + 37), (lx, ly + 37)], "usb")]
    body += laptop(lx, ly, "Host", "drives the servos")
    # listen-only arrow next to the bottom connector
    rx = BOTTOM_PORT[0] + 34
    body += [path([(rx, BY + BH + 32), (rx, BY + BH + 6)], "flow"),
             text(rx + 8, BY + BH + 24, "RX only", "small")]
    body += [text(DC_JACK[0] - 8, DC_JACK[1] - 34, "not used", "small", "end")]
    body += [wifi_link(*PHONE_POS)]
    body += phone(*PHONE_POS, "packet log &amp; status")
    body += [text(30, 92, "Board is powered from the bus and never transmits on it.", "note")]
    body += legend(LEGEND_BASE + [("usb", "USB")], H_TALL)
    return svg(body, "Snoop mode wiring: another controller powers and drives the bus, the board listens on its bottom servo connector", H_TALL)


if __name__ == "__main__":
    here = Path(__file__).resolve().parent
    for name, fn in (("normal", normal), ("passthrough", passthrough), ("snoop", snoop)):
        (here / f"{name}.svg").write_text(fn(), encoding="utf-8")
        print(f"wrote {here / (name + '.svg')}")
