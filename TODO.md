# Future plans

## Automated OTA integration tests

The main OTA scenarios, including interrupted uploads and rollback, have been
tested on a test board and in host tests with substituted platform dependencies:

- [x] Test `Provisioning` interaction with the network state machine during OTA:
  blocking network transitions and AP closure, processing deferred events and
  reconnecting after interruption.
- [x] Test OTA hold contention: network commands, acquisition timeout and
  cancellation, and preservation of the remaining AP lifetime.
- [x] Test HTTP upload with substituted connection and flash: cleanup after
  errors, hold release order and retaining the hold until reboot after selection.
- [x] Test missing and expired sessions, an invalid CSRF token and cross-site
  request rejection through the OTA handlers.

## Reusable components

- [x] Extract the common event journal and event catalog into the submodule;
  Finger Gate-specific events remain in this repository.
- [x] Extract the time service and SNTP synchronization into the shared submodule.
- [x] Extract OTA, network configuration and authentication components for other
  ESP32 projects.
- [x] Extract persistent storage, TLS and the shared web layer; test an ESP32-C3
  example with settings recovery and OTA.
