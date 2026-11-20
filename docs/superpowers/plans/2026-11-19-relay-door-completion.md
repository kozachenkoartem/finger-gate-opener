# Relay And Door Sensor Completion Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Finish the approved relay/contact feature with ordered durable door history, safe SSE lifetime, validated settings, and honest hardware acceptance.

**Architecture:** Preserve GateActuator, access control, Hub authorization/ledger, AuditStore layout, REST endpoints, and the existing SSE channel. Serialize journal commit through subscriber enqueue in AuditPublisher and use shared subscriber/session lifetime. A single server-lifetime SSE sender task owns asynchronous network request completion; the independent sensor owner appends stable transitions durably and applies settings commands.

**Tech Stack:** ESP-IDF 5.5.3, C++17, FreeRTOS, GPTimer, GPIO, NVS, HTTPS async requests, CMake/CTest.

**Spec:** `docs/superpowers/specs/2026-11-18-relay-door-sensor-design.md`, including the publication-ordering/lifetime revision.

## Current Evidence And Scope

- Base before feature: `6cec3cc`; committed relay work: `a1d6bf5`.
- Contact, NVS, UI, and serializers have uncommitted work. Preserve and finish it.
- Last observed suite: 17/17; firmware size `0xFC1E0` in `0x1D0000` slot. These checks do not prove the outstanding concurrency requirements.
- Two independent code reviews confirmed publication ordering and subscriber/session lifetime defects. The best-effort door queue workaround is rejected.
- This plan replaces unfinished tasks 2–5 of the previous relay/contact plan and supplements Task 1 verification. Do not repeat completed work or count its model test as a production driver test.

## Global Constraints

- Work in master is explicitly authorized. Preserve concurrent/unrelated work; fetch/rebase before push, never force-push.
- GPIO2 TX, GPIO3 TOUCH_OUT, GPIO4 RX remain R558S pins. GPIO5 is optional contact, GPIO8 active-low LED, GPIO10 active-high relay.
- Keep the 1000 ms GPTimer pulse, ten-second cooldown, Hub command idempotency, authentication, and fail-inactive behavior.
- Keep Flash layout, record size and existing field offsets, NVS namespace, existing users, and TLS identity. An additive timestamp extension must preserve old-record readability. No erase-flash.
- Disabled/missing/broken contact cannot deny fingerprint or Hub access. No boot/configuration baseline movement events.
- Door events use existing AuditPublisher/AuditStore/history/SSE only; durable success must not mean RAM queue admission.
- Distinguish committed-history retention while Atlas is offline from storage failure or power loss before commit.

## Review Focus

- Concurrent append/drain/replay/clear: no missing or reordered committed events, no cursor from an obsolete subscription.
- Close/reconnect/overflow/token revoke during notification or send: no dangling references, no double request completion or socket reuse operation.
- Persistence failure before write and ambiguous post-write failure: observable degraded status, no blind duplicate retry, no access-control dependency.
- Config changes during debounce or audit append: one owner and coherent status, no fictitious movement, no overwritten queued command.
- Physical relay safety and IRAM call graph must be checked in actual actuator code rather than a disconnected test model.

## Task 1: Ordered Publication And Subscriber Ownership

**Files:** `firmware/main/audit_events.{hpp,cpp}`, `firmware/tests/audit_events_test.cpp`, `firmware/tests/event_stream_test.cpp`, `firmware/tests/CMakeLists.txt`; update all subscription call sites.

**Interfaces:** Keep `publish(AuditRecord) -> bool`, `append(AuditRecord) -> bool`, `drain(size_t)`. Change subscribe APIs to owned `shared_ptr<AuditSubscriber>` handles stored weakly in the publisher. Add `AuditPublisher::clear()` to serialize clear with publication and retire the current stream epoch. REST reads continue using AuditStore's existing synchronization.

