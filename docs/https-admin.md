# HTTPS administration

The foundation of Tasks 6–7 of the overall plan is implemented: login, mandatory
initial password change, sessions, CSRF, network status and protected initial
Wi-Fi setup. Fingerprint management and the opening indicator are described in
[`fingerprint-access.md`](fingerprint-access.md); recovery AP and network
changes are in [`network-recovery.md`](network-recovery.md). Relay pulse duration
and the persistent audit journal are described in the overall plan and
[`hub-api.md`](hub-api.md).

## Access

- On the LAN: `https://finger-gate-XXXX.local/` or `https://<STA-IP>/`.
- On the initial AP: `https://192.168.4.1/`. Initial setup and recovery are
  available only through the protected HTTPS portal on port 443; the plaintext
  HTTP provisioning listener was removed.
- Initial credentials: `admin` / `admin`. Protected status and Wi-Fi setup are
  unavailable until the password is changed. The new password is 12–128 UTF-8 bytes.
- Changing the password ends all sessions; sign in again.
- Before login only the login form is shown. After login the shared portal has
  network, firmware, journal and account sections; gate functions are under Device.
- The certificate is self-signed: the browser requires explicit trust on first
  access. IP and `.local` are separate browser addresses. The certificate has
  DNS SAN `finger-gate-XXXX.local`.

Each board generates its own P-256 key/certificate pair stored in one NVS
record. Source and binaries contain no shared private key. The certificate
survives reboot; a corrupt record is not silently replaced. The stated certificate
validity is 2024–2049. The private key is in ordinary NVS; this stage does not
add flash protection against physical readout.

## API contract

All listed administrator APIs are served by the TLS server on port 443. The
administrator API below uses a cookie session. The separate versioned Atlas API
uses a bearer token, rejects cookies and CSRF headers and is available only to
a trusted LAN hub; its REST routes remain on port 443, while SSE is available only
at `https://<host>:8443/api/v1/events/stream`. Both HTTPS servers use the same
device TLS identity. The contract is described in
[`hub-api.md`](hub-api.md).

| Method/path | Purpose |
| --- | --- |
| `POST /api/login` | JSON `username`, `password`; sets cookie |
| `GET /api/session` | CSRF token and `password_change_required` |
| `POST /api/password` | JSON `new_password`; ends all sessions |
| `POST /api/logout` | JSON `{}`; ends current session |
| `GET /api/status` | Device status and addresses without secrets |
| `GET /api/ntp` | Saved NTP server |
| `POST /api/ntp` | JSON `server`; saves NTP server and returns `reboot_required` |
| `GET /api/mqtt` | MQTT build: saved boot configuration without password and runtime diagnostics |
| `POST /api/mqtt` | MQTT build: save MQTT settings and safely reboot |
| `POST /api/wifi` | JSON `ssid`, `password`; on initial or recovery AP |
| `POST /api/acknowledge` | JSON `{}`; close AP after sending the response |
| `POST /api/network/recovery` | JSON `{}`; temporary AP for network changes |
| `POST /api/network/ap-password` | JSON `password`; individual AP password |
| `POST /api/hub/token` | JSON `{}`; create or rotate Atlas token, returned once |
| `DELETE /api/hub/token` | Revoke Atlas token |
| `GET /api/audit` | Read persistent administrator journal |
| `GET /api/device/events?after=<epoch:sequence>` | Paginated common portal journal, up to 32 events |
| `GET /api/device/events?before=<epoch:sequence>` | Newest-to-oldest journal; `0:0` starts at the latest record |
| `POST /api/audit/clear` | JSON `{}`; clear the persistent journal |
| `POST /api/door-sensor` | JSON `enabled` (`true`/`false`) and `contact` (`nc`/`no`); queue gate sensor change |
| `GET /api/ota` | Current version, selected and running slots, and OTA state |
| `POST /api/ota/baseline` | Confirm current USB image before first OTA |
| `POST /api/ota/upload` | Upload raw `.bin` over the home network or AP; `Content-Type: application/octet-stream` |

