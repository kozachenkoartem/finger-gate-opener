# Audit And Hub API Implementation Plan

> Historical plan. Later completion work may extend its event and time contract.

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Persist 512 security audit events and expose one authenticated Atlas hub through versioned REST, SSE, and a safe remote gate command.

**Architecture:** A raw `audit` partition owns recoverable fixed-size circular records and two metadata sectors. A process-local event publisher fans each committed record to the one SSE subscriber without delaying fingerprint work. A separate single-token verifier and durable command ledger provide hub scopes and at-most-once remote gate execution through the existing queue/cooldown path.

**Tech Stack:** ESP-IDF 5.5.3, C++17, FreeRTOS, NVS, `esp_partition`, ESP HTTPS server, cJSON, host CMake/CTest.

**Spec:** `docs/superpowers/specs/2026-11-05-audit-hub-api-design.md`

## Global Constraints

- Keep Finger Gate off the Internet; only local HTTPS clients access it.
- Support exactly one Atlas token and one SSE subscriber.
- Never store or emit plaintext secrets, token values after issuance, Wi-Fi credentials, verifier material, or private keys.
- Local fingerprint access, GPIO8 pulse and cooldown must meet measured latency limits while audit I/O, SSE, and HTTP are active.
- NVS remains exactly `0x9000` / `0x6000`; migration backs it up and preserves existing device data.
- Use 512 recoverable audit records in the dedicated `audit` partition.
- Hub remote opening persists intent before the existing gate queue and cooldown; unresolved post-reboot commands never replay.

## Review Focus

- Torn/corrupt record during sector rotation: boot exposes surviving valid records and appends safely.
- Event emitted between REST catch-up and SSE registration: it is replayed or sent live exactly once per connection without flash/network locking.
- Duplicate `request_id` after a retry or reboot: durable ledger state prevents a second gate pulse.
- Token rotation/revocation: old Bearer token and its active stream fail immediately; queued unstarted hub work is cancelled.
- Slow/disconnected SSE peer: bounded, generation-tagged asynchronous sending cannot exhaust sockets, memory, or delay fingerprint processing.

---

### Task 1: Partition Migration And Recoverable Audit Store

**Files:**
- Create: `firmware/partitions.csv`
- Create: `firmware/main/audit_store.hpp`
- Create: `firmware/main/audit_store.cpp`
- Create: `firmware/tests/audit_store_test.cpp`
- Modify: `firmware/sdkconfig.defaults`
- Modify: `firmware/main/CMakeLists.txt`
- Modify: `firmware/tests/CMakeLists.txt`

**Interfaces:**
- Produces `AuditRecord`, `AuditStore`, `AuditPage`, and `AuditResult` for tasks 2-4.
- `AuditStore::append(const AuditRecord&) -> AuditResult`, `read_after(uint64_t after, size_t limit, AuditPage*) -> AuditResult`, `initialize() -> AuditResult`, and `clear() -> AuditResult` use a platform `AuditStorage` interface so host tests use an in-memory flash image.

- [ ] **Step 1: Write failing `audit_store_test` cases**

Test initial append/read ordering, full 512-record rotation preserving every
retained record, power interruption at every spare-copy/erase transition, torn
final record, bad CRC, recovery after a damaged newest published slot,
epoch/high-water preservation through every clear transition/reboot,
expired/future cursor, pagination, and clear.

- [ ] **Step 2: Run the audit-store test to verify it fails**

Run: `cmake --build /tmp/opencode/finger-gate-enrollment-tests -j4 --target audit_store_test && /tmp/opencode/finger-gate-enrollment-tests/audit_store_test`

Expected: FAIL because `audit_store` targets and interfaces do not exist.

- [ ] **Step 3: Add the custom 4 MB partition table and `AuditStore`**

