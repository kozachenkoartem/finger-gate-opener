# Hub API v1

Finger Gate exposes this versioned HTTPS API for one trusted local Atlas hub.
The device accepts connections only on the LAN: Atlas, not Finger Gate, is the
component that may be exposed to the Internet. Local fingerprint access keeps
working when Atlas, Wi-Fi, SSE, or the hub token is unavailable. REST remains
available in every event-transport build; only the SSE endpoint requires the
`Server-sent events` selection. MQTT and None builds do not expose the SSE
endpoint.

MQTT is a distinct publish-only transport, not a second Hub API or a command
channel. Its TCP trusted-LAN restriction, QoS recovery rules, and broker ACL
are documented in [`mqtt.md`](mqtt.md).

Atlas connects over HTTPS and pins the device certificate or certificate
fingerprint. A self-signed certificate is therefore acceptable only with an
explicit pin; a certificate change requires Atlas to establish trust again.

## Endpoint And Network Access

Hub REST requests use `https://<device-host>:443/api/v1/...`. The sole SSE
endpoint is `https://<device-host>:8443/api/v1/events/stream`. Port 8443 uses
the same device certificate and private-key identity as port 443, so Atlas pins
the same TLS identity for both connections. Permit TCP 443 and TCP 8443 only
from the trusted LAN or Atlas firewall zone; never expose either device port to
the Internet.

Port 443 permits two total shared client sockets across the UI, administrator
API, and Hub REST, and those requests remain independent while a stream is open
on port 8443. Port 8443 has one separate client socket and only the SSE route.
Atlas uses one Hub SSE connection. If it reconnects before the old connection
has closed, the new connection waits at the port-8443 connection layer; Atlas
must retry after the old connection retires rather than expecting a second stream
or an HTTP 409 response.

## Token

An authenticated device administrator creates or rotates exactly one Atlas token
in the HTTPS UI. It is 32 cryptographically random bytes encoded as 64 lowercase
hexadecimal characters and is shown once in the successful response. The UI
never displays an existing token. The device stores only a constant-time
SHA-256 verifier in NVS, not the token value.

Atlas supplies it with every hub request:

```http
Authorization: Bearer <token>
```

The token grants only `status.read`, `events.read`, and `gate.open`. It cannot
administer Wi-Fi, passwords, fingerprints, users, AP recovery, firmware, or
device configuration. Failed authorization is rate-limited and audited without
recording the supplied token. Rotation atomically replaces the previous verifier;
revocation deletes it.

All hub routes use HTTPS, require a valid Bearer token, and reject cookies,
CSRF headers, unexpected JSON fields, and oversized bodies.

## REST API

| Route | Semantics |
| --- | --- |
| `GET /api/v1/status` | Read-only device state and API/schema version. |
| `GET /api/v1/events?after=<id>&limit=<n>` | Events strictly after opaque `after`, in ascending order. `limit` is bounded; the response includes `next_after`, `has_more`, and the retained range. |
| `GET /api/v1/events/stream` | SSE stream for one client, with retained replay then live events. |
| `POST /api/v1/gate/open` | JSON `{"request_id":"..."}` requesting a gate pulse. |

Event IDs are opaque `<epoch>:<sequence>` strings so JavaScript clients do not
lose 64-bit precision. A REST cursor or SSE `Last-Event-ID` from another epoch,
outside the retained range, or after the newest event receives `409 Conflict`
with the retained range. The client must reset its cursor and read available
history.

## SSE

The response is `text/event-stream` with `Cache-Control: no-store`. Each message
has `id`, `event`, and a one-line JSON `data`; its event name is
`<type>.<result>`. `Last-Event-ID` resumes at the next sequence. Retained replay
and live subscription are ordered so no event can disappear between them.

Only one SSE client is supported. The one-client port-8443 socket limit serializes
an overlapping reconnect; a second stream is not admitted and no `409 Conflict`
response is promised. If the bounded outgoing queue is full or sending fails, the
server closes the stream. Atlas reconnects using its last completed ID and reads
history via SSE or REST. Token rotation or revocation closes the active stream
before a replacement token can subscribe.

Atlas connects with, for example:

```text
https://finger-gate-XXXX.local:8443/api/v1/events/stream
```

## Door Events

The optional GPIO5 dry contact records physical gate movement independently of
access control. A stable contact transition produces `door.opened` or
`door.closed` with source `door_sensor`; it neither grants nor denies access and
does not prove a preceding relay command moved the gate. Conversely, a successful
fingerprint or Hub gate command is a separate `gate.*` event and does not promise
a door event.

