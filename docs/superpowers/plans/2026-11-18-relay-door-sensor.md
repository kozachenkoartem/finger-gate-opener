# Relay And Door Sensor Implementation Plan

**Revision notice:** Unfinished tasks 2–5 and remaining Task 1 verification are
superseded by `2026-11-19-relay-door-completion.md`. In particular, the interim
best-effort door queue does not satisfy durable Atlas delivery; do not use it as
the final implementation or treat earlier intermediate test runs as acceptance.

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a safe GPIO10 relay pulse and an optional, debounced GPIO5 gate-contact sensor with durable Atlas history and SSE events.

**Architecture:** Keep the ESP-IDF GPIO/GPTimer edge in `GateActuator`; move its output state policy into a host-testable model. Add an isolated GPIO5 polling owner using a host-testable debouncer and persist its settings through `ConfigStore`. Extend the current audit record vocabulary and existing publisher, REST history, SSE stream, admin status, and UI rather than adding delivery infrastructure.

**Tech Stack:** ESP-IDF 5.5.3, C++17, FreeRTOS, GPTimer, GPIO driver, NVS, HTTPS server, existing AuditStore/AuditPublisher, CMake/CTest.

**Spec:** `docs/superpowers/specs/2026-11-18-relay-door-sensor-design.md`

## Global Constraints

- GPIO8 is active-low LED and GPIO10 is active-high relay; inactive is GPIO8 high and GPIO10 low, established before NVS initialization.
- GPIO2/3/4 remain exclusively R558S UART TX, TOUCH_OUT, and UART RX; GPIO5 is contact input only.
- Preserve the 1000 ms GPTimer pulse, ten-second controller cooldown, and Hub command ledger semantics.
- Never erase flash or NVS; do not alter partition offsets or sizes.
- Door sensing is optional and disabled by default; it never gates fingerprint, relay, or Hub access.
- Use only current AuditStore/AuditPublisher, REST, and SSE for door delivery.
- Document that GPIO10 has no guaranteed pre-firmware state and that GPIO5 outdoor wiring needs hardware protection.

## Review Focus

- GPIO10 must be low and GPIO8 high after every initialization or timer-arm failure, including NVS failure before the fingerprint task starts; Task 1 covers model and production error paths.
- A bouncing or floating GPIO5 signal must not create a transition until unchanged for 75 ms; Task 2 tests candidate reset and exact boundary timing.
- Boot, enabling, and changing NC/NO polarity establish state without emitting movement; Task 2 tests all three baselines.
- Concurrent door, fingerprint, and Hub commits must reach an active SSE subscriber in durable ID order; Task 3 has deterministic commit/delivery and replay-registration race tests.
- Changing contact settings must persist atomically enough to fail closed as disabled/unknown on corrupt or unavailable NVS; Task 4 tests round-trip and errors.

---

### Task 1: Relay Pulse Model And GPIO10 Actuator

**Files:**
- Create: `firmware/main/gate_pulse_model.hpp`
- Create: `firmware/main/gate_pulse_model.cpp`
- Create: `firmware/tests/gate_pulse_model_test.cpp`
- Modify: `firmware/main/gate_actuator.hpp`
- Modify: `firmware/main/gate_actuator.cpp`
- Modify: `firmware/main/CMakeLists.txt`
- Modify: `firmware/tests/CMakeLists.txt`

**Interfaces:**
- Produces `GateOutputs { bool led_high; bool relay_high; }` and `GatePulseModel::begin(bool timer_armed)` / `complete()` for host tests and non-ISR policy.
- Adds `GateActuator::establish_safe_outputs()` called from `app_main()` before NVS; the alarm callback keeps direct IRAM GPIO writes and preserves `FingerprintGate::pulse() -> PulseResult`.