Set `CONFIG_PARTITION_TABLE_CUSTOM=y` in the generated `sdkconfig` and point it
to `partitions.csv`. Preserve the exact current NVS and PHY ranges; use the exact
layout from the spec. Implement 512-byte records, two 4 KB alternating metadata
sectors, 64 record sectors, one spare sector, epoch-bearing records, sequence
reservation, CRC/version validation, and copy-before-erase rotation through
`esp_partition` in the ESP adapter. The in-memory test adapter enforces erase-
before-write constraints and partial write/erase fault injection.

- [ ] **Step 4: Run audit-store tests and verify the partition table**

Run: `. "$HOME/esp/esp-idf-v5.5.3/export.sh" && cmake -S firmware/tests -B /tmp/opencode/finger-gate-enrollment-tests -DESP_IDF_SOURCE_PATH="$IDF_PATH" && cmake --build /tmp/opencode/finger-gate-enrollment-tests -j4 && ctest --test-dir /tmp/opencode/finger-gate-enrollment-tests --output-on-failure && idf.py -C firmware build`

Expected: all host tests pass; build reports two `0x1D0000` OTA slots and an app image smaller than the slot.

- [ ] **Step 5: Commit**

```bash
git add firmware/partitions.csv firmware/sdkconfig.defaults firmware/main/audit_store.* firmware/main/CMakeLists.txt firmware/tests/audit_store_test.cpp firmware/tests/CMakeLists.txt
```

### Task 2: Event Publication And Security-Relevant Producers

**Files:**
- Replace: `firmware/main/audit_events.hpp`
- Replace: `firmware/main/audit_events.cpp`
- Modify: `firmware/main/fingerprint_controller.hpp`
- Modify: `firmware/main/fingerprint_controller.cpp`
- Modify: `firmware/main/fingerprint_task.hpp`
- Modify: `firmware/main/fingerprint_task.cpp`
- Modify: `firmware/main/http_server.cpp`
- Modify: `firmware/main/main.cpp`
- Test: `firmware/tests/fingerprint_controller_test.cpp`
- Test: `firmware/tests/audit_events_test.cpp`

**Interfaces:**
- Consumes `AuditStore` from Task 1.
- Produces `AuditPublisher::publish(AuditRecord)` and `subscribe/unsubscribe` for Task 4.
- Fingerprint producers receive an `AuditPublisher&`; HTTP producers emit admin/auth/network events without secrets.

- [ ] **Step 1: Write failing producer tests**

Assert successful/rejected match, enrollment completion, user mutation, and gate
decision produce expected source/type/result/slot/name fields. Assert repeated
equivalent rejection is rate-limited while accepted access is never suppressed.

- [ ] **Step 2: Run the focused tests to verify they fail**

Run: `cmake --build /tmp/opencode/finger-gate-enrollment-tests -j4 --target fingerprint_controller_test audit_events_test && ctest --test-dir /tmp/opencode/finger-gate-enrollment-tests -R '(fingerprint_controller_test|audit_events_test)' --output-on-failure`

Expected: FAIL because persistent producer/publisher interfaces are absent.

- [ ] **Step 3: Route audit production through the non-blocking publisher**

Use a bounded queue from fingerprint task to the storage owner. Audit failure or
queue saturation records a counter and does not alter local access decisions.
Schedule erase only at bounded queue/recognition idle points, document the
measured latency budget, and emit the specified events with bounded text and no
secret material.

- [ ] **Step 4: Run focused and full host tests**

Run: `. "$HOME/esp/esp-idf-v5.5.3/export.sh" && cmake --build /tmp/opencode/finger-gate-enrollment-tests -j4 && ctest --test-dir /tmp/opencode/finger-gate-enrollment-tests --output-on-failure`

Expected: all tests pass, including existing fingerprint behavior.

- [ ] **Step 5: Commit**

```bash
git add firmware/main/audit_events.* firmware/main/fingerprint_controller.* firmware/main/fingerprint_task.* firmware/main/http_server.cpp firmware/main/main.cpp firmware/tests/audit_events_test.cpp firmware/tests/fingerprint_controller_test.cpp firmware/tests/CMakeLists.txt
```

### Task 3: One Hub Token And Versioned REST API

