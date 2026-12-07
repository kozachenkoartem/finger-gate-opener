# MQTT Event Transport

The default `Finger Gate event transport` build option is MQTT. It is a
publish-only MQTT 3.1.1 client for a trusted local network. It opens an
unencrypted TCP connection to the configured broker; it does not implement TLS
or broker certificate validation. Do not route this connection over an
untrusted network or expose the broker or device to the Internet without a
separate, appropriate network boundary.

Select exactly one event transport at build time:

| Build option | Event delivery and configuration |
| --- | --- |
| `MQTT` (default) | Publishes audit events to the configured broker and exposes the administrator MQTT settings API. |
| `Server-sent events` | Exposes the authenticated Hub REST and SSE endpoints; it does not start MQTT or expose `/api/mqtt`. |
| `None` | Keeps Hub REST but starts neither MQTT nor the SSE stream and exposes no MQTT settings API. |

The selected transport does not affect local fingerprint access or the audit
journal. MQTT is not a control plane: it subscribes to no topics and cannot
open the gate, change configuration, or administer the device. The existing
Hub HTTPS API remains the documented remote gate-command interface.

Use a clean build directory for each transport. The early CMake selector must
match the Kconfig defaults passed in the same command:

```sh
idf.py -C firmware -B build-mqtt -DSDKCONFIG=build-mqtt/sdkconfig -DFG_EVENT_TRANSPORT=MQTT -DSDKCONFIG_DEFAULTS='sdkconfig.defaults;sdkconfig.defaults.mqtt' build
idf.py -C firmware -B build-sse -DSDKCONFIG=build-sse/sdkconfig -DFG_EVENT_TRANSPORT=SSE -DSDKCONFIG_DEFAULTS='sdkconfig.defaults;sdkconfig.defaults.sse' build
idf.py -C firmware -B build-none -DSDKCONFIG=build-none/sdkconfig -DFG_EVENT_TRANSPORT=NONE -DSDKCONFIG_DEFAULTS='sdkconfig.defaults;sdkconfig.defaults.none' build
```

## Broker And ACL

Run the broker in the same trusted LAN or a firewall-isolated trusted zone. Use
a dedicated broker account per device and restrict it to publishing only these
topics for that device's configured prefix:

```text
<prefix>/availability
<prefix>/state
<prefix>/event
```

The device uses one fixed MQTT client identifier, `finger-gate`. Therefore,
two devices must not connect to the same broker with MQTT enabled unless the
broker arrangement prevents client-ID collisions. The broker account needs no
subscribe permission and must not be granted wildcard administrative access.

## Setup And Status

In an MQTT build, sign in to the HTTPS administration panel and use the
administrator-only `GET` and `POST /api/mqtt` endpoint. It follows the normal
administrator cookie, CSRF, and same-origin protections described in
[`https-admin.md`](https-admin.md). The GET response contains the saved boot
settings plus runtime diagnostics:

```json
{
  "enabled": false,
  "host": "",
  "port": 1883,
  "username": "",
  "password_configured": false,
  "topic_prefix": "home/gate/fingerprint",
  "configured": false,
  "connected": false,
  "last_error": "none",
  "reconnect_count": 0,
  "delivery_errors": 0,
  "dropped": 0
}
```

The response never returns the password. In a `POST /api/mqtt` JSON request,
`enabled`, `host`, `port`, `username`, and `topic_prefix` are required string
fields; `password` is optional. Omitting `password` preserves the saved
password. Sending `"password":""` clears it. The default configuration is
disabled, port `1883`, and prefix `home/gate/fingerprint`.

Settings are saved only after validation and apply only on the next boot; they
never mutate the running MQTT client. A successful update returns `202` with
`{"reboot_required":true}` and automatically schedules a safe restart after
the response completes. While that restart is pending, another MQTT or NTP
settings update is rejected. Invalid or incomplete enabled configuration does
not enable MQTT: an enabled configuration requires a nonempty valid broker
host. A missing stored record is normal first-setup state: MQTT stays disabled
and a valid POST can create the record. A corrupt stored record also fails
closed with MQTT disabled, but is different: POST cannot load a base record and
returns `503 MQTT settings unavailable`, leaving the corrupt record unchanged.
The current administrator API exposes no erase or repair operation for that
record; do not treat a `503` as a successful configuration update.

## Topics And Delivery

For prefix `site/gate`, the client publishes:

| Topic | Retained | Payload | Meaning |
| --- | --- | --- | --- |
| `site/gate/availability` | Yes, QoS 1 | `online` | Published after connection. The broker's retained LWT payload is `offline`. |
| `site/gate/state` | Yes, QoS 1 | `{"connected":true|false,"dropped":<number>}` | Last successfully delivered client-state snapshot and cumulative local admission drops. It is refreshed after connection changes. |
| `site/gate/event` | No, QoS 1 | Audit-event JSON | A persisted audit record. |

The retained availability and state snapshots may be re-published after a
reconnect or failed delivery. Event records are also replayed from the retained
audit journal when MQTT starts or the journal stream is replaced. Consumers
must treat both retained snapshots and event IDs as repeatable input. A retained
`state` payload with `connected:true` can remain after the device goes offline;
use the retained `availability` LWT (`offline`) as the authoritative broker-side
availability signal.

Each event is a single JSON object. It uses the persisted opaque cursor `id`
and the public semantic names `event`, `type`, `result`, and `source`. The
payload also includes `event_code`, `reason_code`, `source_name`, `door_state`,
`elapsed_ms`, `timestamp_ms`, `slot`, `name`, `request_id`, and `ota`. Values
not applicable to an event use the same neutral values as the audit REST/SSE
format, such as an empty `name` or `request_id`, `"unknown"` door state, and
`null` timestamp before current-boot time synchronization. For example:

```json
{
  "id": "7:42",
  "event": "access.granted",
  "event_code": 32769,
  "reason_code": 0,
  "source_name": "fingerprint",
  "door_state": "unknown",
  "elapsed_ms": 123456,
  "timestamp_ms": null,
  "slot": 12,
  "name": "",
  "request_id": "",
  "ota": null,
  "type": "access",
  "result": "granted",
  "source": "fingerprint"
}
```

The values are event-dependent; `id` is opaque and must not be constructed by
clients. MQTT publishes at QoS 1, so a broker PUBACK only confirms broker
receipt. Queues, the native outbox, and in-flight tracking are bounded and
lossy, and no MQTT offline queue is persisted. Delivery can therefore be
dropped or duplicated. Deduplicate by `id`; do not claim exactly-once delivery
or downstream persistence.

For a gap, duplicate uncertainty, or consumer restart, recover audit history
through `GET /api/v1/events?after=<id>&limit=<n>`. A cursor from another epoch,
outside the retained range, or newer than the newest record returns `409
Conflict` with the retained range; reset the cursor and read the available
history. See [`hub-api.md`](hub-api.md) for the authenticated REST contract and
cursor recovery rules.
