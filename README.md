# Finger Gate Opener

A fingerprint-operated pedestrian gate opener. The repository also contains
a 3D-printable enclosure for the R558S sensor.

Deferred tasks and future plans are listed in [`TODO.md`](TODO.md).

## ESP32-C3 SuperMini firmware

The [`firmware/`](firmware/) directory contains ESP-IDF firmware without Arduino:
local R558S recognition, HTTPS administration, Wi-Fi recovery, a persistent
audit journal and a LAN API for Atlas. GPIO8 (active-low LED) and GPIO10
(active-high H-trigger relay module input) produce a one-second opening pulse.
The relay module must be bench-tested separately before connecting COM/NO.

### Set up ESP-IDF

ESP-IDF 5.x is required. For example, install ESP-IDF 5.5.3 in your home
directory on Linux:

```sh
mkdir -p ~/esp
git clone --recursive --branch v5.5.3 https://github.com/espressif/esp-idf.git ~/esp/esp-idf-v5.5.3
~/esp/esp-idf-v5.5.3/install.sh esp32c3
```

Before each build, open a new shell and activate the environment:

```sh
. ~/esp/esp-idf-v5.5.3/export.sh
```

### Build and flash

Shared components are included as the Git submodule
[`esp-device-components`](https://github.com/kozachenkoartem/esp-device-components)
at `firmware/shared/esp-device-components`. The project pins a specific submodule
commit for reproducible builds. After a normal clone, initialize it from the
repository root:

```sh
git submodule update --init --recursive
```

This step is automatic with `git clone --recurse-submodules`. Repeat the command
after switching branches or updating the project to obtain the pinned version.

The shared repository provides the event journal, SNTP time service, storage,
Wi-Fi settings, authentication, TLS, OTA and web interface components. Their
source and documentation are in the submodule.

Connect the ESP32-C3 SuperMini using a USB data cable. Identify its serial port,
for example with `ls /dev/ttyACM* /dev/ttyUSB*`; it is shown as `<PORT>` below.

```sh
idf.py -C firmware set-target esp32c3
idf.py -C firmware build
idf.py -C firmware -p <PORT> flash
idf.py -C firmware -p <PORT> monitor
```

Press `Ctrl-]` to exit the monitor. Expected output includes diagnostics, HTTPS
startup and connection to the saved Wi-Fi network. GPIO8 indicates opening with
a one-second pulse on an authorized fingerprint match or Atlas command.

### HTTPS administration

After connecting to Wi-Fi, open `https://finger-gate-XXXX.local/` or
`https://<board-IP>/`. Initial credentials are `admin` / `admin`; the password
must be changed. The device certificate is self-signed. Setup, API and validation
are described in [`docs/https-admin.md`](docs/https-admin.md).

The event transport is selected at build time: MQTT is the default, while SSE
and None are mutually exclusive alternatives. MQTT publishes events only over
unencrypted TCP in a trusted LAN and does not accept control commands. See
[`docs/mqtt.md`](docs/mqtt.md) for setup, broker ACLs, topics and recovery.
The versioned REST API for the trusted local Atlas hub uses a bearer token,
device certificate pinning and the audit journal in every build; SSE is available
only in an SSE build. REST remains on `https://<host>:443`, while SSE is available
only at `https://<host>:8443/api/v1/events/stream`. Both ports use the same TLS
identity. The contract, single SSE-client limit, idempotent gate commands and
USB partition migration warning are documented in [`docs/hub-api.md`](docs/hub-api.md).

The temporary recovery AP and changing Wi-Fi without resetting data are described in
[`docs/network-recovery.md`](docs/network-recovery.md).

## R558S fingerprint sensor

The R558S is a capacitive fingerprint module with built-in processing and
template storage. It enrolls fingerprints and searches for matches independently;
the controller exchanges commands and results with it over UART.

| Characteristic | Value |
| --- | --- |
| Power and logic levels | 3.3 V |
| Interface | UART, 57,600 baud |
| Template capacity | Up to 100 fingerprints |
| Panel opening diameter | About 19 mm (19.1 mm in the printed enclosure) |
| Outer bezel diameter | 21 mm (measured on the available unit) |
| Indicator | Built-in LED illumination |

The sensor `RX` input is not 5 V tolerant. With 5 V logic, use a level shifter or
resistor divider between board `TX` and sensor `RX`. Cross-connect UART lines:
sensor `TX` to controller `RX`, and sensor `RX` to controller `TX`.

Protocol and electrical reference: [R558-S manual (PDF)](https://cdn-shop.adafruit.com/product-files/4750/R558-S_fingerprint_module_user_manual-V1.1_1___2___1_.pdf).
Before wiring, verify pinout and voltage limits against the documentation for
your sensor revision; wire colors alone do not guarantee correct connections.

For touch testing, connect the module with power disconnected:

| R558S | ESP32-C3 SuperMini |
| --- | --- |
| VCC | 3.3 V |
| GND | GND |
| TX | GPIO4 (RX) |
| RX | GPIO2 (TX) |
| TOUCH_OUT | GPIO3 (input without internal pull-up) |

Enrollment, roles and deletion are available through the protected HTTPS portal.
Recognition runs locally without the network; an authorized finger produces a
one-second opening pulse on GPIO8 and GPIO10. Test procedures are described in
[`docs/fingerprint-access.md`](docs/fingerprint-access.md).

The verified protocol format and bench enrollment results are documented in
[`docs/r558s-protocol.md`](docs/r558s-protocol.md).

## ESP32-C3 wiring

![R558S to ESP32-C3 SuperMini wiring](docs/r558s-esp32c3-wiring.png)

The diagram shows connections by ESP32-C3 SuperMini pin label and the wire colors
of this project's particular R558S cable. A vector version is available:
[wiring diagram (SVG)](docs/r558s-esp32c3-wiring.svg).

Power the sensor at 3.3 V only. The full diagram also shows GPIO10 for relay
control and GPIO5 for the gate dry contact. USB power is suitable for bench
logic tests; verify power sufficiency for the actual relay module by measuring
its current and the 3.3 V rail voltage drop.

## Relay and gate contact

| ESP32-C3 | Purpose |
| --- | --- |
| GPIO2 | UART TX to R558S RX |
| GPIO3 | R558S TOUCH_OUT |
| GPIO4 | UART RX from R558S TX |
| GPIO5 | Optional gate dry contact to GND |
| GPIO8 | Built-in active-low opening-pulse LED |
| GPIO10 | Active-high H-trigger relay module IN |

GPIO2/3/4 remain assigned to R558S. GPIO5 uses an internal pull-up and must not
receive external voltage. GPIO10 drives only IN: COM/NO are isolated relay
contacts, not ESP32 pins. Full wiring, GPIO5 cable protection, NC/NO and the
required bench test are described in
[`docs/relay-door-sensor.md`](docs/relay-door-sensor.md).

## Sensor enclosure

The [`STL/`](STL/) directory contains an enclosure for mounting the R558S in a
gate or other panel. It has rounded outer edges, a central sensor opening, an
internal recess and a semicircular rear cable channel.

| Model parameter | Value |
| --- | --- |
| Outer dimensions | 32 × 32 × 14 mm |
| Corner radius | 7 mm |
| Sensor opening | 19.1 mm diameter |
| Internal recess | 23 mm diameter |
| Front wall thickness | 2 mm |
| Cable channel | Semicircular, 1.5 mm radius, 0.8 mm deeper than the previous version |

### Enclosure files

| File | Purpose |
| --- | --- |
| [`STL/R558S_case_v3_deeper_round_channel.stl`](STL/R558S_case_v3_deeper_round_channel.stl) | Mesh for 3D printing. |
| [`STL/R558S_case_v3_deeper_round_channel.step`](STL/R558S_case_v3_deeper_round_channel.step) | STEP geometry for viewing and CAD editing. |
| [`STL/R558S_case_v3_deeper_round_channel.py`](STL/R558S_case_v3_deeper_round_channel.py) | Parametric CadQuery source; edit constants at the top and re-export STL and STEP. |

The source requires Python and CadQuery. The script overwrites the STL and STEP
files of the same name in `STL/`.