- [ ] Write failing host tests that assert idle/failure outputs are LED high and relay low, successful start sets LED low and relay high, completion restores both, and an active pulse rejects another start. Add ESP-IDF seams or checked helpers for GPIO/timer creation, callback registration, start, count-read, and alarm-arm failures.
- [ ] Run `cmake --build /tmp/opencode/finger-gate-tests --target gate_pulse_model_test && /tmp/opencode/finger-gate-tests/gate_pulse_model_test`; expect failure because the target is absent.
- [ ] Implement the model outside the ISR; call `establish_safe_outputs()` before NVS in `app_main()`, configure GPIO8 and GPIO10 to inactive levels before output mode, arm the GPTimer before active writes, and deassert both directly inside the IRAM critical-section alarm callback. Inspect the ISR call graph so no new flash function is invoked. On every error apply inactive outputs and keep `ready_` false.
- [ ] Run the focused host test and `idf.py -C firmware build`; expect success. Inspect the map/config guard to retain cache-safe GPIO/GPTimer requirements.
- [ ] Commit the focused relay change with its tests.

### Task 2: Door State Tracking And GPIO5 Owner

**Files:**
- Create: `firmware/main/door_sensor.hpp`
- Create: `firmware/main/door_sensor.cpp`
- Create: `firmware/tests/door_sensor_test.cpp`
- Modify: `firmware/main/main.cpp`
- Modify: `firmware/main/CMakeLists.txt`
- Modify: `firmware/tests/CMakeLists.txt`

**Interfaces:**
- Produces `DoorState { Unknown, Open, Closed }`, `DoorSensorConfig { bool enabled; bool normally_closed; }`, and `DoorStateTracker::sample(bool raw_high, uint64_t now_ms) -> optional<DoorState>`.
- `DoorSensor::start()`, `configure(DoorSensorConfig)`, and `status_json()` own GPIO5 pull-up, 10 ms polling, 75 ms debounce, baseline behavior, serialized reconfiguration, and audit publication.

- [ ] Write failing tracker tests for NC and NO interpretation, 75 ms debounce, bounce reset, disabled unknown, boot baseline, enable baseline, and polarity-change baseline.
- [ ] Run `cmake --build /tmp/opencode/finger-gate-tests --target door_sensor_test && /tmp/opencode/finger-gate-tests/door_sensor_test`; expect failure because the target is absent.
- [ ] Implement the pure tracker and a low-priority polling task that configures GPIO5 `INPUT_PULLUP`, takes the initial stable state without publishing, and calls the publisher only for later stable transitions. Serialize HTTPS reconfiguration through the task command queue; after reconfiguration the next stable sample is a new baseline. Keep relay/fingerprint paths independent of this task.
- [ ] Wire the sensor lifetime in `app_main()` after NVS and audit initialization and before HTTPS startup; if GPIO or task initialization fails, retain `unknown` and do not block other services.
- [ ] Run focused host tests and ESP-IDF build; expect success. Commit the door ownership layer and tests.

### Task 3: Door Audit Vocabulary, REST History, And SSE

**Files:**
- Create: `firmware/main/audit_event_format.hpp`
- Create: `firmware/main/audit_event_format.cpp`
- Modify: `firmware/main/audit_store.hpp`
- Modify: `firmware/main/audit_events.cpp`
- Modify: `firmware/main/http_server.cpp`
- Modify: `firmware/tests/audit_events_test.cpp`
- Modify: `firmware/tests/event_stream_test.cpp`
- Modify: `firmware/tests/api_router_test.cpp`

**Interfaces:**
- Adds `AuditType::Door`, `AuditResultCode::Opened`, `AuditResultCode::Closed`, and `AuditSource::DoorSensor`.
- Adds semantic name helpers plus separately tested REST and SSE serializers; REST preserves numeric fields and SSE preserves its string type/result and numeric source fields.

