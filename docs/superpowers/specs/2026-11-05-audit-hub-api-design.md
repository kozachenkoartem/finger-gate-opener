# Finger Gate Audit And Hub API Design

> Historical design record. Later completion work extends its event and time
> contract.

## Intent

Finger Gate records security-relevant local activity in persistent flash storage
and exposes a versioned local HTTPS API for one trusted Atlas hub. Atlas is the
only component exposed to the Internet; Finger Gate accepts connections only on
the LAN and continues local fingerprint access when Atlas, Wi-Fi, SSE, or the
hub token are unavailable.

## Goals

- Keep a recoverable circular journal of 512 audit events in a dedicated flash
  partition.
- Serve journal history and real-time event notifications to one Atlas client.
- Let Atlas request a gate pulse with a least-privilege, revocable device token.
- Preserve the existing administrator session model for device administration.
- Make the device API stable, documented, JSON based, and independently useful
  to future local hubs.

## Non-Goals

- Finger Gate does not authenticate Atlas users or expose itself to the Internet.
- MQTT, a second SSE subscriber, WebSocket, and cloud delivery are not included.
- The hub token cannot administer Wi-Fi, passwords, fingerprints, users, AP
  recovery, firmware, or device configuration.
- NTP is not part of this stage. Event order uses a persistent sequence plus a
  boot ID and elapsed milliseconds.

## Storage And Partitioning

- Replace the current single-app table with a custom 4 MB partition table:

| Name | Type/subtype | Offset | Size |
| --- | --- | ---: | ---: |
| `nvs` | `data/nvs` | `0x9000` | `0x6000` |
| `phy_init` | `data/phy` | `0xF000` | `0x1000` |
| `otadata` | `data/ota` | `0x10000` | `0x2000` |
| `audit` | `data/0x40` | `0x12000` | `0x43000` |
| `ota_0` | `app/ota_0` | `0x60000` | `0x1D0000` |
| `ota_1` | `app/ota_1` | `0x230000` | `0x1D0000` |

- NVS and PHY retain their current offsets and sizes. Migration must not erase
  them; existing Wi-Fi, administrator, AP-password, TLS identity, and user
  metadata remain readable.
- Migration is a USB maintenance operation, not an OTA update: back up the
  current NVS range before writing the new partition table, write `ota_0` and
  the table in the documented order, then verify the first OTA boot. A power
  loss during this one-time migration can require serial recovery; documented
  recovery restores the NVS backup without ever publishing it. The application
  detects an unformatted audit partition and erases only that new partition.
- The audit partition reserves two 4 KB metadata sectors, 64 record sectors
  containing 512 fixed-size records, and one erased 4 KB spare sector.
  Each record includes magic, format version, CRC, monotonic sequence, boot ID,
  journal epoch, elapsed milliseconds, event type, result, source, subject slot,
  bounded name, and bounded request ID. Partial, corrupt, or unknown-format
  records are not returned and cannot grant access.
- At full capacity, rotation copies the seven surviving records of the oldest
  sector plus the new record into the verified spare sector, then erases the old
  sector to become the next spare. Thus the latest 512 committed records survive
  every normal rotation and an interrupted rotation leaves either the old sector
  or the verified replacement recoverable.
- Alternating metadata sectors hold CRC-protected epoch, clear state, and a
  reserved sequence high-water mark. IDs are reserved in blocks before use, so a
  corrupt already-published newest record cannot cause an ID to be reused after
  boot. Clear records a new `clearing` epoch, erases data sectors, then commits
  the new epoch; boot completes an interrupted clear before exposing records.
  Cursor parsing, epoch validation, and page/replay snapshots occur under the
  same store lock. A failed ordinary append drops only that audit record and
  never blocks local access control.

## Event Contract

- Event types include `access`, `enrollment`, `user`, `authentication`,
  `network`, `gate`, and `system`; `result` is a bounded machine-readable value.
- Sources include `fingerprint`, `admin`, `hub`, and `device`.
- A successful or rejected fingerprint match, gate-pulse decision, enrollment
  result, deletion/role change, authentication result, hub-token lifecycle, and
  hub gate request creates an event when flash is available.
- Repeated equivalent rejected recognitions may be rate-limited to reduce flash
  wear. Successful access and every mutation are not rate-limited.
- Names and request IDs are limited to stored fixed fields and JSON escaped on
  output. Secrets, token values, password material, Wi-Fi credentials, and TLS
  private keys never appear in journal, REST, SSE, logs, or error text.
- Event IDs are opaque strings `<epoch>:<sequence>` so JavaScript clients do not
  lose 64-bit precision. A cursor from a different epoch, below retention, or
  ahead of the newest record receives an explicit `409` reset response with the
  current epoch and retained range.

