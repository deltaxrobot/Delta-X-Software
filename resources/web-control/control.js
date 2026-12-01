"use strict";
(() => {
  const $ = (id) => document.getElementById(id);
  const client = Array.from(crypto.getRandomValues(new Uint8Array(16)), (b) =>
    b.toString(16).padStart(2, "0"),
  )
    .join("")
    .replace(/(.{8})(.{4})(.{4})(.{4})(.{12})/, "$1-$2-$3-$4-$5");
  let sequence = 0,
    token = "",
    online = false,
    state = null,
    lastState = 0,
    busy = false,
    polling = false,
    selectedRobot = 0,
    page = "jog";
  const selectedPrograms = new Map(),
    inputValues = new Map();
  let robotSignature = "",
    ioSignature = "",
    programSignature = "";
  const storageKey = `deltaAccess:${location.host}`;
  try {
    token =
      new URLSearchParams(location.hash.slice(1)).get("access") ||
      sessionStorage.getItem(storageKey) ||
      "";
    if (token) sessionStorage.setItem(storageKey, token);
  } catch (_) {}
  if (location.hash) history.replaceState(null, "", location.pathname);
  const message = (text, error = false) => {
    if ($("message").textContent !== text) $("message").textContent = text;
    $("message").classList.toggle("error", error);
    if (!token && error) {
      $("pairMessage").textContent = text;
      $("pairMessage").hidden = false;
    }
  };
  function robot() {
    return state?.robots?.find((r) => r.id === selectedRobot);
  }
  function setOnline(value) {
    if (value && !online) message("");
    online = value;
    const status = value ? "Connected" : "Offline";
    if ($("connection").textContent !== status)
      $("connection").textContent = status;
    $("connection").classList.toggle("online", value);
    if (!value) $("armed").checked = false;
    $("pair").hidden = !!token;
    document.body.toggleAttribute("data-unpaired", !token);
    if (token) $("pairMessage").hidden = true;
    controls();
  }
  function controls() {
    const r = robot(),
      fresh = online && Date.now() - lastState < 1800 && !document.hidden;
    if (
      !fresh ||
      state?.state !== "Ready" ||
      !r?.connected ||
      state?.recoveryRequired ||
      state?.runningPrograms
    )
      $("armed").checked = false;
    const manual =
      fresh &&
      state?.state === "Ready" &&
      r?.connected &&
      !r.busy &&
      !state?.manualBusy &&
      !state?.runningPrograms &&
      !busy &&
      !state?.recoveryRequired;
    $("position").classList.toggle("offline", !fresh);
    $("armed").disabled = !manual;
    document
      .querySelectorAll("[data-axis], .output, [data-input]")
      .forEach((b) => {
        b.disabled = !manual || !$("armed").checked;
      });
    $("refresh").disabled = !manual;
    $("home").disabled = !manual || !$("armed").checked;
    $("robot").disabled = !state?.robots?.length || busy || state?.manualBusy;
    $("start").disabled =
      !fresh ||
      busy ||
      state?.manualBusy ||
      state?.state !== "Ready" ||
      !!state?.runningPrograms ||
      !!state?.recoveryRequired ||
      !selectedPrograms.size ||
      !state?.programsSaved;
    const recovery = !!state?.recoveryRequired,
      stopped = ["Paused", "Faulted"].includes(state?.state),
      settling = !!state?.stopSettling || (recovery && state?.queueDepth > 0),
      clearing = state?.state === "Recovering" && !recovery;
    const nextAction = settling
      ? "Waiting for the cell to finish stopping…"
      : recovery
        ? "On the desktop, choose Operate → Review recovery."
        : clearing
          ? "Getting ready…"
          : stopped
            ? "Check the cell before clearing the stop."
            : "";
    $("stopGuide").hidden = !fresh || (!stopped && !recovery && !clearing);
    if ($("stopNextAction").textContent !== nextAction)
      $("stopNextAction").textContent = nextAction;
    const clearLabel = state?.state === "Faulted" ? "Clear fault" : "Clear stop";
    if ($("acknowledge").textContent !== clearLabel)
      $("acknowledge").textContent = clearLabel;
    $("acknowledge").hidden = !stopped || recovery || settling;
    $("acknowledge").disabled = !fresh || busy || recovery || !stopped || settling;
    ["stop", "confirmStop", "helpStop"].forEach((id) => {
      $(id).disabled = !token || navigator.onLine === false;
    });
  }
  function render(next, fresh = true) {
    state = next;
    if (fresh) {
      lastState = Date.now();
      setOnline(true);
    }
    $("cellName").textContent = state.name || "Cell";
    $("cellName").title = state.name || state.scope || "";
    $("cellState").textContent = state.recoveryRequired
      ? "Recovery needed"
      : {
          AutoRunning: "Running",
          Paused: "Stopped",
          Faulted: "Needs attention",
        }[state.state] || state.state;
    $("cellState").dataset.tone =
      state.recoveryRequired || state.state === "Faulted" || state.state === "Paused"
        ? "attention"
        : ["Ready", "AutoRunning"].includes(state.state)
          ? "good"
          : "";
    $("cellDetail").textContent = state.simulation
      ? "Simulation"
      : `${state.connectedDevices || 0} devices`;
    const signature = JSON.stringify(state.robots?.map((r) => [r.id, r.name]));
    if (signature !== robotSignature) {
      robotSignature = signature;
      $("robot").replaceChildren();
      (state.robots || []).forEach((r) => {
        const option = document.createElement("option");
        option.value = r.id;
        option.textContent = r.name;
        $("robot").append(option);
      });
      if (!state.robots?.length) $("robot").add(new Option("No robots", ""));
      if (!state.robots?.some((r) => r.id === selectedRobot))
        selectedRobot = state.robots?.[0]?.id ?? 0;
      if (state.robots?.length) $("robot").value = selectedRobot;
    }
    const r = robot(),
      axes = "XYZWUV".slice(0, r?.axes || 3);
    document.body.dataset.axes = String(axes.length);
    $("stepUnit").textContent = axes.length > 3 ? "mm / °" : "mm";
    const coordinates = $("position");
    if (coordinates.dataset.axes !== axes) {
      coordinates.dataset.axes = axes;
      coordinates.replaceChildren();
      for (const axis of axes) {
        const box = document.createElement("div");
        box.className = "coordinate";
        const label = document.createElement("span");
        label.textContent = axis;
        const unit = document.createElement("small");
        unit.textContent = "XYZ".includes(axis) ? "mm" : "°";
        label.append(unit);
        box.title =
          "Last reported position. Refresh reads the robot; every jog reads a fresh position before moving.";
        box.append(label, document.createElement("strong"));
        coordinates.append(box);
      }
    }
    [...axes].forEach((axis, index) => {
      const box = coordinates.children[index],
        value = box.querySelector("strong");
      box.classList.toggle(
        "stale",
        !Number.isFinite(r?.positionAgeMs) ||
          r.positionAgeMs < 0 ||
          r.positionAgeMs > 1500,
      );
      const text = Number.isFinite(r?.position?.[axis])
        ? r.position[axis].toFixed(2)
        : "—";
      if (value.textContent !== text) value.textContent = text;
    });
    const nextIO = JSON.stringify([
      r?.id,
      r?.axes,
      r?.outputs,
      r?.inputs,
      r?.outputState,
    ]);
    if (nextIO !== ioSignature) {
      ioSignature = nextIO;
      $("joints").replaceChildren();
      $("joints").hidden = axes.length === 3;
      for (const axis of axes.slice(3))
        for (const dir of [-1, 1]) {
          const b = document.createElement("button");
          b.className = "jog";
          b.dataset.axis = axis;
          b.dataset.dir = dir;
          b.textContent = axis + (dir > 0 ? "+" : "−");
          b.title = `${axis} joint, one step in degrees`;
          b.addEventListener("click", jog);
          $("joints").append(b);
        }
      $("outputs").replaceChildren();
      for (let channel = 0; channel < (r?.outputs || 0); ++channel) {
        const value = r.outputState?.[`D${channel}`];
        const b = document.createElement("button");
        b.className = `output${value === true ? " on" : ""}`;
        b.title =
          "Last acknowledged command, without physical output readback.";
        const name = document.createElement("span");
        name.textContent = `D${channel}`;
        const status = document.createElement("small");
        status.textContent =
          value === true ? "On" : value === false ? "Off" : "Unknown";
        b.append(name, status);
        b.addEventListener("click", async () => {
          if (!manualAllowed()) return;
          const target = selectedRobot;
          if (
            value === undefined &&
            !(await confirm(
              `D${channel}`,
              "Output state is unknown. Switch it on?",
              "Switch on",
            ))
          )
            return;
          if (target === selectedRobot)
            send("output", { robot: target, channel, value: value !== true });
        });
        $("outputs").append(b);
      }
      if (!r?.outputs)
        empty(
          $("outputs"),
          "Configure a supported I/O model in desktop Setup.",
        );
      $("inputs").replaceChildren();
      for (let channel = 0; channel < (r?.inputs || 0); ++channel) {
        const row = document.createElement("div");
        row.className = "input-row";
        const name = document.createElement("span");
        name.textContent = `I${channel}`;
        const value = document.createElement("span");
        value.id = `inputValue${channel}`;
        value.textContent =
          inputValues.get(`${selectedRobot}:${channel}`) || "—";
        const button = document.createElement("button");
        button.textContent = "Read";
        button.dataset.input = channel;
        button.addEventListener("click", async () => {
          const result = await send("input", { robot: selectedRobot, channel });
          if (result?.ok) {
            const text = result.inputResponse || "No value";
            inputValues.set(`${selectedRobot}:${channel}`, text);
            $(`inputValue${channel}`).textContent = text;
          }
        });
        row.append(name, value, button);
        $("inputs").append(row);
      }
      if (!r?.inputs)
        empty($("inputs"), "Configure a supported I/O model in desktop Setup.");
    }
    const programs = state.programs || [],
      nextPrograms = JSON.stringify(programs);
    if (nextPrograms !== programSignature) {
      programSignature = nextPrograms;
      $("programList").replaceChildren();
      for (const [index, name] of selectedPrograms)
        if (
          !programs.some(
            (p) => p.index === index && p.name === name && !p.empty,
          )
        )
          selectedPrograms.delete(index);
      programs.forEach((p) => {
        const row = document.createElement("label");
        row.className = "program-item";
        const check = document.createElement("input");
        check.type = "checkbox";
        check.checked = selectedPrograms.has(p.index);
        check.disabled = p.empty || p.busy;
        check.setAttribute("aria-label", p.name);
        check.addEventListener("change", () => {
          if (check.checked) selectedPrograms.set(p.index, p.name);
          else selectedPrograms.delete(p.index);
          controls();
        });
        const text = document.createElement("div"),
          name = document.createElement("strong"),
          status = document.createElement("small");
        name.textContent = p.name;
        name.title = p.name;
        status.textContent = p.empty ? "Empty" : p.state;
        text.append(name, status);
        row.append(check, text);
        $("programList").append(row);
      });
      if (!programs.length)
        empty(
          $("programList"),
          "Create and save programs on the desktop first.",
        );
    }
    $("programCount").textContent = state.programsSaved
      ? `${state.runningPrograms || 0} running`
      : "Save on desktop";
    $("cameraStatus").textContent = `${state.readyCameras || 0} cameras ready`;
    if (state.fault) message(state.fault, true);
    controls();
  }
  function empty(container, text) {
    const p = document.createElement("p");
    p.className = "empty";
    p.textContent = text;
    container.append(p);
  }
  async function request(path, options = {}, timeout = 4000) {
    const accessAtStart = token;
    const controller = new AbortController(),
      timer = setTimeout(() => controller.abort(), timeout);
    try {
      const response = await fetch(path, {
        ...options,
        cache: "no-store",
        credentials: "omit",
        signal: controller.signal,
        headers: {
          Authorization: `Bearer ${token}`,
          ...(options.headers || {}),
        },
      });
      const result = await response.json();
      if (accessAtStart !== token)
        throw new Error("Access changed. Check the cell before repeating.");
      if (response.status === 401) {
        token = "";
        try {
          sessionStorage.removeItem(storageKey);
        } catch (_) {}
        setOnline(false);
      }
      if (!response.ok)
        throw new Error(result.message || `HTTP ${response.status}`);
      return result;
    } finally {
      clearTimeout(timer);
    }
  }
  async function poll() {
    if (polling || !token || document.hidden) return;
    polling = true;
    try {
      render(await request("/api/state"));
    } catch (error) {
      setOnline(false);
      $("cellState").textContent = "Offline";
      $("cellState").dataset.tone = "";
      $("cellDetail").textContent = "Desktop unavailable";
      message(
        error.name === "AbortError"
          ? "Desktop is not responding. Check the connection."
          : error instanceof TypeError
            ? "Connection lost. Check desktop and Wi-Fi."
            : error.message,
        true,
      );
    } finally {
      polling = false;
    }
  }
  function manualAllowed() {
    controls();
    return (
      online &&
      !busy &&
      !document.hidden &&
      Date.now() - lastState < 1800 &&
      $("armed").checked &&
      !state?.manualBusy &&
      !robot()?.busy &&
      robot()?.connected &&
      state?.state === "Ready"
    );
  }
  async function send(action, args = {}) {
    if (
      action !== "stop" &&
      (busy || !online || document.hidden || Date.now() - lastState >= 1800)
    )
      return;
    if (["jog", "home", "output", "input"].includes(action) && !manualAllowed())
      return;
    const regular = action !== "stop";
    if (regular) busy = true;
    controls();
    message(action === "home" ? "Homing…" : "Waiting for response…");
    try {
      const result = await request(
        "/api/action",
        {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({
            client,
            sequence: ++sequence,
            action,
            ...args,
          }),
        },
        action === "home" ? 65000 : 15000,
      );
      if (result.state) render(result.state);
      message(result.message || "Done", !result.ok);
      return result;
    } catch (error) {
      $("armed").checked = false;
      if (error.name === "AbortError" || error instanceof TypeError) {
        setOnline(false);
        message("Outcome unknown. Check the cell before repeating.", true);
      } else message(error.message, true);
    } finally {
      if (regular) busy = false;
      controls();
    }
  }
  function jog(event) {
    if (!manualAllowed()) return;
    const feed = Number($("feed").value),
      step = Number($("step").querySelector("input:checked").value);
    if (!Number.isFinite(feed) || feed < 1 || feed > 200) {
      message("Set speed from 1 to 200 mm/s.", true);
      $("feed").focus();
      return;
    }
    const button = event.currentTarget;
    send("jog", {
      robot: selectedRobot,
      axis: button.dataset.axis,
      delta: step * Number(button.dataset.dir),
      feed,
    });
  }
  function confirm(title, text, action, check = false) {
    return new Promise((resolve) => {
      $("confirmTitle").textContent = title;
      $("confirmText").textContent = text;
      $("confirmAction").textContent = action;
      $("checkRow").hidden = !check;
      $("confirmCheck").checked = false;
      $("confirmAction").disabled = check;
      $("confirmCheck").onchange = () => {
        $("confirmAction").disabled = check && !$("confirmCheck").checked;
      };
      const dialog = $("confirm");
      dialog.returnValue = "";
      dialog.addEventListener(
        "close",
        () => resolve(dialog.returnValue === "accept"),
        { once: true },
      );
      dialog.showModal();
    });
  }
  document
    .querySelectorAll("[data-axis]")
    .forEach((button) => button.addEventListener("click", jog));
  document.querySelectorAll("[data-tab]").forEach((button) =>
    button.addEventListener("click", () => {
      page = button.dataset.tab;
      if (page === "programs") {
        $("armed").checked = false;
        controls();
      }
      document.body.dataset.page = page;
      document
        .querySelectorAll("[data-tab]")
        .forEach((b) => b.setAttribute("aria-pressed", String(b === button)));
      document.querySelectorAll(".page").forEach((p) => {
        p.hidden = p.id !== page;
      });
    }),
  );
  $("robot").addEventListener("change", () => {
    selectedRobot = Number($("robot").value);
    $("armed").checked = false;
    ioSignature = "";
    if (state) render(state, false);
    message(robot()?.connected ? "" : "Connect this robot on the desktop.");
  });
  $("armed").addEventListener("change", controls);
  $("step").addEventListener("change", (event) => {
    $("stepReadout").textContent = `${event.target.value} mm`;
  });
  $("refresh").addEventListener("click", () =>
    send("refresh", { robot: selectedRobot }),
  );
  $("home").addEventListener("click", async () => {
    const target = selectedRobot;
    if (
      manualAllowed() &&
      (await confirm(
        "Home robot?",
        "Check the robot has a clear homing path.",
        "Home",
      )) &&
      target === selectedRobot
    )
      send("home", { robot: target, confirmed: true });
  });
  $("start").addEventListener("click", async () => {
    const job = {
      programs: [...selectedPrograms.keys()],
      names: [...selectedPrograms.values()],
      revision: state?.programRevision,
    };
    if (await confirm("Start job?", job.names.join("\n"), "Start"))
      send("start", job);
  });
  $("acknowledge").addEventListener("click", async () => {
    const stoppedState = state?.state, fault = state?.fault;
    const action = $("acknowledge").textContent;
    if (!(await confirm(
      `${action}?`,
      "The next run starts from the beginning.",
      action,
      true,
    ))) return;
    if (state?.state !== stoppedState || state?.fault !== fault || state?.recoveryRequired) {
      message("The cell state changed. Check its current status.", true);
    } else {
      send("acknowledge", { confirmed: true });
    }
  });
  $("confirmStop").addEventListener("click", () => {
    $("confirm").close("cancel");
    $("armed").checked = false;
    send("stop");
  });
  $("helpStop").addEventListener("click", () => {
    $("helpDialog").close();
    $("armed").checked = false;
    send("stop");
  });
  $("stop").addEventListener("click", () => {
    $("armed").checked = false;
    send("stop");
  });
  $("connect").addEventListener("click", () => {
    try {
      const link = new URL($("accessLink").value);
      const value = new URLSearchParams(link.hash.slice(1)).get("access");
      if (
        link.origin !== location.origin ||
        !/^[a-f0-9]{64}$/.test(value || "")
      )
        throw new Error("Use the access link for this computer and cell.");
      token = value;
      try {
        sessionStorage.setItem(storageKey, token);
      } catch (_) {}
      $("accessLink").value = "";
      setOnline(false);
      poll();
    } catch (error) {
      message(error.message, true);
    }
  });
  function help(topic = "general") {
    const content = {
      general: [
        "Phone control",
        "Open Web Control on the desktop and scan its QR code on the same Wi-Fi.",
        "Enable control before jogging or changing I/O. One tap moves one step; holding a button does not repeat. XYZ use mm; W/U/V are individual joint angles in degrees.",
        "Refresh reads the robot position. After a stop, use Clear stop above Stop cell. If recovery is required, open Review recovery in desktop Operate.",
        "Stop cell is a controlled software stop. Use the machine’s hardware emergency stop when needed. Closing the page or losing Wi-Fi does not stop a running job.",
      ],
      output: [
        "Outputs",
        "On / Off is the last acknowledged output command. It is not a measured physical signal. Unknown means no confirmed command is available.",
        "Changing outputs is immediate after acknowledgement. Confirm tool and product state before releasing a held part.",
      ],
      input: [
        "Inputs",
        "Read requests the actual input response from the selected robot. Values remain the last read result until you read again. No waiting mode or synthetic values are applied.",
      ],
    };
    const [title, ...paragraphs] = content[topic];
    $("helpTitle").textContent = title;
    $("helpText").replaceChildren();
    paragraphs.forEach((text) => {
      const p = document.createElement("p");
      p.textContent = text;
      $("helpText").append(p);
    });
    $("helpDialog").showModal();
  }
  $("help").addEventListener("click", () => help());
  document
    .querySelectorAll("[data-info]")
    .forEach((b) => b.addEventListener("click", () => help(b.dataset.info)));
  $("helpClose").addEventListener("click", () => $("helpDialog").close());
  document.addEventListener("visibilitychange", () => {
    $("armed").checked = false;
    controls();
    if (!document.hidden) poll();
  });
  window.addEventListener("pagehide", () => {
    $("armed").checked = false;
    controls();
  });
  window.addEventListener("hashchange", () => {
    const access = new URLSearchParams(location.hash.slice(1)).get("access");
    if (!/^[a-f0-9]{64}$/.test(access || "")) return;
    token = access;
    try {
      sessionStorage.setItem(storageKey, token);
    } catch (_) {}
    history.replaceState(null, "", location.pathname);
    setOnline(false);
    poll();
  });
  window.addEventListener("offline", () => {
    setOnline(false);
    message("Connection lost. Check the cell.", true);
  });
  // Reserve the actual footer height, including wrapped errors and safe areas.
  const footer = document.querySelector("footer");
  const fitFooter = () =>
    document.documentElement.style.setProperty(
      "--footer-height",
      `${Math.ceil(footer.getBoundingClientRect().height)}px`,
    );
  if (typeof ResizeObserver !== "undefined")
    new ResizeObserver(fitFooter).observe(footer);
  window.addEventListener("resize", fitFooter);
  fitFooter();
  setOnline(false);
  $("pair").hidden = !!token;
  poll();
  setInterval(() => {
    controls();
    poll();
  }, 600);
})();