All APIs except login require a cookie; POST and DELETE also require
`X-CSRF-Token` and origin validation. During a mandatory password change only
session/password/logout are permitted. Cookie: `__Host-fg_session`, `Secure`,
`HttpOnly`, `SameSite=Strict`, `Path=/`.

`/api/mqtt` exists only in MQTT builds; SSE and None builds do not register the
route. The broker password is never returned; `password_configured` only reports
whether one is saved. In POST, omitting `password` preserves it; an empty string
clears it. Accepted settings are saved for the next boot and return
`202 {"reboot_required":true}`; after sending the response the device performs a
safe reboot. See [`mqtt.md`](mqtt.md) for validation, TCP without TLS, broker ACLs
and MQTT topics.

A successful `POST /api/ntp` likewise saves settings for the next boot, returns
`202 {"reboot_required":true}` and schedules the same safe reboot after the
response. While reboot is pending, another MQTT or NTP POST is rejected as a
conflict; the running SNTP service remains unchanged until the next boot.

The portal journal displays event description, source and UTC when synchronized,
or time since the corresponding boot. Detailed OTA codes distinguish observable
failure causes; a cause that cannot be determined after reboot is displayed as
unknown. Unknown codes remain visible. At startup, the reset reason is recorded
when ESP-IDF reports it; one boot does not establish whether or when previous
power loss occurred. Stable connection loss and recovery are recorded after a
10-second delay and limited to one event per 60 seconds; these intervals require
bench testing. JSON is limited to 1024 bytes; OTA upload uses a separate streaming
handler. Unknown/duplicate fields, nested objects, arrays, incomplete JSON and
NUL are rejected. Password verification uses PBKDF2-HMAC-SHA256, 60000 iterations
and an individual 16-byte salt. Verifier hashes and tokens are compared in
constant time.

Up to four sessions: 15 minutes without requests or eight hours absolute lifetime.
Five failed logins block login for 60 seconds. Sessions and lockout counters are
in RAM; the password is in NVS. Login/password change/network setup outcomes are
written to the serial log without credentials; persistent audit belongs to Task 8.

Wi-Fi credentials are saved only after obtaining a STA IP. The AP closes after
confirmation or five minutes after successful connection. An ordinary STA
disconnect triggers reconnection without opening an AP. mDNS advertises only the
active `_https._tcp:443` service.

## Local OTA

OTA requires a rollback-capable bootloader and compatible firmware previously
installed over USB. Open the device portal on the home network, or connect to its
protected AP and open `https://192.168.4.1/`. Sign in, check the current slot and,
on the first boot after USB migration, select **Confirm USB baseline**. This
writes OTA metadata for the current image; power loss during the operation may
require reflashing over USB. Then select and upload a trusted `.bin`. New images
are rejected until the baseline is confirmed.

During upload the current network mode is retained and automatic network
transitions are deferred. A disconnect aborts the upload; afterward the device
reconnects to the saved network. Port 443 is occupied by the upload, so other
requests may wait until it finishes. The indicator shows bytes sent by the phone,
not completion of image validation.

Upload is limited to the `0x1d0000` slot size, five minutes total and ten seconds
without progress. Successful image selection triggers reboot; if the connection
is lost, the outcome remains unknown until reconnection and version/status
inspection. Upload requires a valid administrator session and CSRF token; no
separate image signature is checked, so use trusted files only. A pending image
is confirmed after critical services are checked; a reset before confirmation
may cause a rollback-capable bootloader to restore the previous image. The process
and rollback must be bench-tested.

## Hub token and audit

An authenticated administrator creates, rotates or revokes the sole Atlas token
in the HTTPS portal. Creation and rotation display it exactly once; the interface
never displays an existing token. Atlas pins the device certificate and accesses
the API only over HTTPS on the LAN. Allow Atlas TCP 443 and 8443 to the device in
the firewall; do not expose these ports to the Internet. Port 443 allows up to
two shared client sockets for UI, administrator API and Hub REST, independent of
the separate single SSE socket on 8443. The token grants only status/event read
and gate-open requests, not administrator rights.