- [ ] Write failing tests that append an opened then closed door record, verify opaque IDs persist across a new publisher, REST serialization contains `door.opened`/`door.closed` and `door_sensor`, and SSE delivers/replays both exact event names. Add controlled races between synchronous `append()`, queued `drain()`, and replay registration proving no missing, duplicate, or reordered IDs; cover subscriber self-unsubscribe and stream-close callback paths, plus legacy access/gate payloads.
- [ ] Run the focused `audit_events_test`, `event_stream_test`, and `api_router_test`; expect failures on unknown door enum/string mapping.
- [ ] Append the new enum values only. Add publisher commit-to-delivery serialization that permits subscriber self-unsubscribe. Factor production serializers into host-testable code. Make `DoorSensor` use `AuditPublisher::append` after a stable transition; test failure before persistence and ambiguous completion/readback failure, retaining physical state, incrementing a visible failure counter, and never retrying an unchanged state automatically.
- [ ] Run focused tests and full CTest; expect all current and new tests to pass. Commit the compatible audit/API extension.

### Task 4: Persistent Door Settings, HTTPS Status, And Admin UI

**Files:**
- Modify: `firmware/main/config_store.hpp`
- Modify: `firmware/main/config_store.cpp`
- Modify: `firmware/main/door_sensor.hpp`
- Modify: `firmware/main/http_server.hpp`
- Modify: `firmware/main/http_server.cpp`
- Modify: `firmware/web/index.html`
- Modify: `firmware/tests/config_store_test.cpp`
- Modify: `firmware/tests/web_network_test.mjs`

**Interfaces:**
- Adds `ConfigStore::save_door_sensor(const DoorSensorConfig&)` and `load_door_sensor(DoorSensorConfig*)` under a versioned `door_sensor` NVS key.
- Adds authenticated `POST /api/door-sensor` and a `door` object to `/api/status` and `/api/v1/status`.

- [ ] Write failing config tests for default disabled values, NC/NO round trip, malformed bytes, and unavailable store. Add door task tests for disable/reconfigure during debounce and append failure. Extend web tests for status rendering and strictly formed settings requests; add router-level checks for invalid, missing, extra, duplicate, non-string, unauthenticated, and CSRF-invalid requests.
- [ ] Run `config_store_test` and `web_network_test`; expect failure before the new config/API fields exist.
- [ ] Implement versioned validation and read-back-confirmed persistence. Reject malformed `enabled`/`contact` values before saving; only enqueue a new configuration after storage succeeds, wait for task acknowledgement, then reset the sensor baseline without publishing. On queue failure report an error and document that saved settings apply on next boot.
- [ ] Add the session/CSRF protected route, increase URI capacity only if registration requires it, append `door` to both status contracts without removing existing fields, and add UI controls/status text.
- [ ] Run full host CTest, web test, and ESP-IDF build; expect success. Commit settings/UI changes.

### Task 5: Documentation And Hardware Acceptance Preparation

**Files:**
- Modify: `README.md`
- Modify: `docs/hub-api.md`
- Modify: `docs/r558s-esp32c3-wiring.svg`
- Modify: `docs/r558s-esp32c3-wiring.png`
- Create: `docs/relay-door-sensor.md`

**Interfaces:**
- Documents final fixed pin map, `door.opened`/`door.closed` Hub behavior, GPIO10 boot risk, contact protection, and bench acceptance.

- [ ] Add documentation tests/checks by searching current firmware and docs for stale R558S GPIO5 assignments and validating SVG/PNG labels against the table.
- [ ] Document a three-stage bench procedure: disconnected output voltage/multimeter check, relay module check with no COM/NO load, then a button between GPIO5 and GND for NC and NO configuration/debounce verification. State that lock wiring and hardware acceptance are user-performed.
- [ ] Run host CTest, `idf.py -C firmware build`, `git diff --check`, size/partition checks from the build output, and confirm neither command invokes erase-flash.
- [ ] Perform an independent C++ review, fix confirmed findings, rerun affected verification, then commit documentation and push only after `git fetch` plus `git rebase origin/master`.

## Hardware Verification Limits

Host tests prove state policy, debounce, NVS codecs, audit persistence/order, REST serialization, and SSE replay. ESP-IDF builds prove production compilation but not GPIO electrical behavior or GPTimer duration. Neither can prove GPIO10's reset level, relay trigger polarity/current, GPIO5 cable noise immunity, or the selected module's optocoupler wiring. The documented bench procedure is mandatory before COM/NO is connected to the gate opener.
