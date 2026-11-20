# Safe SSE Handler Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Move SSE to a dedicated TLS server on port 8443 with one authenticated, handler-owned connection that cannot race HTTPD socket reuse.

**Architecture:** The existing HTTPS server on port 443 continues serving the UI and API except the SSE route. A second ESP-IDF HTTPS server on port 8443 exposes only `/api/v1/events/stream`; its handler owns the request for its whole lifetime and writes SSE frames directly. It does not call `httpd_req_async_handler_begin`, `httpd_req_async_handler_complete`, or `httpd_sess_trigger_close`. `SseSessionOwner` enforces one stream, and each server keeps a separate HTTPD task, so the SSE handler cannot stall API routes on port 443.

**Tech Stack:** ESP-IDF 5.5 HTTPS server, FreeRTOS task notifications, C++17, host CTest.

**Spec:** `docs/superpowers/specs/2026-11-18-relay-door-sensor-design.md`

## Global Constraints

- Preserve Hub token authentication, `Last-Event-ID` replay, cursor reset and one-stream admission behavior.
- Fix the SSE endpoint at `https://<host>:8443/api/v1/events/stream`; API/UI remain at `https://<host>:443`.
- Do not use `httpd_req_async_handler_*` or `httpd_sess_trigger_close` for SSE.
- Keep audit commit-before-delivery and durable history semantics unchanged.
- Do not change `partitions.csv`, erase NVS, commit, push, or flash as part of this plan.
- Support one Hub SSE client only: a reconnect that overlaps an uncleared old connection waits at the connection layer and must retry after the old connection closes; no HTTP 409 is promised.
- Bound handler task resource use: one SSE client socket, event queue capacity remains 8, heartbeat remains 15 seconds. Limit port 443 to two client sockets for one administrator panel.
- Keep `CONFIG_LWIP_MAX_SOCKETS=10`; remove the provisioning plaintext HTTP landing listener so recovery/setup use the protected port-443 panel and cannot create a third HTTPD instance.
- TLS certificate and key are shared read-only by both HTTPS servers; each server uses its own HTTPD task, listen port, unique control port and client socket limit.

## Review Focus

- A status or gate-open request to port 443 while an SSE request is live on port 8443 remains serviceable; cover with an integration/acceptance check.
- An overlapping Hub reconnect does not evict the active stream and succeeds after the old stream retires; document this connection-level behavior.
- A token generation change, audit clear, queue overflow, or failed write exits the handler and releases admission exactly once; test through the handler-loop state abstraction.
- Replayed records drain promptly without a one-second inter-frame delay; test a multi-record replay batch.
- An idle stream sends a heartbeat after 15 seconds and exits on its failed write; test deterministic elapsed-time input.
- A close requested while a replay frame is being sent stops before the next frame; test a transport that closes its session during first send.

---

### Task 1: Start a Dedicated TLS SSE Server

**Files:**
- Modify: `firmware/main/http_server.hpp`
- Modify: `firmware/main/http_server.cpp`
- Modify: `firmware/main/sse_session_state.hpp`
- Modify: `firmware/main/sse_session_state.cpp`
- Modify: `firmware/main/CMakeLists.txt`
- Modify: `firmware/sdkconfig`
- Modify: `firmware/main/provisioning.hpp`
- Modify: `firmware/main/provisioning.cpp`
- Test: `firmware/tests/sse_session_test.cpp`
- Test: `firmware/tests/event_stream_test.cpp`

**Interfaces:**
- Consumes: `AuditEventStream::open`, `take_next`, `close`, and `AuditEventStream::sse_frame`.
- Produces: a port-8443 handler-owned `SseSession` loop with `bool process(const std::function<uint32_t()>& token_generation, uint64_t now_ms)` indicating whether immediately pending work remains.

- [ ] **Step 1: Write lifecycle tests without HTTPD async completion**

Add tests that assert the active stream is not evicted by a rejected overlap, a close during the first replay write sends no second record, a token generation change during a batch stops later frames, and a multi-record replay reports pending work until drained.

- [ ] **Step 2: Run focused tests to confirm the current async lifecycle does not meet the new contract**

Run: `ctest --test-dir firmware/tests/build -R 'sse_session_test|event_stream_test' --output-on-failure`

