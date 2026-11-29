# Local OTA And Relay Pulse Design

## Intent

Обновлять firmware у калитки с телефона без USB и доступа к домашней Wi-Fi сети. Одновременно снизить нагрузку реле и стабилизатора: relay/GPIO10 и gate LED/GPIO8 используют настраиваемый короткий общий импульс вместо фиксированной секунды.

## OTA

- OTA доступна только через существующую защищённую administration session и CSRF token.
- До первого OTA выполняется one-time USB migration bootloader с `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`. Миграция проверяется serial boot log до разрешения OTA.
- Upload endpoint принимает raw `application/octet-stream` ESP-IDF application image через HTTPS `POST`; multipart and chunked transfer are rejected. Maximum `Content-Length` is `0x1D0000` bytes and upload timeout is 5 minutes.
- Образ не обязан иметь отдельную криптографическую подпись. This deliberately permits any structurally valid image supplied by an authenticated administrator; administrator credentials and AP access are the authorization boundary.
- Проверка целостности и формата выполняется ESP-IDF OTA API при записи неактивного `ota_0`/`ota_1` slot. Частичный, oversized или invalid image не меняет boot partition.
- После успешной записи устройство сохраняет audit attempt (image size and SHA-256), переключает boot partition, returns accepted response, then performs a controlled restart. Client disconnect after boot selection is an ambiguous outcome: the device still restarts and the client must reconnect and inspect status/audit.
- Новый образ запускается pending verification. It marks itself valid after NVS, audit store and gate safe outputs initialize and the port-443 HTTPS server starts, without requiring STA association. Any reset before validation causes ESP-IDF rollback on the next boot to the prior verified image.
- Existing NVS, users, Hub token, TLS identity, audit partition and partition layout are preserved. `erase-flash` is never used.

## Maintenance AP

- OTA UI/API доступна только при активной provisioning/recovery AP, including startup fallback and explicitly requested recovery, and the request must originate from the AP subnet `192.168.4.0/24`.
- Телефон подключается к AP, открывает `https://192.168.4.1`, проходит существующую administrator authentication и загружает image.
- OTA endpoint returns `403` when AP is inactive, even for valid session; no OTA route is exposed on the Hub SSE server or port 8443.
- The existing TLS identity is used. UI clearly warns that connection will end after successful upload and device will restart.
- One OTA upload at a time. Gate, fingerprint, door sensor, audit delivery and normal administration are best-effort during transfer; a second upload returns conflict. Active recovery AP lifetime is pinned during an upload and resumes its normal deadline after cleanup.
- Partial, disconnected, timed-out, oversized or invalid uploads leave the current boot partition unchanged, release the upload lock and append a failed OTA audit record. Power loss before boot selection likewise leaves the current image selected.

## Relay Pulse

- Default pulse length is 150 ms.
- `GPIO8` active-low gate LED and `GPIO10` active-high relay are set and cleared under the existing same critical-section/ISR-safe control path, preserving inactive-safe levels. Their GPIO writes are sequential; no atomic hardware simultaneity is claimed.
- The configurable pulse range is 50 to 1000 ms, integer milliseconds.
- FingerprintTask owns pulse setting commands and receipts, persists `gate_pulse_ms` in ConfigStore and applies a new value only to the next pulse. Missing/corrupt setting uses the 150 ms default; persistence failure rejects the change while existing access continues.
- Current access cooldown remains 10 seconds and remains monotonic. The configured pulse duration does not alter cooldown, audit ordering, or Hub idempotency.

## UI And API

- Add authenticated admin endpoints for OTA upload/status and gate pulse setting/status; retain CSRF protection and `Cache-Control: no-store`. OTA attempts, image SHA-256/size, rollback and pulse-setting changes are retained in audit.
- Admin UI exposes current pulse milliseconds, validation/error state, and OTA upload only while AP is active.
- OTA upload requires a filename with `.bin` extension, but server-side image verification is authoritative.
- Document local AP workflow, rollback behavior, risks of untrusted images, supported pulse range and relay bench verification.

## Non-Goals

- No internet download, cloud OTA service, Hub-triggered OTA, signed image infrastructure, or automatic background update.
- No partition layout, audit format, user database, TLS identity or Wi-Fi credential migration.
- No claim of relay contact suitability without physical bench validation.