Rotation or revocation closes an active Atlas SSE subscription. Revocation cancels
accepted open commands that have not started, but does not interrupt an ongoing
pulse. The full REST/SSE contract, `409` cursor reset, at-most-once gate command
guarantee and audit privacy rules are in
[`hub-api.md`](hub-api.md).

The audit partition is added only by USB partition-table migration, not OTA.
Back up NVS before migration: power loss may require serial recovery, and the
backup contains sensitive data and must not be published.

## Verified on device on 2026-11-03

Firmware `122a1a9`, ESP32-C3, `/dev/ttyACM197`; NVS and partition-table layout
were preserved. The build uses `-Os`; the 0xe9580-byte image fits in the
0x100000 app partition. Host CTest: 8/8.

Confirmed on the board:

- Saved Wi-Fi connection and STA IP `192.168.1.193`.
- HTTPS `/` over IP and `finger-gate-a31d.local`: HTTP 200.
- `/api/status` without a cookie: 401.
- Login `admin/admin`: 200 and all required cookie flags.
- Session reports mandatory password change; status and Wi-Fi before change: 403.
- Password change without CSRF: 403.
- Logout with CSRF: 200; the old session then returns 401.
- 1024 nested opening brackets at login: 400; the server continues working.
- These checks were repeated after another reboot; the certificate SHA256 did
  not change. The checks did not change administrator or Wi-Fi credentials.

Visual indication and the full AP→STA scenario of this version still required
manual acceptance. The saved configuration was not automatically erased for it.

The user additionally confirmed changing the administrator password through the
web interface and successfully logging in with the new password after a full
power cycle. Rejection of the old password, absence of AP and the indicator were
not separately confirmed by that report.

## Manual checks

1. Open `https://192.168.1.193/` and trust the device certificate.
2. Log in with `admin/admin`: the interface should require a password change.
3. Set a password of at least 12 bytes and log in again with it.
4. Check status: STA IP, hostname, AP off. The ring is solid blue.
5. Log out: status access without login is denied.
6. Reboot the board. The AP does not appear; the new password persists and the
   old `admin` password no longer works. HTTPS is available over IP and `.local`.

Perform the full AP test separately when intentionally resetting only Wi-Fi
configuration: login and password change → incorrect network/three red flashes/
return to AP → correct network/yellow/three green/solid blue → status with IP →
confirmation → AP closed while HTTPS on STA remains available. Separately test
the five-minute timeout.

## Relay, sensor and time

`POST /api/door-sensor` returns `202` only for queue admission; it does not
confirm persistence or application. Check the `door` field in `GET /api/status`:
it contains active `enabled`/`contact`, `state`, readiness, storage error,
unrecorded-event count and command receipts. The contact only reports physical
movement and never grants or denies access.

The `time` status field includes SNTP availability, `synchronized` and
`last_sync_age_ms`. UTC is unknown until the first synchronization of the current
boot; access, cooldown, debounce and relay operation do not depend on it. The
full event and UTC contract and bench procedure are in
[`hub-api.md`](hub-api.md) and [`relay-door-sensor.md`](relay-door-sensor.md).
The default NTP server is `pool.ntp.org`; hostnames or IPs up to 253 ASCII
characters are allowed. A change in the device section is saved but applied only
after a safe reboot and does not change the running SNTP service.

## Host tests

CMake, a C/C++ compiler, OpenSSL development headers and ESP-IDF source are
required (the same cJSON as in the firmware is used):

```sh
. ~/esp/esp-idf-v5.5.3/export.sh
cmake -S firmware/tests -B /tmp/finger-gate-tests
cmake --build /tmp/finger-gate-tests
ctest --test-dir /tmp/finger-gate-tests --output-on-failure
```