Expected: new lifecycle tests fail before implementation.

- [ ] **Step 3: Implement handler-owned `SseSession` processing**

Change `SseSession::process(const std::function<uint32_t()>&, uint64_t)` to send a bounded batch while rechecking closure and the current generation before every frame and return whether replay or queued events remain. Keep `SseTransport` host-testable, but remove async completion and deferred cleanup states.

- [ ] **Step 4: Start the dedicated TLS server and implement its only route**

Configure a second `httpd_ssl_start` instance with the existing certificate/key, `port_secure = 8443`, a unique `httpd.ctrl_port`, one client socket and only the stream route. Limit the existing port-443 server to two client sockets. Bind successful bearer authorization atomically to the Hub token generation, validate it again before stream admission, and use the captured generation for every dynamic per-frame generation check. Set the SSE response headers on the original port-8443 request after successful admission, then loop: process pending frames, wait with the existing 1-second bounded period only when no work is pending, and exit on close, token revocation, failed write, or application stop. Use a heap-owned, generation-tagged wake target whose task handle remains valid through handler retirement; the callback captures neither request nor handler-stack storage. On all exits, send the terminal chunk only if no write failed, close the `AuditEventStream`, clear the callback, release `SseSessionOwner`, and return the appropriate handler result.

- [ ] **Step 5: Remove obsolete sender task code and async APIs**

Remove `sender_task_`, `run_sender`, `wake_sender`, async request handling, and `httpd_sess_trigger_close` dependencies. Remove the SSE route from port 443. Remove `Provisioning`'s plaintext HTTP server startup and route; protected setup/recovery remains available through the existing port-443 panel. Define the application-owned stop flag before either HTTPS server is stopped, wake the stream handler, and retire its wake target only after the handler has returned. If port-8443 start or route registration fails, stop that server and leave port 443 available. Preserve ordinary HTTPS server startup and all non-SSE routes.

- [ ] **Step 6: Run focused lifecycle tests**

Run: `ctest --test-dir firmware/tests/build -R 'sse_session_test|event_stream_test' --output-on-failure`

Expected: PASS.

### Task 2: Document and Verify Embedded Integration

**Files:**
- Modify: `firmware/tests/CMakeLists.txt`
- Test: `firmware/tests/sse_session_test.cpp`
- Test: `firmware/tests/event_stream_test.cpp`
- Modify: `README.md`
- Modify: `docs/hub-api.md`
- Modify: `docs/https-admin.md`

**Interfaces:**
- Consumes: Task 1 handler-owned lifecycle.
- Produces: verification evidence that no HTTPD async socket lifecycle remains in SSE code.

- [ ] **Step 1: Add direct source-level regression coverage where host HTTPD is unavailable**

Assert the SSE lifecycle does not call `httpd_req_async_handler_begin`, `httpd_req_async_handler_complete`, or `httpd_sess_trigger_close`; retain behavior tests for auth, `Last-Event-ID`, replay, overflow and token revoke. Cover authorization-token rotation between authorization and admission, terminal-write failure, and copied ready callbacks racing handler retirement with the heap-owned wake target.

- [ ] **Step 2: Document fixed port 8443 and dual-server resource behavior**

Document the exact Hub endpoint, that it uses the same TLS identity as port 443, the one-Hub-client reconnect behavior, the port-443 two-panel-socket limit, and that port 443 API/UI traffic remains independent. Update examples and device firewall guidance; state that setup/recovery uses protected HTTPS and the provisioning plaintext HTTP listener was removed.

- [ ] **Step 3: Run the full host test suite**

Run: `ctest --test-dir firmware/tests/build --output-on-failure`

Expected: all tests pass.

- [ ] **Step 4: Build the ESP-IDF firmware**

Run: `. "$HOME/esp/esp-idf-v5.5.3/export.sh" && idf.py -C firmware build`

Expected: build passes and the application remains within the `0x1d0000` OTA slot.

- [ ] **Step 5: Check the diff and perform independent C++ review**

Run: `git diff --check`

Expected: no whitespace errors. Request review focused on dual-server TLS/resource settings, handler/request ownership, admission cleanup and callback lifetime.