REST keeps its numeric v1 fields and adds semantic fields. A door-opened event is
returned exactly in this shape (example values vary):

```json
{
  "id": "7:42",
  "event": "door.opened",
  "event_code": 32773,
  "reason_code": 0,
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

SSE uses the same common fields, but keeps its existing string `type` and
`result` and numeric `source`:

```text
id: 7:42
event: door.opened
data: {"id":"7:42","event":"door.opened","event_code":32773,"reason_code":0,"source_name":"door_sensor","door_state":"open","elapsed_ms":123456,"timestamp_ms":1732032000123,"slot":0,"name":"","request_id":"","type":"door","result":"opened","source":4}
```

REST and SSE also include numeric `event_code` and `reason_code` fields. Their
stable common values are defined in `firmware/shared/esp-device-components/components/event_journal/include/event_journal/events.hpp`;
Finger Gate codes are defined in `firmware/main/gate_event_catalog.hpp`. A zero
reason means that no specific reason was recorded. These fields are additive;
existing event names and the REST/SSE types of legacy fields remain unchanged.

For non-door records `door_state` is `"unknown"`. All event IDs remain opaque;
the example values are not a schema for constructing cursors.

## Time

The device starts ESP-NETIF SNTP with `pool.ntp.org` after network initialization
and never waits for it before local access, relay control, cooldown, debounce, or
event delivery. `GET /api/v1/status` returns `device.time` with `available`,
`synchronized`, and nullable `last_sync_age_ms`.

`timestamp_ms` is a UTC Unix epoch in milliseconds captured when the event occurs.
It is `null` before the current boot receives its first SNTP synchronization and
for legacy records written before UTC support; neither is retroactively assigned a
time from a later sync or from Atlas reception. Clients choose presentation timezone
and must not treat UTC as local time.

After a successful sync, the running clock continues to supply timestamps during
a network outage (holdover); `last_sync_age_ms` shows the age of that most recent
successful synchronization. A reboot, failed SNTP setup, or a boot that has not
yet synchronized reports unknown UTC again. SNTP is ordinary network time, not an
authenticated or precision-certified physical-edge clock.

Acceptance check: with network available, wait for `synchronized: true`, record an
event, and verify its numeric UTC timestamp and client-side timezone conversion.
Then repeat without network or before synchronization: local fingerprint and Hub
access must still work, while new event timestamps remain `null` until a current-
boot synchronization occurs.

## Gate Command

`POST /api/v1/gate/open` accepts only an ASCII `request_id` of 16--64 bytes. A
durable 16-entry command ledger makes retained IDs idempotent across retries and
reboots. `202` is returned only after durable acceptance.

The command first reserves its ledger entry and writes an `accepted` audit event,
then becomes executable through the same fingerprint-task queue used for local
access. A failure before that state produces no pulse. It follows the same
actuator and cooldown rules as fingerprint access and cannot bypass a busy or
failed actuator. A duplicate request returns its saved accepted or terminal state
without another pulse.

On reboot, an accepted but unresolved command becomes `interrupted` and is never
replayed. This is at-most-once physical execution, not an impossible exactly-once
claim. The final decision is published as an audit and SSE event with
`source: "hub"`. The ledger does not evict unresolved entries and retains the
latest 16 terminal IDs. Revocation cancels accepted commands that have not begun;
a pulse that has started finishes normally.

## Audit Privacy And Migration

The dedicated flash journal retains up to 512 events. It records fingerprint
results, gate-pulse decisions, enrollment results, user changes, authentication
results, hub-token lifecycle, hub gate requests, and enabled door-contact
transitions. Event types are `access`, `enrollment`, `user`, `authentication`,
`network`, `gate`, `system`, and `door`; sources are `fingerprint`, `admin`,
`hub`, `device`, and `door_sensor`.

Secrets never appear in the journal, REST, SSE, logs, or error text: this
includes token values, passwords, Wi-Fi credentials, and TLS private keys. Names
and request IDs are size-bounded and JSON-escaped on output.

Adding the audit partition is a one-time USB maintenance migration, not an OTA
update. Back up the current NVS range before writing the partition table. Power
loss during migration can require serial recovery; the recovery procedure
restores the NVS backup, which must never be published. On first use, an
unformatted audit partition is erased without erasing existing NVS data.
