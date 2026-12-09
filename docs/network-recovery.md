# Recovery AP and changing Wi-Fi

## Purpose

From the HTTPS portal, an administrator can temporarily open `FingerGate-XXXX`,
connect to it and change the board's home network without USB or an NVS reset.
The administrator password and enrolled fingerprints are unchanged.

Three independent secrets are used: the administrator password, the password
for the selected Wi-Fi network and the device's FingerGate AP password. Changing
one does not replace the others.

The network state machine and Wi-Fi driver are in the shared `device_network`
component. NVS settings remain in Finger Gate through an adapter; sensor lighting
receives only network state notifications and is not a component dependency.

## Behavior

- **Open recovery AP (5 minutes)** opens a WPA2 AP at `192.168.4.1`. Opening an
  already active AP does not extend the window.
- The default AP password is `fingergate`. Use **Save AP password** to set an
  individual password of 8–63 printable ASCII characters. It is stored in NVS
  and not returned by the API. Changes are allowed only while the AP is off.
- The new AP password is applied before advertisement. After a password change,
  the next recovery AP opening briefly restarts the Wi-Fi radio and STA
  connection. Local recognition and GPIO8 continue in their own task.
- A new network is tested for up to 30 seconds. Previous credentials remain
  accepted until a confirmed STA IP and successful settings commit.
- On an incorrect password, timeout, lost events or storage error, the board
  returns to the previous network. Status retains `last_trial: failed`.
- The five-minute recovery AP also closes during a failed trial or recovery.
  Closing it does not cancel safe STA recovery. A close error appears as
  `ap_closing` and is retried at one-second intervals.
- **Finish setup and close AP** closes the AP after sending the response without
  waiting for the full window. STA must be connected and no trial may be pending.
- The initial AP on a device without credentials has no recovery timeout until
  the first successful setup; afterward it closes on confirmation or after five
  minutes. An ordinary STA disconnect never opens the AP by itself.

ESP32 uses one Wi-Fi radio: a channel change when connecting to another network
may briefly disconnect the AP client. Reconnect to FingerGate and open
`https://192.168.4.1/` to check the result. HTTP on the AP contains only a link
to HTTPS. At the new address the browser may again ask you to trust the self-signed
certificate; the administrator password remains unchanged.

## API and execution

All POST requests require HTTPS, a valid session after changing the initial
password, `application/json` and `X-CSRF-Token`.

| Request | JSON |
| --- | --- |
| `POST /api/network/recovery` | `{}` |
| `POST /api/network/ap-password` | `{"password":"..."}` |
| `POST /api/wifi` | `{"ssid":"...","password":"..."}` |
| `POST /api/acknowledge` | `{}` |

202 with `command_id` means the command was reserved, not that the connection
succeeded. Check the result using `GET /api/status`: `network_command`,
`last_trial`, `ssid`, `sta_ip`, `ap_active`, `ap_ssid`, `ap_remaining_ms`,
`ap_password_custom`. Passwords, rollback data and verifier hashes are not returned.

The request is reserved before the response and activated only after successful
delivery. The network state owner checks eligibility again. Wi-Fi callbacks only
copy events into a bounded queue. Each network change has a disconnect boundary
and a new association; an old IP and events from a previous attempt do not prove
the new network works. Queue loss invalidates a pending success.

Wi-Fi persistence stores the old value or its absence in an NVS rollback guard:
guard → candidate → remove guard → success. An unfinished guard takes priority
at boot and is restored idempotently. Corrupt or unavailable data is not replaced
with defaults. As with other NVS operations, a total storage failure cannot
guarantee that a new prohibition is written; inspect the state actually retained.

## Two-network test without turning off the router

1. Fully refresh the current HTTPS portal and sign in.
2. With the AP off, set your AP password and wait for confirmation.
3. Select **Open recovery AP (5 minutes)**. Connect the laptop/phone to
   `FingerGate-XXXX` using the new AP password, open `https://192.168.4.1/` and
   sign in with the existing administrator password.
4. For a negative test, enter a second network with a deliberately incorrect
   password. Expect failure, three red flashes, return to the AP pulse and
   restoration of the previous STA. The old settings must remain.
5. While the AP is active, enter the correct credentials for the second network.
   Expect yellow indication, then three green flashes and solid blue. Status must
   show the second SSID, new STA IP and `last_trial: success`.
6. Select **Finish setup and close AP**, connect the laptop/phone to the second
   network and open the new HTTPS IP or `finger-gate-XXXX.local`.
7. Power-cycle the board: it should connect to the second network without an AP.
   The administrator password, roles and fingerprint opening must remain.
8. Use the recovery AP to return to the original network in the same way.

Separately, open the recovery AP without changing anything: it disappears after
five minutes while STA and fingerprint opening continue. Turning off the home
router is not required for this test.

The host suite covers lifecycle transitions, NVS transaction failures/restart,
stale/same-SSID events, queue loss, HTTP command admission and JavaScript failure
display. The user performs the actual switch through the interface; credentials
do not need to be shared in chat.