## Hub Authentication

- An authenticated device administrator creates or rotates exactly one Atlas
  token in the existing HTTPS UI. The token is a 32-byte cryptographically
  random value encoded as 64 lowercase hexadecimal characters and is displayed
  once in the successful response.
- NVS stores only a constant-time SHA-256 verifier. The 256-bit random token is
  not a password and is infeasible to recover from this verifier; using a fast
  verifier keeps routine hub polling and invalid-token traffic from starving the
  C3 HTTP server. Rotation atomically replaces the prior verifier; revocation
  deletes it. Failed token authorization is rate-limited and audited without
  storing the supplied token.
- Atlas sends `Authorization: Bearer <token>` over the device's existing HTTPS
  endpoint and pins the device certificate/fingerprint. The token grants only
  `status.read`, `events.read`, and `gate.open`.

## Public API V1

All routes are served only through HTTPS. Hub routes require a valid Bearer
token and reject cookies, CSRF headers, unexpected JSON fields, oversized bodies,

| Route | Semantics |
| --- | --- |
| `GET /api/v1/status` | Read-only device state and API/schema version. |
| `GET /api/v1/events?after=<id>&limit=<n>` | Complete events after opaque `after`, ascending; bounded `limit`; response includes `next_after`, `has_more`, and retained range. |
| `GET /api/v1/events/stream` | One SSE connection. `Last-Event-ID` resumes from the next sequence. It replays retained history before forwarding live events. A second subscriber receives `409 Conflict`. |
| `POST /api/v1/gate/open` | JSON `{"request_id":"..."}`. The request ID is ASCII, 16-64 bytes. A durable 16-entry command ledger makes retained IDs idempotent across retry/reboot. Returns `202` only after durable acceptance. |

The `gate.open` command first reserves a durable ledger entry, then durably
appends its `accepted` audit record, and only then marks the ledger executable
and joins the existing fingerprint-task queue. Any failure before executable
state produces no pulse. It uses the same actuator/cooldown rules as fingerprint
access and never bypasses a busy or failed actuator. A duplicate returns its
stored terminal/accepted state without adding a pulse. On reboot, an accepted
but unresolved command becomes `interrupted` and is never replayed; this is
explicit at-most-once physical execution, not an impossible exactly-once claim.
The final gate decision is published as a journal event and SSE event with
`source: "hub"`. The ledger never evicts an unresolved entry; it retains the
latest 16 terminal IDs. Token revocation and execution start share one ledger
transition: revocation cancels accepted commands that have not started, while a
pulse already started finishes normally.

## SSE Contract

- Response is `text/event-stream`, `Cache-Control: no-store`, and one event has
  `id`, `event`, and one-line JSON `data` fields. Event name is `<type>.<result>`.
- Registration, retained replay, and live publication share one brief critical section
  so events cannot disappear between catch-up and subscription.
- The handler uses `httpd_req_async_handler_begin()` to take request ownership;
  a generation-tagged subscriber owns the asynchronous request until exactly one
  completion/close path calls `httpd_req_async_handler_complete()`. Small sends
  are scheduled by `httpd_queue_work()` with a short timeout; flash reads and
  socket I/O never occur under the ordering lock. The server closes a stale
  socket through `httpd_sess_trigger_close()` rather than retaining a reusable
  descriptor.
- The server keeps a bounded non-blocking outbound queue for the sole client.
  A full queue or send failure closes the subscriber; Atlas reconnects with its
  last completed ID and reads history. No audit history is buffered solely for
  SSE.
- Token generation is bound to the subscriber. Rotation or revocation closes
  the active stream before the replacement token can subscribe.
- HTTPS socket capacity is raised only enough for one SSE channel plus routine
  administration requests and is measured on ESP32-C3 hardware before release.

## Administration UI

The existing HTTPS administration page can list and clear audit entries and can
create, rotate, or revoke the Atlas token. It never displays an existing token;
creation/rotation shows the new value once. These actions use the existing
administrator session and CSRF protection.

## Verification

- Host tests cover corrupted/torn records, wraparound, boot recovery, pagination,
  rate limiting, token rotation/revocation, authorization separation, command
  idempotency, cooldown, one-subscriber behavior, SSE replay/live ordering, and
  JSON escaping.
- Build verifies the generated table fits 4 MB and both OTA slots fit the binary.
- Hardware acceptance rehearses migration from the actual deployed table with an
  NVS backup, verifies preservation of current NVS data after migration,
  journal persistence after reboot, REST authorization, SSE reconnect/catch-up,
  remote gate command/cooldown, and local access while Atlas is disconnected. It
  measures heap, task stack margins, HTTPS responsiveness, UART failures,
  recognition latency, and GPIO pulse width during an audit sector erase and
  journal clear.
