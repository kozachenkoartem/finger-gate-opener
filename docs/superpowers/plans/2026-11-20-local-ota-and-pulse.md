# Local OTA And Relay Pulse Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add authenticated local-AP OTA with rollback and configurable 50–1000 ms gate pulse.

**Architecture:** OTA is a streaming HTTPS upload on port 443 which runs only in AP-only maintenance mode and writes the inactive OTA slot. A boot health guard validates a pending image before confirming it. FingerprintTask owns persisted pulse changes and applies them to subsequent GPTimer pulses.

**Tech Stack:** ESP-IDF 5.5, FreeRTOS, esp_ota_ops, HTTPS, host CTest.

**Spec:** `docs/superpowers/specs/2026-11-20-local-ota-and-pulse-design.md`

## Global Constraints

- Default pulse 150 ms; validate 50–1000 ms; preserve 10-second cooldown and GPIO8/GPIO10 safe output behavior.
- OTA is raw `application/octet-stream`, `Content-Length` 1 to `0x1D0000`, 5 minute total and 10 second progress timeout.
- OTA needs existing admin session, CSRF, Origin validation, AP-only maintenance and no signed-image requirement.
- No layout/NVS/user/TLS identity erasure; never use `erase-flash`.
- Enable bootloader rollback and require USB baseline migration before field OTA acceptance.

## Review Focus

- Interrupted upload and all pre-selection failures retain the active boot image.
- Boot-selection ambiguity forces reconciliation/restart rather than claiming no change.
- AP lease prevents expiry, recovery restart and Wi-Fi command interference during upload.
- Pending image confirms only after bounded critical startup; starvation/failure rolls back.
- Pulse update during active output affects only next pulse.

---

### Task 1: Persisted Gate Pulse Owner

**Files:** `gate_actuator.*`, `fingerprint_task.*`, `config_store.*`, HTTP/UI, focused tests.

- [ ] Add versioned `gate_pulse_ms` persistence and 150 ms fallback.
- [ ] Add owner queue/receipts in FingerprintTask; validate 50–1000 ms and apply next pulse only.
- [ ] Make GateActuator snapshot configured ticks per pulse; test bounds, active update and GPIO safety.

### Task 2: AP-Only Maintenance Lease

**Files:** `wifi_lifecycle.*`, `provisioning.*`, HTTP/UI, provisioning tests.

- [ ] Add absolute 30-second startup fallback AP deadline.
- [ ] Add owner-maintained maintenance/upload lease that quiesces STA/recovery transitions, pins AP and restores network after failure.
- [ ] Add authenticated maintenance endpoint and status; test retries, expiry and lease cleanup.

### Task 3: Streaming OTA And Boot Health

**Files:** new OTA module/platform adapter, HTTP server, main, sdkconfig/defaults, audit formatter/store, CMake, host tests.

- [ ] Implement host-testable OTA state machine and ESP streaming adapter using inactive partition and bounded buffer.
- [ ] Add raw upload branch before JSON body parsing, session/CSRF/AP-only checks, error cleanup and reboot coordinator.
- [ ] Persist/reconcile attempt journal and OTA audit extension; handle selection ambiguity.
- [ ] Enable rollback; arm pending-image health guard before fallible startup, validate critical services then confirm or rollback.

### Task 4: Documentation And Acceptance

**Files:** README, API/admin docs, OTA/pulse docs, web UI/tests.

- [ ] Document AP-only workflow, unsigned-image trust boundary, rollback and recovery.
- [ ] Add upload and pulse UI with warnings/receipts.
- [ ] Run host tests, ESP-IDF build, independent review; perform USB migration and AP OTA acceptance only when hardware is available.