- [ ] Add deterministic host regressions using condition-variable barriers, not timing sleeps: hold the first delivery while a second producer attempts append; mix append and drain; race two drainers and replay registration with commit. Assert ordered, unique IDs and a complete union of replay plus live records.
- [ ] Add lifetime regressions: release the external subscriber owner during delivery, unsubscribe from inside callback, replace subscription, overflow then close, and close while replay registration is paused. Assert callback object survives until delivery returns, closed streams cannot remain registered, and replacement cursor is unaffected. Use stream registration generations to discard a stale successful registration.
- [ ] Run these tests and observe expected failures on current code.
- [ ] Implement one publication-operation mutex across commit/readback/subscriber enqueue, replay registration, and clear. Use short queue/subscription locking separately. Copy a strong subscriber lease for each callback; track subscription generation. Unsubscribe does not wait for operation mutex and is safe from inside callback. Never call storage/socket APIs from notification callbacks.
- [ ] Preserve old best-effort admission behavior; do not move door events to that queue. Bound `drain(maximum)` by attempts including failures, acquiring operation serialization before each dequeue; return the successful-persistence count. Test bounded return under persistent write failure and a replenishing producer. On ambiguous append, report failure and avoid automatic retry.
- [ ] Clear invalidates the current stream before storage changes, without resetting IDs or changing Flash layout. Inject failures before metadata change and after a durable clearing marker; assert no obsolete replay/live continuation regardless of clear success.
- [ ] Run focused tests with bounded CTest timeouts; run an AddressSanitizer/UBSan build for lifetime tests. Attempt ThreadSanitizer on the focused concurrency tests and report if the environment cannot support it. Commit only after passing required tests.

## Task 2: Single-Owner SSE Transport Lifecycle

**Files:** `firmware/main/http_server.{hpp,cpp}`; create host-testable `firmware/main/sse_session_state.{hpp,cpp}` only for lifecycle logic actually used by production; add `firmware/tests/sse_session_test.cpp` and CMake entries.

**Interfaces:** AdminServer owns one SSE sender task and a protected `shared_ptr<SseSession>`. SseSession owns a `shared_ptr<AuditEventStream>`. A process-lifetime server notification callback wakes the sender; it captures no session pointer. Existing `/api/v1/events/stream` authorization, one-subscriber limit, and Last-Event-ID stay unchanged.

- [ ] Add failing lifecycle tests for start failure, close during replay/live delivery, notification after close, token-generation mismatch, overflow, idle disconnect, replacement, and exactly-once cleanup. A fake transport records sends/completion and fails controlled operations; tests execute the same production lifecycle logic.
- [ ] Create the single sender task once for the server. If it cannot start, reject SSE with 503 while HTTPS administration and local access stay usable.
- [ ] Begin/copy the async request and hand it to the worker only after registration succeeds. On setup failure, the HTTPS handler alone completes it; on accepted setup, only the worker sends/finalizes it. Protect the published session handle; retain a strong local reference while processing. Handle task/allocation/registration failure without leaking the async request or falsely reporting success.
- [ ] The worker sends replay before live records and sends an idle heartbeat every 15 seconds. It waits for notifications with a bounded periodic wakeup to check closure/generation. Socket sends retain the existing one-second send timeout. Stop/revoke/overflow marks closing and wakes the worker; no producer performs network I/O or request completion.
- [ ] Do not mark the session replaceable until all request/socket cleanup has finished. Do not operate on a socket after async completion makes it reusable. Verify API order against the installed ESP-IDF implementation and implement the fake transport assertions accordingly.
- [ ] Run lifecycle, publisher, legacy SSE tests and ESP-IDF build. Inspect lock order: handle/snapshot locks are released before publisher operations, network calls, or waiting. Commit the checked transport fix.

## Task 3: Durable Door Events And Coherent Settings

**Files:** `firmware/main/door_sensor.{hpp,cpp}`, `config_store.{hpp,cpp}`, `http_server.{hpp,cpp}`, `firmware/main/main.cpp`, `firmware/web/index.html`; tests `door_sensor_test.cpp`, `config_store_test.cpp`, `web_network_test.mjs` and shared test adapters.

