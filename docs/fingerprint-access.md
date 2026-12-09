# Fingerprint enrollment and opening tests

## Implemented behavior

- HTTPS interface: list, enroll, cancel, rename, assign roles and delete fingerprints.
- A new record is always an active `User`; the administrator assigns `Master`
  separately. Both roles can open the gate; at most two Masters can be active.
- Enrollment requires four scans with complete finger removal between scans,
  one overall 120-second deadline, duplicate detection and a free slot.
- Local recognition works independently of Wi-Fi and HTTPS.
- GPIO8 is the built-in active-low indicator, and GPIO10 is the active-high
  H-trigger relay module input; both receive one 1000 ms pulse. The former
  heartbeat blink has been removed. Connect relay COM/NO to the actuator only
  after the bench test in [`relay-door-sensor.md`](relay-door-sensor.md).
- An accepted pulse is followed by a 10000 ms cooldown, not extended by repeated
  matches. Holding a finger does not cause repeated opening; finger removal and
  touch suppress bounce shorter than 30 ms.
- Three separate matches of the same Master within a fixed 10-second window
  start one local User enrollment after the third touch is released. Matches
  during cooldown also count toward the gesture. A different finger resets the
  sequence. The default local name is `Палец №N`.

The fingerprint task is the sole owner of UART1, the registry and UserStore.
Web commands use an eight-entry queue; at most one command is executed per pass.
The API returns 202 with `command_id`; the result is in the snapshot's eight most
recent receipts. Queue admission does not mean success. Cancellation specifies
the enrollment ID and cannot cancel a newer enrollment.

GPIO8 and GPIO10 are controlled by a hardware GPTimer: alarm and GPIO control
are in IRAM, and a cache-safe ISR turns both outputs off during NVS writes and
independently of UART waits. The timer is armed before enabling outputs in a
critical section. Software tests do not establish electrical pulse duration or
the safety of a particular relay during power-on and reset.

## HTTP API

The existing HTTPS session and CSRF protections are used; the initial password
must be changed. POST accepts flat JSON with string fields, up to 1024 bytes.

| Path | Method and fields |
| --- | --- |
| `/api/fingerprints` | GET: users, quarantine, enrollment, last decision and receipts |
| `/api/enrollment/start` | POST: `name` (optional, up to 64 bytes) |
| `/api/enrollment/cancel` | POST: `operation_id` |
| `/api/users/rename` | POST: `slot`, `name` |
| `/api/users/role` | POST: `slot`, `role` (`User` or `Master`) |
| `/api/users/delete` | POST: `slot` |

Slots range from 0 to 99. Unknown, inactive and quarantined records do not grant
access. There is no direct opening endpoint in the administrator web API.

## Persistence and recovery

An intent is persisted before changing the sensor. Mutating UART commands are
not retried automatically. Ambiguous store/delete outcomes are checked by
reading the index and, for store, searching the current template. If confirmation
is impossible, the slot is excluded from access and allocation. At boot, sensor
and metadata are reconciled; the sensor database is never cleared automatically.

Name and role changes do not modify sensor templates. Before a destructive
rollback of a failed commit, a separate NVS quarantine marker is confirmed. If
storage cannot confirm even that marker, the template is retained and the result
is `commit_indeterminate`/`update_indeterminate`: this is not confirmation of a
successful rollback. After reboot, a complete committed record may be restored
if no prohibition survived. An administrator must inspect the user and quarantine
lists after this result. A total NVS write failure cannot guarantee that a new
prohibition survives reboot.

## Checks before hardware acceptance

- Host CTest: 9/9 targets; controller tests cover 21 scenario groups, including
  repeated storage failures, lost store/delete acknowledgments, reboot, deadline,
  held finger, Master limit/gesture and cooldown from the actual output timestamp.
- Embedded JavaScript syntax was checked.
- The ESP-IDF build and IRAM placement of ISR/GPIO/GPTimer control are checked
  before flashing. Visual indications, actual GPIO8 pulse duration and physical
  scans require board testing.

### Board test on 2026-11-03

Firmware `daf7703` was flashed through `/dev/ttyACM0` to the same ESP32-C3 with
USB MAC `E8:3D:C1:9B:A3:1C`. esptool verified the flashed bootloader/app/partition
table hashes. The partition layout and NVS were not erased; the 0xf0e90 image
fits in the 0x100000 app partition. The serial log reported
`Controller ready=1, users=0, quarantined=0`. Saved Wi-Fi connected with STA IP
`192.168.1.193`. HTTPS `/` over IP and `finger-gate-a31d.local` returned 200;
`/api/fingerprints` without a session returned 401. Physical enrollment and
opening remained to be checked using the procedure below at that time.

### User confirmation after fix `2bc8716`

- An enrolled fingerprint opens the gate; GPIO8 turns on once for about one second.
- The Master gesture of three separate touches starts enrollment; adding another
  finger this way followed the expected sequence.

The user also confirmed:

- After a full power cycle, users, names and roles remain; enrolled fingers still open.
- An unknown finger does not activate GPIO8; enrolling an existing print returns `duplicate`.
- Canceling enrollment creates no user; a fingerprint deleted through the portal no longer opens.
- A second Master can be assigned, but a third cannot.

Hardware testing without Wi-Fi was skipped by agreement because turning off the
home router would affect other users. This scenario was not verified on the
device. A separate hardware enrollment-timeout test was also not confirmed.

## User acceptance

1. Open the HTTPS portal and sign in with the saved password. The **Fingerprints**
   section should appear. Fully refresh if the page is old.
2. Verify GPIO8 does not blink while idle or pulse at power-on. The R558S ring is blue when idle.
3. Enter a name and select **Add fingerprint**. The ring turns yellow. Following
   the prompts, scan the same finger four times, removing it fully between scans,
   within 120 seconds.
4. Wait for `enrolled`, three green flashes and a return to blue. A `User` appears
   in the list. Remove the finger fully after enrollment.
5. Apply an enrolled finger: GPIO8 should light for about one second and turn off.
   **Refresh fingerprints / last access** should show `granted`.
6. Hold the finger: there should be no second pulse. Remove and reapply it within
   ten seconds: GPIO8 stays off and the decision is `cooldown`. After cooldown,
   a new separate touch permits another pulse.
7. Apply an unknown finger: three red flashes; GPIO8 stays off.
8. Select **Set Master** for a record. The role should update immediately and the
   finger should still open. A third Master cannot be assigned.
9. Power-cycle the board: password, name/role and fingerprint persist. GPIO8
   stays off at startup and recognition resumes. Also test with Wi-Fi off.
10. For the Master gesture, touch the same Master finger three separate times in
    ten seconds. After releasing the third touch, yellow enrollment mode should
    begin. Enroll another finger; it should become a User.

Also test cancellation, duplicate, timeout, renaming and explicit deletion of a
test fingerprint using the confirmation button. Physical enrollment and deletion
tests are not run automatically.
