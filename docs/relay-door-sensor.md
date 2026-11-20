# Relay And Door Sensor

## Pin And Wiring Contract

| ESP32-C3 | Connection | Active level / note |
| --- | --- | --- |
| GPIO2 | UART TX to R558S RX | UART; reserved for R558S |
| GPIO3 | R558S TOUCH_OUT | input; reserved for R558S |
| GPIO4 | UART RX from R558S TX | UART; reserved for R558S |
| GPIO5 | optional dry gate contact to GND | `INPUT_PULLUP`; no external voltage |
| GPIO8 | board LED | low during a gate pulse |
| GPIO10 | relay module `IN` | high for a H-trigger 3.3 V relay module |
| 3V3/GND | R558S and relay-control supply / common logic ground | size the supply for the selected module |

GPIO10 drives only the relay module's logic input. `COM` and `NO` are isolated
relay contacts, not ESP32 pins; after acceptance they may be wired in parallel
with the gate opener's existing push button. The firmware does not control an
electric lock and does not provide power through COM/NO.

GPIO10 has no software-guaranteed level before firmware configures it. In normal
operation GPIO8 is high and GPIO10 is low; a granted fingerprint or executed Hub
gate command drives GPIO8 low and GPIO10 high for the same nominal 1000 ms pulse.
An accepted Hub command can still be rejected later by the normal actuator or
cooldown rules. The physical relay must not be attached to the opener until its
startup and reset behavior has been measured on the actual board.

GPIO5 accepts only a dry contact to GND. The HTTPS setting selects `nc` when a
low input means a closed gate, or `no` when a high input means a closed gate.
Sampling is nominally every 10 ms and a changed level must remain stable for
75 ms. Boot, enablement, and NC/NO changes establish a baseline without a door
event. When disabled, the reported state is `unknown`.

For an outdoor GPIO5 cable, use a twisted pair with GND, a series resistor at
the ESP32, and local ESD/TVS protection selected for the cable and environment.
The internal pull-up is not surge protection. Never apply an external voltage to
GPIO5.

## Door Events

After the baseline, each stable physical transition is retained as one
`door.opened` or `door.closed` event with source `door_sensor`. These events
describe contact movement only. They do not grant or deny fingerprint access,
do not request a relay pulse, and do not report that COM/NO changed state.

An access or relay decision is a separate event. For example, a Hub request to
open the gate is a `gate.*` event with source `hub`; a physical contact transition
may be absent, delayed, or have a different result.

The exact REST representation of an opened transition is:

```json
{
  "id": "7:42",
  "event": "door.opened",
  "source_name": "door_sensor",
  "door_state": "open",
  "elapsed_ms": 123456,
  "timestamp_ms": 1732032000123,
  "slot": 0,
  "name": "",
  "request_id": "",
  "type": 7,
  "type_name": "door",
  "result": 5,
  "result_name": "opened",
  "source": 4
}
```

The SSE frame retains string `type` and `result`, while `source` stays numeric:

```text
id: 7:42
event: door.opened
data: {"id":"7:42","event":"door.opened","source_name":"door_sensor","door_state":"open","elapsed_ms":123456,"timestamp_ms":1732032000123,"slot":0,"name":"","request_id":"","type":"door","result":"opened","source":4}
```

`timestamp_ms` is nullable; see [`hub-api.md`](hub-api.md) for timestamp and
retention semantics.

## Bench Procedure

This procedure is required before connecting COM/NO to the gate opener. It is a
measurement procedure, not evidence that this repository has tested your relay,
power supply, gate controller, or cable installation.

1. Leave COM/NO disconnected. Verify the board identity and the intended safe
   flash procedure; do not erase NVS or the audit partition. At idle, measure
   GPIO10 low and GPIO8 high. Request one authorized pulse and measure GPIO10
   high and GPIO8 low, then their return to idle. Record the observed timing;
   do not infer an electrical 1000 ms pulse from software alone.
2. With COM/NO still disconnected, connect only relay-control 3V3, GND, and IN
   to GPIO10. Measure the relay module's required current, supply voltage, and
   any 3V3 droop at idle and during a pulse. Do not assume USB supplies adequate
   current for an arbitrary relay module.
3. Power-cycle and reset the ESP32 repeatedly with the relay connected only on
   its control side. Observe and record any relay click or output change. GPIO10
   is uncertain before firmware start, so any startup/reset actuation fails this
   acceptance for connecting COM/NO.
4. With power removed before rewiring, connect a temporary button between GPIO5
   and GND. Enable the sensor in HTTPS, test both `nc` and `no`, and verify one
   debounced `door.opened`/`door.closed` event per stable transition. Repeat
   while generating normal audit activity if the installation needs that load.
5. Only after the preceding observations are acceptable, and with the gate
   opener's own wiring understood, connect COM/NO in parallel with its existing
   button. Test power-on, reset, one authorized pulse, cooldown, and no-network
   local fingerprint access under supervision.