**Interfaces:** Sensor-owner command contains config and monotonic nonzero command ID. HTTPS uses a non-overwriting queue of capacity one and returns 202 with ID; `door` status provides active config, readiness, state, outstanding command, eight terminal receipts, receipt retention boundary, and event-failure count as one coherent snapshot. NVS save/application occurs on the sensor owner, not independently in HTTP. Reject ID exhaustion; receipt expiration and reboot are unknown outcomes, never inferred success.

- [ ] Add failing tests for both opened and closed edges, exact debounce boundary, bounce, enable/disable and NC/NO change while a candidate is pending, identical saves, and corrupt/unavailable NVS. No synthetic movement after boot or applied config change.
- [ ] Add integration tests executing production tracking/publication with MemoryAuditStorage: live opened/closed delivery, Atlas disconnected then REST history/replay, recreation of AuditStore after reboot, unique IDs/time fields, queue pressure from unrelated best-effort events, and injected persistence failures. Include a written record followed by rollover erase failure: status reports failure, no retry, recovered history contains the record. Sensor failure must not change fingerprint cooldown/authorization or Hub command outcomes.
- [ ] Return door production to `AuditPublisher::append()` using the ordered/lifetime-safe Task 1 implementation. Increment a door-local failure counter for an unsuccessful append, retain actual physical state, and never retry ambiguous commits automatically. Keep Flash work out of the status lock.
- [ ] Process settings in one sensor owner; validate strict field values before admission, save before application, acknowledge terminal status only after applying or failing. Busy/unready submission fails visibly. No command overwrite. Retain eight terminal outcomes and explicitly expose the oldest retained ID; test failure followed by success, multiple accepted IDs, polling after later completion, receipt expiration, ID exhaustion, and reboot. Failed save retains the previous active config; boot corruption leaves disabled/unknown without stopping other services.
- [ ] Update UI to poll command outcome and live state. Preserve dirty form values during polling; generic form reset must not undo the saved setting. Display storage failure separately from sensor readiness.
- [ ] Test malformed/missing/duplicate/non-string fields via production parser helpers and unchanged session/CSRF protection. Run focused host tests and web tests, then full CTest and firmware build. Commit the finished integration.

## Task 4: Compatible Event Contract And Relay Evidence

**Files:** create `firmware/main/audit_event_format.{hpp,cpp}`; update actual REST/SSE serialization call sites and CMake. Tests: production serializer test, `event_stream_test.cpp`, `fingerprint_controller_test.cpp`, and a host actuator adapter test compiling `gate_actuator.cpp` against minimal GPIO/GPTimer fakes.

**Interfaces:** Common semantic name mapping with separate REST and SSE representations. Existing numeric REST type/result/source and string SSE type/result plus numeric source remain intact. Door fields in both: `event`, `source_name`, `door_state`, `elapsed_ms`, opaque `id`.

- [ ] Pin old enum values/record compatibility and old access/gate JSON types, then verify both door events and persisted elapsed time in REST and SSE. Factor production serializers so these are real tests rather than copies of formatting logic.
- [ ] Test actual GateActuator GPIO level/config order; inject failures in GPIO config, timer creation/registration/enable/start, count read, and alarm arm. Assert inactive outputs and unsuccessful pulse on failure. Use a simulated GPTimer to assert output active at 999 ms and inactive when callback fires at 1000 ms. Retain controller tests for ten-second cooldown and Hub idempotency.
- [ ] Correct any confirmed actuator defects; ensure early inactive outputs run before fallible startup paths including NVS. Remove/integrate the disconnected pulse model if it is not used by production, preserving meaningful actual-driver coverage.
- [ ] Build and inspect ELF/map/disassembly for the complete alarm call graph and internal-RAM context; retain cache-safe configuration guards. State that fake timing and disassembly cannot prove electrical pulse width.
- [ ] Run full tests and firmware build; verify unchanged `partitions.csv`/generated partition table and image fit.

## Task 5: Network UTC And Compatible Event Timestamps

**Files:** create `firmware/main/time_service.{hpp,cpp}` with host-testable validity/snapshot logic; update main/network integration, `audit_store.{hpp,cpp}`, all event creation sites, serializers/status, and CMake. Tests: time-service model, audit-store legacy/extension/rotation tests, event-format tests, existing controller cooldown tests.