**Files:**
- Create: `firmware/main/hub_auth.hpp`
- Create: `firmware/main/hub_auth.cpp`
- Modify: `firmware/main/http_server.hpp`
- Modify: `firmware/main/http_server.cpp`
- Modify: `firmware/main/fingerprint_task.hpp`
- Modify: `firmware/main/fingerprint_task.cpp`
- Modify: `firmware/main/CMakeLists.txt`
- Create: `firmware/tests/hub_auth_test.cpp`
- Modify: `firmware/tests/api_router_test.cpp`
- Modify: `firmware/tests/CMakeLists.txt`

**Interfaces:**
- Consumes `AuditStore`/`AuditPublisher` from Tasks 1-2 and `auth_crypto`.
- `HubAuth::create_or_rotate(std::string*)`, `revoke()`, and `authorize_bearer(std::string_view) -> HubAuthResult` manage one fast SHA-256 token verifier and generation.
- `HubCommandLedger::reserve(request_id)`, `mark_executable(request_id)`,
  `begin_execution(request_id)`, `cancel_unstarted()`, and `complete(request_id, result)` persist 16 recent command states.
- `FingerprintCommandType::HubOpen` carries an ASCII `request_id`; `FingerprintTask::submit` returns a command receipt.

- [ ] **Step 1: Write failing hub-token/API tests**

Cover one-time issue, constant-time fast verification, rotation/revocation,
malformed Bearer header, session/token privilege separation, status/events
pagination and reset cursor responses, oversized/unknown JSON fields,
`request_id` validation, simultaneous duplicates, queue/storage failure, and
duplicate hub-open requests across a simulated reboot. Include power cuts after
intent, accepted-audit append, executable transition, enqueue, pulse start, and
outcome: unresolved work becomes interrupted without a repeat pulse. Assert an
audit failure after ledger reservation never admits executable work, and a full
ledger never evicts unresolved work.

- [ ] **Step 2: Run tests to verify they fail**

Run: `cmake --build /tmp/opencode/finger-gate-enrollment-tests -j4 --target hub_auth_test api_router_test fingerprint_controller_test && ctest --test-dir /tmp/opencode/finger-gate-enrollment-tests -R '(hub_auth_test|api_router_test|fingerprint_controller_test)' --output-on-failure`

Expected: FAIL because hub token routes and idempotent hub command are absent.

- [ ] **Step 3: Implement token lifecycle and `/api/v1` routes**

Create/rotate/revoke remains admin-session plus CSRF protected. Require
`Authorization: Bearer` on `/api/v1/status`, `/api/v1/events`, and
`/api/v1/gate/open`. Add strict parsers and schema/API version fields. Reserve
the durable command ledger before queue admission; append the acceptance audit
record before `mark_executable()` and queue admission; on any durable failure
cancel/fail closed. Serialize `begin_execution()` with token revocation so only
one side wins. Return retained command state, not a claimed final pulse result.

- [ ] **Step 4: Run full host and ESP-IDF verification**

Run: `. "$HOME/esp/esp-idf-v5.5.3/export.sh" && cmake --build /tmp/opencode/finger-gate-enrollment-tests -j4 && ctest --test-dir /tmp/opencode/finger-gate-enrollment-tests --output-on-failure && idf.py -C firmware build`

Expected: all tests pass; app image fits an OTA slot.

- [ ] **Step 5: Commit**

```bash
git add firmware/main/hub_auth.* firmware/main/http_server.* firmware/main/fingerprint_task.* firmware/main/CMakeLists.txt firmware/tests/hub_auth_test.cpp firmware/tests/api_router_test.cpp firmware/tests/fingerprint_controller_test.cpp firmware/tests/CMakeLists.txt
```

### Task 4: Single-Subscriber SSE And Admin UI

**Files:**
- Modify: `firmware/main/audit_events.hpp`
- Modify: `firmware/main/audit_events.cpp`
- Modify: `firmware/main/http_server.hpp`
- Modify: `firmware/main/http_server.cpp`
- Modify: `firmware/web/index.html`
- Create: `firmware/tests/event_stream_test.cpp`
- Modify: `firmware/tests/web_network_test.mjs`
- Modify: `firmware/tests/CMakeLists.txt`

