# Final Provisioning Implementation Plan

> Historical plan. It predates the completed relay and door-sensor wiring.

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Deliver and physically verify a complete local Wi-Fi provisioning flow with unambiguous R558S indication, browser-visible connection status, persistent credentials, and mDNS discovery.

**Architecture:** `Provisioning` owns ESP Wi-Fi, SoftAP, HTTP and mDNS lifecycle. A new indicator scheduler owns desired visual state, but the fingerprint task remains the only R558S UART owner and applies queued LED transitions. Provisioning state is persisted in NVS and exposed through a status endpoint.

**Tech Stack:** ESP-IDF 5.5.3, C++17, FreeRTOS, NVS, ESP Wi-Fi, ESP HTTP Server, ESP mDNS, host CMake/CTest.

**Spec:** `docs/superpowers/specs/2026-11-03-finger-gate-opener-design.md`

## Current State

- Commits through `8a48028` are on `master`.
- Uncommitted files: `docs/superpowers/specs/2026-11-03-finger-gate-opener-design.md`, `firmware/main/main.cpp`, `firmware/main/provisioning.cpp`, `firmware/main/provisioning.hpp`.
- Board `/dev/ttyACM197` runs an interim AP at `FingerGate-A31D`, password `fingergate`, address `192.168.4.1`.
- Verified from the laptop: DHCP assigned `192.168.4.2`; `curl http://192.168.4.1/` returned the setup form.
- The interim implementation is not secure or complete: no URL decoding, no credential persistence, no AP shutdown flow, no mDNS, and no final LED state machine. Do not treat it as a completed provisioning stage.

## Global Constraints

- GPIO3/4/5 and UART1 remain exclusively for R558S; GPIO10 stays unconfigured.
- GPIO8 is the temporary gate actuator: one-second pulse only when access-control work reaches that stage.
- SoftAP uses `FingerGate-XXXX`, WPA2, `192.168.4.1/24`; default developer password is `fingergate`.
- AP indicator: short blue R558S pulse every two seconds; connecting: yellow; success: three green flashes; failure: three red flashes then AP blue pulse.
- AP remains active while browser receives the final result, then shuts down only after explicit acknowledgement or a defined timeout.
- Credentials use NVS and must survive reboot; normal station loss never reopens AP.

## Review Focus

- URL-encoded SSID/password input, including spaces and percent escapes, must decode correctly.
- Incorrect credentials must reach an observable failure state rather than remaining indefinitely "connecting".
- Event callbacks and HTTP handlers must not access R558S UART directly.
- AP shutdown cannot occur before the browser receives a success response.
- NVS/mDNS initialization failures must fail closed without erasing stored credentials.

---

### Task 1: Provisioning State And Browser Status

**Files:** `firmware/main/provisioning.hpp/.cpp`, `firmware/tests/provisioning_state_test.cpp`, `firmware/tests/CMakeLists.txt`.

- [ ] Write host tests for `ApReady`, `Connecting`, `Connected(ip)`, `Failed(reason)`, URL-form decoding, and invalid request input.
- [ ] Implement a platform-independent `ProvisioningState` and form decoder; expose JSON from `GET /api/status` with state, human-readable message, STA IP, AP IP, and hostname.
- [ ] Change the setup page to submit asynchronously and poll status without replacing the page.
- [ ] Run host CTest and `idf.py -C firmware build`; commit.

### Task 2: Durable Wi-Fi And mDNS Lifecycle

**Files:** `firmware/main/config_store.hpp/.cpp`, `firmware/main/provisioning.hpp/.cpp`, `firmware/main/CMakeLists.txt`.

- [ ] Write host tests for credential round trip, unavailable storage, and station reconnect policy.
- [ ] Persist accepted SSID/password in NVS, reconnect on boot without AP, and leave AP closed on ordinary disconnect.
- [ ] Create hostname `finger-gate-XXXX` from SoftAP MAC; register mDNS hostname, instance name `Finger Gate`, and `_http._tcp` service after STA gets an IP.
- [ ] Keep AP until a status acknowledgement endpoint is called or a five-minute timeout elapses, then stop HTTP/AP without interrupting STA.
- [ ] Run host CTest and ESP-IDF build; commit.

### Task 3: R558S Indicator Scheduler

**Files:** `firmware/main/indicator.hpp/.cpp`, `firmware/main/fingerprint_task.hpp/.cpp`, `firmware/main/main.cpp`, `firmware/tests/indicator_test.cpp`.

- [ ] Write host tests for AP pulse cadence, connecting/success/failure priority, flash counts, and return to AP state.
- [ ] Remove direct `set_r558s_backlight()` calls from `main.cpp`; queue desired indications to the single UART owner.
- [ ] Implement timer-driven transitions without delaying recognition transactions; use supported colors only (`Blue`, `Green`, `Red`, `Yellow`).
- [ ] Run host CTest and ESP-IDF build; commit.

### Task 4: Final Review And Hardware Acceptance

- [ ] Run full host CTest and ESP-IDF build.
- [ ] Request independent review of all provisioning commits; fix verified important findings with tests.
- [ ] Flash once to `/dev/ttyACM197`.
- [ ] Hardware acceptance: verify AP blue pulse; load page; submit invalid credentials and observe red/failure status; submit valid credentials and observe yellow then three green, IP/hostname status, AP confirmation page, AP shutdown, reboot station reconnection, and `finger-gate-XXXX.local` resolution.
- [ ] Record actual results in `docs/r558s-protocol.md` or a new provisioning verification document; commit.