**Interfaces:** `TimeSnapshot` supplies monotonic elapsed time, optional UTC epoch milliseconds and last-sync age. `TimeService` uses ESP-NETIF SNTP with `pool.ntp.org` as a named default; callback marks the current boot synchronized. AuditRecord adds in-memory optional UTC fields and an identifiable on-flash extension in unused bytes without moving old fields or increasing record size.

- [ ] Add failing tests for boot-before-sync, first sync, event capture racing first sync, network loss/holdover, wall-clock corrections forward/backward, reboot, and SNTP setup failure. Capture validity/sync age coherently across callbacks and producers; assert no invented UTC, no fatal time-service dependency, and unchanged cooldown/debounce under wall-clock jumps.
- [ ] Pin a legacy v1 record fixture and verify old elapsed time/IDs survive decoding as unknown UTC. Define the timestamp extension offsets/magic within unused bytes 160–507; keep CRC at 508–511 and the existing readable format version. Test new records, absent/unrecognized extension with valid CRC, CRC-invalid records, rotation, clear/recovery, and preservation of old history without partition changes.
- [ ] Initialize SNTP once after network stack initialization, never wait for synchronization in app startup or access-control tasks. Capture UTC at event creation for all audit producers; never fill queued events with drain-time UTC. Preserve monotonic control timing and expose sync state/age in status.
- [ ] Extend production REST/SSE serializers additively with nullable `timestamp_ms` and validity, preserving old field types. Verify the software occurrence timestamp survives persistence, REST history and SSE replay unchanged after later clock corrections; pre-sync history remains null even after later synchronization. Do not infer event UTC from Atlas reception or claim certified physical-edge precision.
- [ ] Run host tests and firmware build; record binary size, IRAM and static RAM. Measure free/minimum heap and sender/task stack margins with SNTP and the sender active, including peak history/replay allocations after enlarging AuditRecord; compare with observed pre-feature resources. Treat runtime headroom and final flash fit as separate checks.

## Task 6: Final Documentation, Review, And Publication

**Files:** README, `docs/hub-api.md`, `docs/relay-door-sensor.md`, current SVG/PNG wiring diagrams and any current access docs still describing GPIO10 as unused.

- [ ] Update the final pin table, relay H trigger and COM/NO isolation, GPIO10 pre-start uncertainty, GPIO5 cable protection, and exact door JSON examples. Clearly distinguish relay/access events from physical movement.
- [ ] Document NTP dependency, UTC versus client timezone, unknown pre-sync/legacy timestamps and holdover after network loss. Include a sync/no-network acceptance check without making access depend on time synchronization.
- [ ] Correct current wiring images and stale current documentation; historical plans can be labelled historical. Include separate recommendations for power/current budget and measure relay startup/reset behavior before wiring COM/NO.
- [ ] Complete independent C++ review over `6cec3cc` through the full current diff, fix verified defects, rerun affected checks. Do not claim final acceptance from the 17-test intermediate suite.
- [ ] Stage only intended work. Inspect status/diff/log; commit, fetch, rebase on fresh origin/master, rerun checks affected by any incoming changes, and push without force. Report any real shared-checkout conflicts instead of discarding edits.
- [ ] Verify attached ESP32 identity/port and flash only after software gates pass. No erase-flash or user reset. Prefer an app-only write to the known unchanged ota_0 slot after verifying the deployed table/boot selection; otherwise use the existing safe documented flash procedure. Confirm actual command ranges exclude NVS/audit, and inspect boot log.
- [ ] Ask the user for physical acceptance: multimeter, then relay 3V3/GND/IN with COM/NO disconnected, then GPIO5-GND button in NC/NO. Include power-on/reset and storage-load observations; report only observed results.

## Verification Boundary

Unit tests prove modeled/adapter behavior and ordered durable delivery while storage works. They cannot prove unobserved contact edges during power/cache interruption, surge protection, relay-board electrical behavior, pre-firmware pin state, or an exactly 1000 ms electrical pulse. Preserve the existing hardware and do not add automatic lock wiring or unauthorized cloud functions.