**Interfaces:**
- Consumes `AuditPublisher` and `HubAuth` from Tasks 2-3.
- Produces `GET /api/v1/events/stream` and admin journal/token controls.

- [ ] **Step 1: Write failing SSE and UI tests**

Test one subscriber, `409` for a second, retained replay from `Last-Event-ID`,
reset/expired cursor response, live event ordering, send failure cleanup,
bounded queue overflow disconnect, socket-generation reuse, rotation/revocation
during replay/live send, SSE JSON escaping, and that UI never renders a
previously created token.

- [ ] **Step 2: Run event-stream/UI tests to verify they fail**

Run: `cmake --build /tmp/opencode/finger-gate-enrollment-tests -j4 --target event_stream_test && /tmp/opencode/finger-gate-enrollment-tests/event_stream_test && node firmware/tests/web_network_test.mjs firmware/web/index.html`

Expected: FAIL because the event stream and controls do not exist.

- [ ] **Step 3: Implement non-blocking single-client SSE**

Use `httpd_req_async_handler_begin()`/`complete()` for request lifetime and
`httpd_queue_work()` only for small, timeout-bounded sends; do not hold a handler
or ordering lock while waiting for events. Bind the subscriber to a monotonically
increasing generation, close through `httpd_sess_trigger_close()`, and ensure
exactly one completion path. Register replay/live delivery atomically, close the
sole client on send/queue failure or token-generation change, and raise socket/
URI capacities only as measured for one SSE stream plus administration. Add admin
controls for event list/clear and one-time token issue/rotation/revocation.

- [ ] **Step 4: Run all automated verification**

Run: `. "$HOME/esp/esp-idf-v5.5.3/export.sh" && cmake --build /tmp/opencode/finger-gate-enrollment-tests -j4 && ctest --test-dir /tmp/opencode/finger-gate-enrollment-tests --output-on-failure && node /mnt/big/home/akozachenko/tmp/.agents/finger-gate-enrollment/check_web_ui.mjs && idf.py -C firmware build && git diff --check`

Expected: all host/UI tests pass; ESP-IDF build succeeds and binary fits `0x1D0000`.

- [ ] **Step 5: Commit**

```bash
git add firmware/main/audit_events.* firmware/main/http_server.* firmware/web/index.html firmware/tests/event_stream_test.cpp firmware/tests/web_network_test.mjs firmware/tests/CMakeLists.txt
```

### Task 5: Public Documentation And Hardware Acceptance

**Files:**
- Create: `docs/hub-api.md`
- Modify: `README.md`
- Modify: `docs/https-admin.md`

**Interfaces:**
- Documents the stable API implemented by Tasks 1-4.

- [ ] **Step 1: Write API examples and acceptance checklist**

Document token issue/revocation, certificate pinning, status/events/SSE/gate-open
requests, all response/error fields, event schema, idempotency, retention,
privacy, LAN-only deployment, and OTA-partition migration precautions.

- [ ] **Step 2: Flash and perform hardware acceptance**

Run: `. "$HOME/esp/esp-idf-v5.5.3/export.sh" && idf.py -C firmware -p /dev/ttyACM0 flash`

First back up the real `0x9000..0xEFFF` NVS range and record the current deployed
table. Flash only through the documented USB migration procedure; verify serial
recovery can restore the backup. Then verify preserved NVS/TLS identity,
administrator login, fingerprint access, token issue/rotation/revoke,
unauthorized rejection, journal reboot persistence, cursor reset, SSE replay
after disconnect, duplicate remote request suppression, power-cut resolution,
cooldown, and local access while Atlas/SSE is disconnected. Measure heap/stack,
HTTPS responsiveness, UART errors, recognition latency, and GPIO pulse width
during sector erase and clear.

- [ ] **Step 3: Record results and commit**

```bash
git add docs/hub-api.md README.md docs/https-admin.md
```
