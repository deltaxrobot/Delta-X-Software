import { FeederPhysics, shapes, stepSeconds, trayCapacity } from "./feeder-physics.mjs";
import { FeederView } from "./feeder-view.mjs";

export function mountFeeder(root, { openRobot } = {}) {
  const tray = root.querySelector("#tray");
  const canvas = root.querySelector("#scene");
  const partLayer = root.querySelector("#parts");
  const shakeButton = root.querySelector("#shake");
  const intensity = root.querySelector("#intensity");
  const pauseButton = root.querySelector("#pause");
  const partType = root.querySelector("#part-type");
  const addButton = root.querySelector("#add-parts");
  const emptyButton = root.querySelector("#empty-tray");
  const cameraButton = root.querySelector("#camera");
  const focusButton = root.querySelector("#focus-mode");
  const feeder = root.querySelector(".feeder");
  const shakeCaption = shakeButton.querySelector(".caption");
  const addCaption = addButton.querySelector(".caption");
  const status = root.querySelector("#status");
  const onTray = root.querySelector("#on-tray");
  const pickedCount = root.querySelector("#picked");
  const missedCount = root.querySelector("#missed");
  const reducedMotion = matchMedia("(prefers-reduced-motion: reduce)");
  const orientation = matchMedia("(orientation: landscape)");

  const phoneLandscape = matchMedia("(orientation: landscape) and (max-height: 35rem)");
  const phonePortrait = matchMedia("(orientation: portrait) and (max-width: 46rem)");
  const dock = root.querySelector(".tray-dock");
  const drawer = root.querySelector("#control-drawer");
  const drawerToggle = root.querySelector("#toggle-controls");
  const scrim = root.querySelector(".drawer-scrim");
  const done = root.querySelector("#close-controls");
  const returnRobot = root.querySelector("#return-robot");
  const drawerActions = root.querySelector(".drawer-actions");
  // Move the actual controls so selected values, handlers and disabled states stay in sync.
  const placements = [
    [addButton, dock, drawerToggle], [shakeButton, dock, drawerToggle],
    [root.querySelector(".controls"), drawer, drawerActions],
    [pauseButton, drawerActions], [cameraButton, drawerActions],
    [root.querySelector(".readout"), drawer, returnRobot],
  ].map(([element, parent, before]) => {
    const home = document.createComment(element.className || element.id);
    element.before(home);
    return { element, parent, before, home };
  });

  function showDrawer(open, restoreFocus = false) {
    drawer.hidden = !open;
    scrim.hidden = !open;
    tray.inert = open;
    drawerToggle.setAttribute("aria-expanded", String(open));
    if (open) done.focus({preventScroll: true});
    else if (restoreFocus) drawerToggle.focus({preventScroll: true});
  }

  function layoutTray() {
    const compact = phoneLandscape.matches;
    showDrawer(false);
    feeder.classList.toggle("landscape-tray", compact);
    feeder.classList.toggle("phone-actions", phonePortrait.matches);
    root.host?.toggleAttribute("data-landscape-tray", compact);
    view.closeFit = compact;
    for (const { element, parent, before, home } of placements) {
      if (compact || (parent === dock && (phonePortrait.matches || feeder.classList.contains("tray-only")))) parent.insertBefore(element, before || null);
      else home.after(element);
    }
    view.resize();
    renderPositions();
  }

  drawerToggle.addEventListener("click", () => showDrawer(drawer.hidden, !drawer.hidden));
  done.addEventListener("click", () => showDrawer(false, true));
  scrim.addEventListener("click", () => showDrawer(false, true));
  if (openRobot) {
    returnRobot.hidden = false;
    returnRobot.addEventListener("click", () => {
      showDrawer(false);
      openRobot();
    });
  }
  phoneLandscape.addEventListener("change", layoutTray);
  phonePortrait.addEventListener("change", layoutTray);

  const physics = new FeederPhysics();
  const view = new FeederView(canvas);
  const nodes = new Map();
  let phase = "empty";
  let resumePhase = "empty";
  let frame = 0;
  let lastFrameTime;
  let remainingTime = 0;
  let contact = null;
  const exposed = new Map();
  let focusAfterPick = false;
  let picked = 0;
  let missed = 0;

  function setStatus(message, result = "") {
    status.textContent = message;
    status.dataset.result = result;
  }

  function updateControls() {
    const { parts } = physics;
    const ready = phase === "ready";
    const busy = phase === "shaking" || phase === "settling" || contact !== null;
    const paused = phase === "paused";
    const full = parts.length >= trayCapacity;
    shakeButton.disabled = !parts.length || phase === "settling" || contact !== null || paused;
    shakeCaption.textContent = phase === "shaking" ? "Stop" : "Shake";
    intensity.disabled = !parts.length || busy || paused;
    partType.disabled = busy || paused;
    addButton.disabled = busy || paused || full;
    addCaption.textContent = full ? "Tray full" : "Add parts";
    emptyButton.disabled = !parts.length || busy || paused;
    onTray.textContent = parts.length;
    cameraButton.disabled = contact !== null;
    focusButton.disabled = contact !== null;
    feeder.dataset.phase = phase;
    pauseButton.disabled = phase === "empty";
    pauseButton.textContent = paused ? "Resume" : "Pause";
    for (const part of parts) {
      const node = nodes.get(part.id);
      node.tabIndex = ready && exposed.has(part) && contact === null ? 0 : -1;
    }
  }

  function appendParts(added) {
    for (const part of added) {
      const node = document.createElement("button");
      node.type = "button";
      node.className = "part";
      node.dataset.part = part.id;
      node.setAttribute("aria-label", shapes[part.kind].label);
      partLayer.append(node);
      nodes.set(part.id, node);
    }
  }

  function renderPositions() {
    view.draw(physics);
    for (const part of physics.parts) {
      const node = nodes.get(part.id);
      const point = view.project(exposed.get(part) || part.body.position);
      node.style.setProperty("--x", point.x + "px");
      node.style.setProperty("--y", point.y + "px");
    }
  }

  function updateExposedParts() {
    exposed.clear();
    for (const part of physics.parts) {
      const screen = view.project(part.body.position);
      const visible = physics.raycast(...view.ray(screen.x, screen.y));
      if (visible?.body === part.body) exposed.set(part, visible.hitPointWorld.clone());
    }
  }

  function addParts() {
    const added = physics.addParts(partType.querySelector("input:checked").value);
    if (!added.length) {
      setStatus("No room for more parts.");
      return;
    }
    exposed.clear();
    appendParts(added);
    phase = "settling";
    setStatus(added.length === 1 ? "Adding 1 part…" : "Adding " + added.length + " parts…");
    updateControls();
    renderPositions();
    beginFrames();
  }

  function emptyTray() {
    phase = "empty";
    exposed.clear();
    focusAfterPick = false;
    physics.reset();
    nodes.clear();
    partLayer.replaceChildren();
    renderPositions();
    setStatus("Tray emptied.");
    updateControls();
    addButton.focus();
  }

  function shake() {
    if (shakeButton.disabled) return;
    if (phase === "shaking") {
      physics.stop();
      syncPhysicsPhase();
      return;
    }
    physics.start(intensity.querySelector("input:checked").value);
    exposed.clear();
    syncPhysicsPhase();
    beginFrames();
  }

  function syncPhysicsPhase() {
    if (phase === physics.phase) return;
    phase = physics.phase;
    if (phase === "ready") {
      updateExposedParts();
      setStatus("Tap any part.");
    } else {
      setStatus(phase === "shaking" ? "Shaking…" : "Settling…");
    }
    updateControls();
    if (phase === "ready") {
      if (focusAfterPick && (root.activeElement == null || root.activeElement === document.body)) {
        const nextPart = exposed.keys().next().value;
        if (nextPart) nodes.get(nextPart.id).focus();
      }
      focusAfterPick = false;
    }
  }

  function beginFrames() {
    lastFrameTime = undefined;
    remainingTime = 0;
    frame = requestAnimationFrame(advanceFrame);
  }

  function advanceFrame(time) {
    if (lastFrameTime !== undefined) remainingTime += Math.min(time - lastFrameTime, 48) / 1000;
    lastFrameTime = time;
    while (remainingTime >= stepSeconds && physics.phase !== "ready") {
      remainingTime -= stepSeconds;
      physics.step();
    }
    const moving = physics.phase !== "ready";
    syncPhysicsPhase();
    if (!reducedMotion.matches || !moving) renderPositions();
    if (moving) frame = requestAnimationFrame(advanceFrame);
  }

  function pause() {
    if (phase === "paused" || phase === "empty") return;
    cancelAnimationFrame(frame);
    resumePhase = phase;
    if (contact && tray.hasPointerCapture(contact.id)) tray.releasePointerCapture(contact.id);
    contact = null;
    phase = "paused";
    setStatus("Paused.");
    updateControls();
    if (!reducedMotion.matches || resumePhase === "ready") renderPositions();
  }

  function togglePause() {
    if (phase !== "paused") {
      pause();
      return;
    }
    phase = resumePhase;
    if (phase === "shaking" || phase === "settling") {
      setStatus(phase === "shaking" ? "Shaking…" : "Settling…");
      beginFrames();
    } else {
      updateExposedParts();
      setStatus("Tap any part.");
      renderPositions();
    }
    updateControls();
  }

  function partAt(clientX, clientY) {
    const area = canvas.getBoundingClientRect();
    const hit = physics.raycast(...view.ray(clientX - area.left, clientY - area.top));
    return physics.parts.find(part => part.body === hit?.body) ?? null;
  }

  function recordPick(part) {
    if (part) {
      physics.pick(part);
      exposed.clear();
      nodes.get(part.id).remove();
      nodes.delete(part.id);
      pickedCount.textContent = ++picked;
      phase = physics.parts.length ? "settling" : "empty";
      setStatus(physics.parts.length ? "Picked. Settling…" : "Picked. Tray empty.", "hit");
      renderPositions();
      if (physics.parts.length) beginFrames();
    } else {
      missedCount.textContent = ++missed;
      setStatus("Missed. Tap any part.", "miss");
    }
    updateControls();
  }

  tray.addEventListener("pointerdown", event => {
    if (phase !== "ready" || contact || !event.isPrimary || event.button !== 0) return;
    event.preventDefault();
    contact = { id: event.pointerId, part: partAt(event.clientX, event.clientY) };
    tray.setPointerCapture(event.pointerId);
    setStatus("Lift to confirm.");
    updateControls();
  });

  tray.addEventListener("pointerup", event => {
    if (contact?.id !== event.pointerId) return;
    const { part } = contact;
    contact = null;
    recordPick(part && part === partAt(event.clientX, event.clientY) ? part : null);
  });

  function cancelTouch(event) {
    if (contact?.id !== event.pointerId) return;
    contact = null;
    setStatus("Touch canceled. Tap any part.");
    updateControls();
  }

  tray.addEventListener("pointercancel", cancelTouch);
  tray.addEventListener("lostpointercapture", cancelTouch);
  tray.addEventListener("keydown", event => {
    const id = event.target.dataset.part;
    if (phase !== "ready" || contact || id === undefined || !["Enter", " "].includes(event.key)) return;
    const part = physics.parts.find(candidate => candidate.id === Number(id));
    if (!exposed.has(part)) return;
    event.preventDefault();
    if (event.repeat) return;
    focusAfterPick = true;
    recordPick(part);
    if (!physics.parts.length) addButton.focus();
  });

  function pauseActiveRun() {
    if (phase === "ready" || phase === "shaking" || phase === "settling") pause();
  }

  function setTrayOnly(active) {
    feeder.classList.toggle("tray-only", active);
    focusButton.setAttribute("aria-pressed", String(active));
    layoutTray();
  }

  focusButton.addEventListener("click", () => setTrayOnly(!feeder.classList.contains("tray-only")));
  root.addEventListener("keydown", event => {
    if (event.key === "Escape" && !drawer.hidden) {
      showDrawer(false, true);
    } else if (event.key === "Escape" && feeder.classList.contains("tray-only")) {
      setTrayOnly(false);
      focusButton.focus();
    }
  });
  shakeButton.addEventListener("click", shake);
  addButton.addEventListener("click", addParts);
  emptyButton.addEventListener("click", emptyTray);
  pauseButton.addEventListener("click", togglePause);
  cameraButton.addEventListener("click", () => {
    const mode = view.toggleCamera();
    cameraButton.textContent = mode === "top" ? "Angle view" : "Top view";
    if (phase === "ready") {
      updateExposedParts();
      updateControls();
    }
    renderPositions();
  });
  document.addEventListener("visibilitychange", () => { if (document.hidden) pauseActiveRun(); });
  orientation.addEventListener("change", () => {
    if (contact || phase === "shaking" || phase === "settling") pauseActiveRun();
  });
  new ResizeObserver(() => {
    view.resize();
    renderPositions();
  }).observe(canvas);
  layoutTray();
  setStatus("Tap Add parts to begin.");
  updateControls();
  renderPositions();
  return { pause: pauseActiveRun };
}

if (document.querySelector("main.feeder")) mountFeeder(document);
