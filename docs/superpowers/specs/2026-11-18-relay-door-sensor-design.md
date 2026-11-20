# Relay And Door Sensor Design

## Intent

Finger Gate must control an active-high 3.3 V relay module through GPIO10 while
retaining the active-low GPIO8 board LED as the same observable gate pulse. It
must optionally report the physical position of the gate through a dry contact
between GPIO5 and GND without making fingerprint access, relay operation, or
Hub API availability depend on that contact.

## Hardware Contract

| ESP32-C3 pin | Connection | Active level |
| --- | --- | --- |
| GPIO2 | UART TX to R558S RX | UART |
| GPIO3 | R558S TOUCH_OUT | input |
| GPIO4 | UART RX from R558S TX | UART |
| GPIO5 | dry gate contact to GND | low means closed for NC |
| GPIO8 | board LED | low |
| GPIO10 | JQC-3FF-S-Z relay module IN, H trigger | high |
| 3V3 | R558S and relay control supply | n/a |
| GND | common R558S, relay, and contact ground | n/a |

GPIO10 has no software-guaranteed state before firmware configures it. A bench
test must prove that the selected relay board does not actuate at power-on or
reset. COM and NO are isolated relay contacts and are only wired in parallel
with the gate opener button after that test.

The outdoor GPIO5 cable needs transient protection appropriate to its length
and environment: twisted pair with GND, a series resistor at the ESP32, local
ESD/TVS protection, and no connection to external voltage. The internal pull-up
is not a substitute for electrical protection.

## Relay Behavior

`GateActuator` retains its 1 MHz GPTimer one-shot and ten-second controller
cooldown. `app_main()` establishes GPIO8 high and GPIO10 low before NVS or any
other fallible service initialization; this protects the NVS-failure path where
the fingerprint task would otherwise never start. Before enabling either output,
the actuator again writes those inactive levels. It only reports ready after both
GPIOs and GPTimer are configured. It writes both active levels after successfully
arming the alarm, and its IRAM/cache-safe alarm callback directly writes both
inactive levels in one critical section. Any initialization or timer-arm failure
leaves both outputs inactive and reports no pulse.

The two GPIO writes cannot be electrically simultaneous, but occur in the same
critical section and timer-defined pulse; no task, HTTP handler, Wi-Fi event,
or NVS operation ends the pulse. The implementation continues to require the
existing cache-safe GPIO and GPTimer ESP-IDF configuration.

## Door Sensor

`DoorSensor` owns GPIO5 and samples it from a low-priority 10 ms periodic task
rather than an ISR. Its pure `DoorStateTracker` accepts raw contact samples and
time; it requires one unchanged candidate for 75 ms before accepting `open` or
`closed`. Disabled is always `unknown`. Door configuration and sampling are
serialized in that one task through a command queue: a successful settings change
resets the tracker generation and waits for a new baseline before transitions can
publish. The first stable sample after boot, enablement, or NC/NO reconfiguration
establishes a baseline and never produces an event. Thereafter each accepted
transition emits exactly one event.

Settings are `enabled` (default false) and `normally_closed` (default true) in
a separate versioned `door_sensor` NVS record. Input pull-up is enabled. For NC,
a low contact means `closed`; for NO, a high contact means `closed`.

## Audit And APIs

The existing `AuditStore`, `AuditPublisher`, REST history, and one-client SSE
stream remain the only delivery mechanism. The audit enums append `Door`,
`Opened`/`Closed`, and `DoorSensor` without renumbering old values. The publisher
serializes durable commit through live delivery for every producer, so a concurrent
door/fingerprint/Hub event cannot be committed out of order relative to an active
subscriber or replay registration. Delivery callbacks remain able to unsubscribe.

### Revision: publication ordering and SSE lifetime

This revision supersedes the interim use of best-effort `publish()` for door
events. `publish()` remains best-effort only for existing producers already using
it. Door transitions use synchronous durable `append()` from their own task;
Atlas disconnection never changes whether a door record is written. There is no
second journal, transport, or deferred fingerprint-idle requirement for door events.

A publication-operation mutex serializes each `append()`, each drained record,
replay snapshot plus registration, and journal clear. Commit, retrieval of the
committed ID, and enqueue to the current subscriber are one ordered operation.
The short queue/subscriber mutex remains separate; callbacks run without it and
may unsubscribe, but must never perform storage or socket I/O. Subscriber identity
includes a registration generation so a callback cannot update a replacement
subscriber's cursor.

Subscriptions use shared lifetime: the publisher holds a weak subscriber handle
and locks it to a strong reference for delivery. The SSE session owns its event
stream strongly. All production and host subscription call sites use this same
ownership contract. There are no borrowed raw subscriber/session pointers in
delivery callbacks or scheduled work.

One dedicated SSE sender task for the server owns chunk sending and async-request
completion. It is the worker for the existing HTTPS SSE endpoint, not a new
delivery system. Producers only enqueue committed records and notify this task.
The notification callback refers to the process-lifetime server, never a session.
The worker holds a strong session reference, handles replay before live events,
checks closure/token generation, and completes each async request exactly once.
Replacement streams are admitted only after old-request cleanup completes.
No socket I/O occurs under publisher/subscriber/session-state locks. Slow sends
remain bounded by the configured timeout; overflow closes the stream and history
remains recoverable through REST or reconnect. A heartbeat detects idle disconnects.

