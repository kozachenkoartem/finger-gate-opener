globalThis.deviceEventSource = (event) =>
  ({
    0: "Fingerprint",
    1: "Administrator",
    2: "Atlas hub",
    3: "Device",
    4: "Gate contact",
  })[event.source] || "";
globalThis.deviceEventLabel = (event) => {
  const result = Number(event.result);
  switch (Number(event.event_code)) {
    case 0x8001:
      return result === 0 ? "Fingerprint recognized" : "Fingerprint rejected";
    case 0x8002:
      return result === 0
        ? "Fingerprint enrolled"
        : "Fingerprint enrollment incomplete";
    case 0x8003:
      return result === 2 ? "User changed" : "User change failed";
    case 0x8004:
      return result === 2
        ? "Gate command accepted"
        : result === 0
          ? "Gate pulse completed"
          : "Gate command rejected";
    case 0x8005:
      return result === 5
        ? "Gate opened"
        : result === 6
          ? "Gate closed"
          : "Gate contact event";
    case 0x8006:
      return result === 2
        ? "Gate pulse setting saved"
        : "Gate pulse setting failed";
    default:
      return "";
  }
};
globalThis.deviceExtension = (root, call, show) => {
  root.innerHTML =
    '<h2>Fingerprints</h2><p>New fingerprints are Users. Assign Master explicitly (at most two).</p><form id="fgEnroll"><label>Name <input name="name" maxlength="64" autocomplete="off"></label><button id="fgEnrollStart">Add fingerprint</button></form><pre id="fgEnrollment" role="status"></pre><button id="fgCancel" hidden>Cancel enrollment</button><button id="fgRefresh">Refresh fingerprints</button><p id="fgAccess"></p><p id="fgQuarantine"></p><div id="fgUsers"></div><h2>Gate contact</h2><p id="fgDoorStatus"></p><button id="fgDoorRefresh">Refresh contact status</button><form id="fgDoor"><label><input name="enabled" type="checkbox"> Enable contact sensor</label><label>Contact type<select name="contact"><option value="nc">NC</option><option value="no">NO</option></select></label><button>Save contact settings</button></form><h2>Gate pulse</h2><p id="fgPulseStatus"></p><form id="fgPulse"><label>Pulse duration, milliseconds<input name="milliseconds" type="number" min="50" max="1000" step="1" required></label><button>Save pulse duration</button></form><h2>Audit journal</h2><button id="fgAuditClear">Clear journal</button><h2>Atlas hub token</h2><p>A new token is displayed once.</p><input id="fgHubToken" readonly aria-label="New Atlas token"><button id="fgHubCreate">Create token</button><button id="fgHubRotate">Rotate token</button><button id="fgHubRevoke">Revoke token</button>';
  const byId = (id) => document.getElementById(id);
  const api = (path, data) =>
    call("/api/" + path, data === undefined ? "GET" : "POST", data);
  let stopped = false,
    fingerTimer = 0,
    doorTimer = 0,
    enrollmentId = 0,
    commandPending = false,
    usersKey = "",
    doorDirty = false,
    pendingDoor = 0,
    pendingBoot = 0;
  const instruction = {
    remove_finger: "Remove your finger completely.",
    place_finger: "Place the same finger on the sensor.",
    capture: "Hold still: capturing image.",
    convert: "Processing scan.",
    duplicate_check: "Checking for an existing fingerprint.",
    create_model: "Creating fingerprint model.",
    stage: "Preparing persistent record.",
    store: "Saving sensor template.",
    verify_index: "Verifying sensor storage.",
    verify_search: "Verifying stored fingerprint.",
    commit: "Saving user metadata.",
    rollback: "Rolling back failed enrollment.",
    rollback_index: "Verifying rollback.",
    discard: "Cleaning incomplete metadata.",
    success: "Fingerprint saved. Remove your finger before testing access.",
    cancelled: "Enrollment cancelled.",
    failed: "Enrollment failed.",
    idle: "Ready to recognize registered fingerprints.",
    initializing: "Initializing sensor.",
  };
  function renderFingerprints(value) {
    if (stopped) return;
    const enrollment = value.enrollment || {};
    enrollmentId = enrollment.id || 0;
    byId("fgEnrollment").textContent =
      (value.ready ? "" : "Sensor unavailable. ") +
      (instruction[enrollment.state] || enrollment.state || "Initializing") +
      (enrollment.active
        ? "\nScan " + enrollment.scan + " / 4; total deadline 120 seconds."
        : "") +
      "\nResult: " +
      (enrollment.message || "");
    byId("fgEnrollStart").disabled =
      !value.ready || enrollment.active || commandPending;
    byId("fgCancel").hidden = !enrollment.active;
    byId("fgAccess").textContent =
      "Last access: " +
      (value.last_access || "none") +
      "; slot " +
      (value.last_match_slot ?? "—");
    byId("fgQuarantine").textContent = value.quarantined?.length
      ? "Denied/quarantined slots: " + value.quarantined.join(", ")
      : "";
    byId("fgPulseStatus").textContent =
      "Configured pulse: " + (value.gate_pulse_ms || 150) + " ms.";
    const pulse = byId("fgPulse").elements.milliseconds;
    if (document.activeElement !== pulse)
      pulse.value = value.gate_pulse_ms || 150;
    const key = JSON.stringify([
      value.users,
      value.quarantined,
      !!enrollment.active,
      commandPending,
    ]);
    const editing =
      byId("fgUsers").contains(document.activeElement) &&
      document.activeElement?.tagName === "INPUT";
    if (key === usersKey || editing) return;
    usersKey = key;
    byId("fgUsers").replaceChildren();
    for (const user of value.users || []) {
      const row = document.createElement("section"),
        title = document.createElement("strong");
      title.textContent =
        "Slot " +
        user.slot +
        " — " +
        user.name +
        " — " +
        user.role +
        (user.active ? "" : " (inactive)");
      row.append(title);
      const name = document.createElement("input");
      name.value = user.name;
      name.maxLength = 64;
      name.setAttribute("aria-label", "Fingerprint name for slot " + user.slot);
      row.append(name);
      const action = (label, route, data) => {
        const button = document.createElement("button");
        button.textContent = label;
        button.disabled =
          !!enrollment.active ||
          commandPending ||
          (value.quarantined || []).includes(user.slot);
        button.onclick = () =>
          run(async () => {
            if (
              route === "users/delete" &&
              !confirm("Delete fingerprint " + user.name + " from the sensor?")
            )
              return;
            await fingerprintCommand(route, data());
          });
        row.append(button);
      };
      action("Rename", "users/rename", () => ({
        slot: String(user.slot),
        name: name.value,
      }));
      action(
        user.role === "Master" ? "Set User" : "Set Master",
        "users/role",
        () => ({
          slot: String(user.slot),
          role: user.role === "Master" ? "User" : "Master",
        }),
      );
      action("Delete", "users/delete", () => ({ slot: String(user.slot) }));
      byId("fgUsers").append(row);
    }
  }
  async function run(action) {
    try {
      return await action();
    } catch (error) {
      if (!stopped) show(error.message);
    }
  }
  async function refreshFingerprints() {
    clearTimeout(fingerTimer);
    const value = await api("fingerprints");
    if (stopped) return value;
    renderFingerprints(value);
    if (value.enrollment?.active)
      fingerTimer = setTimeout(() => run(refreshFingerprints), 750);
    return value;
  }
  async function fingerprintCommand(route, data) {
    if (commandPending) throw Error("Wait for the current command.");
    commandPending = true;
    try {
      const queued = await api(route, data);
      show("Command queued. Waiting for sensor task…");
      for (let attempt = 0; attempt < 30 && !stopped; attempt++) {
        await new Promise((resolve) => setTimeout(resolve, 300));
        if (stopped) return;
        const snapshot = await refreshFingerprints();
        const result = (snapshot.commands || []).find(
          (item) => item.id === queued.command_id,
        );
        if (result) {
          if (result.result !== "ok")
            throw Error("Fingerprint command: " + result.result);
          show(
            route === "enrollment/start"
              ? "Enrollment started. Follow the scan instructions."
              : "Command completed.",
          );
          return;
        }
      }
      if (!stopped)
        throw Error(
          "Command outcome unavailable; refresh status before retrying.",
        );
    } finally {
      commandPending = false;
      if (!stopped) await refreshFingerprints();
    }
  }
  async function refreshDoor() {
    clearTimeout(doorTimer);
    const state = await api("status");
    if (stopped) return;
    const door = state.door || {},
      receipt = (door.command_receipts || []).find(
        (item) => item.id === pendingDoor,
      );
    if (pendingDoor && pendingBoot !== door.command_boot_id) {
      pendingDoor = 0;
      pendingBoot = 0;
      show(
        "Contact setting outcome unknown after restart. Refresh before retrying.",
      );
    } else if (pendingDoor && receipt) {
      pendingDoor = 0;
      pendingBoot = 0;
      doorDirty = false;
      show(
        receipt.result === "ok"
          ? "Contact settings applied."
          : "Contact settings failed: " + receipt.result,
      );
    } else if (pendingDoor && door.oldest_retained_command_id > pendingDoor) {
      pendingDoor = 0;
      pendingBoot = 0;
      show("Contact setting outcome expired. Refresh before retrying.");
    }
    byId("fgDoorStatus").textContent =
      "Gate: " +
      (door.state || "unknown") +
      "; sensor " +
      (door.ready ? "ready" : "unavailable") +
      "; storage " +
      (door.storage_failure ? "failed" : "available") +
      "; contact " +
      (door.contact || "nc") +
      "; events not saved: " +
      (door.event_failures || 0);
    if (!doorDirty) {
      byId("fgDoor").elements.enabled.checked = !!door.enabled;
      byId("fgDoor").elements.contact.value = door.contact || "nc";
    }
    if (pendingDoor) doorTimer = setTimeout(() => run(refreshDoor), 1000);
  }
  byId("fgEnroll").onsubmit = (event) => {
    event.preventDefault();
    return run(() =>
      fingerprintCommand(
        "enrollment/start",
        Object.fromEntries(new FormData(event.target)),
      ),
    );
  };
  byId("fgPulse").onsubmit = (event) => {
    event.preventDefault();
    return run(() =>
      fingerprintCommand(
        "gate-pulse",
        Object.fromEntries(new FormData(event.target)),
      ),
    );
  };
  byId("fgCancel").onclick = () =>
    run(() =>
      fingerprintCommand("enrollment/cancel", {
        operation_id: String(enrollmentId),
      }),
    );
  byId("fgRefresh").onclick = () => run(refreshFingerprints);
  byId("fgDoorRefresh").onclick = () => run(refreshDoor);
  byId("fgDoor").oninput = () => {
    doorDirty = true;
  };
  byId("fgDoor").onsubmit = (event) => {
    event.preventDefault();
    return run(async () => {
      const queued = await api("door-sensor", {
        enabled: event.target.elements.enabled.checked ? "true" : "false",
        contact: event.target.elements.contact.value,
      });
      pendingDoor = queued.command_id;
      pendingBoot = queued.command_boot_id;
      doorDirty = true;
      show("Contact settings queued.");
      await refreshDoor();
    });
  };
  const issueToken = () =>
    run(async () => {
      const data = await api("hub/token", {});
      if (!stopped) {
        byId("fgHubToken").value = data.token;
        show("New Atlas token shown once.");
      }
    });
  byId("fgHubCreate").onclick = issueToken;
  byId("fgHubRotate").onclick = issueToken;
  byId("fgHubRevoke").onclick = () =>
    run(async () => {
      await call("/api/hub/token", "DELETE");
      if (!stopped) byId("fgHubToken").value = "";
      show("Atlas token revoked.");
    });
  byId("fgAuditClear").onclick = () =>
    run(async () => {
      await api("audit/clear", {});
      show("Audit journal cleared.");
    });
  run(refreshFingerprints);
  run(refreshDoor);
  return () => {
    stopped = true;
    clearTimeout(fingerTimer);
    clearTimeout(doorTimer);
    const token = byId("fgHubToken");
    if (token) token.value = "";
  };
};