A door transition is synchronously appended by the door-sensor task only after
debounce; the committed record receives the existing opaque ID and is immediately
delivered to SSE. If no Atlas client is connected, the same record remains
available from the existing retained history. If persistence reports failure, the
sensor keeps the new physical state, increments a local delivery-failure counter,
and does not retry automatically: retrying an ambiguous commit can duplicate an
event. This degraded condition never blocks access control and is visible in the
door status; a reboot and retained-history query determine whether a failed
append actually committed.

SSE names are `door.opened` and `door.closed`; its existing string `type`/
`result` and numeric `source` fields remain unchanged. REST retains existing
numeric enum fields for Hub API v1 clients and adds semantic `event`, `type_name`,
`result_name`, `source_name`, and `door_state` fields. This exposes the required
door vocabulary without breaking clients that consume the current numeric fields.
Both admin and Hub status responses add a `door` object with configuration and
state. The authenticated, CSRF-protected `POST /api/door-sensor` route accepts
only string fields `enabled` (`true` or `false`) and `contact` (`nc` or `no`).

Settings mutations use a bounded, non-overwriting command handoff to the sensor
owner. `202` means queued only; status exposes a command ID and terminal outcome
after persistence and application. Failed persistence leaves the active setting
unchanged. State, active configuration, readiness, command receipt, and event
failure count are exposed as one coherent snapshot. No status lock spans NVS,
audit, or network operations. Identical configuration saves do not reset a valid
baseline. Sampling interval is nominal, not a hard real-time promise during Flash
work; the final hardware checklist includes measurement under storage activity.

The settings queue has capacity one and does not overwrite. Keep eight terminal
command receipts, plus the outstanding command, in the coherent door snapshot.
An accepted command ID absent from both and older than the oldest retained receipt
is explicitly expired, never implicitly successful or still pending. Admission
uses monotonic nonzero IDs within one boot; reject admission on exhaustion rather
than reusing IDs. Reboot invalidates volatile command receipts, so clients refresh
active configuration and report unknown outcome rather than infer success.

Each `drain(maximum)` call attempts at most `maximum` dequeued records, including
failed writes, and returns only the count successfully persisted. Publication
serialization is acquired before dequeuing each record, preventing concurrent
drainers from reversing queued record order. Journal clear closes the current
stream before attempting storage changes, even if clear subsequently fails.

Semantic door fields and `elapsed_ms` are included in both REST and SSE payloads,
with opaque journal ID, `event: door.opened/door.closed`, `source_name:
door_sensor`, and `door_state: open/closed`. Old numeric REST fields and old SSE
field types remain intact; persisted enum ordinals and record layout do not change.

No firmware can guarantee recording through power loss before commit or failed
Flash writes. Such failures are explicitly reported in sensor status and never
converted into a claim of successful durable delivery; ambiguous writes are not
retried blindly. This is separate from Atlas being offline, for which committed
history remains available up to the existing 512-record retention limit.

## Calendar Time Addition

The user requested network time synchronization as part of this completion.
Use the installed ESP-IDF 5.5.3 ESP-NETIF SNTP service without blocking startup,
recognition, or any gate pulse while waiting for a server. Start it once after
network initialization, retry through its normal service behavior, and mark time
usable only after a synchronization callback in the current boot. Use a named
default NTP server, `pool.ntp.org`; an unreachable server leaves time explicitly
unknown. This adds outbound NTP only, with no inbound Internet exposure.

All control durations remain monotonic: relay GPTimer, cooldown, debounce,
request deadlines, authentication expiry, and SSE scheduling never use UTC.
Capture event UTC at the event occurrence, not at later queue drain. A record
contains nullable UTC epoch milliseconds and a validity flag, alongside the
existing elapsed time. Pre-sync and legacy records have unknown UTC; do not
retroactively assign them a calendar timestamp or substitute Atlas receipt time.
REST/SSE expose `timestamp_ms: null` when unknown and a numeric value when valid.
The status exposes synchronization state and monotonic age of last successful
sync; after network loss distinguish running-clock holdover from a new sync.
Display formatting/timezone belongs to clients; store UTC only. SNTP provides
ordinary network-synchronized time, not an authenticated or precision-certified
clock.

Keep the partition map, 512-byte records, offsets of existing fields, and existing
history. Add an identifiable timestamp extension in currently unused record bytes
covered by the existing record CRC; old records with erased extension bytes decode
as unknown time. Implement/test backward-compatible reads and retention rotation
before enabling timestamp writes. No partition migration or erasure is required.

The last inspected binary is 1,032,672 bytes in a 1,900,544-byte OTA slot,
leaving 867,872 bytes (45.7%). This is a capacity observation for the intermediate
build, not a forecast for the final image. Verify final image size, IRAM, static
RAM and runtime heap/stack margins with the revised sender and SNTP enabled.

## Non-Goals

- The contact does not authorize or deny a fingerprint, Hub command, or relay pulse.
- The firmware does not control COM/NO or an electric lock.
- The design does not claim physical GPIO timing, boot-state safety, relay actuation,
  or noise immunity without the prescribed bench acceptance.
