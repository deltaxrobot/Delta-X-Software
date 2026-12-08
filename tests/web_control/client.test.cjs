const assert = require("node:assert/strict");
const {readFileSync} = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const vm = require("node:vm");

const page = readFileSync(path.join(__dirname, "../../Jogging.html"), "utf8");
const script = page.match(/<script>([\s\S]*?)<\/script>/)[1];

class Element {
    constructor() {
        this.dataset = {};
        this.value = "";
        this.children = [];
        this.handlers = {};
        this.attributes = {};
        this.classList = {add() {}, remove() {}, toggle() {}};
    }
    append(...children) { this.children.push(...children); }
    replaceChildren(...children) { this.children = children; }
    addEventListener(event, handler) { this.handlers[event] = handler; }
    setAttribute(name, value) { this.attributes[name] = String(value); }
    querySelector() { return this; }
    setPointerCapture() {}
}

function browserStub({hash = "", paired = true, connected = true, cell = "Ready",
                      homeError = "", deferHome = false, chooseRobot = true, stepReply} = {}) {
    const elements = {};
    const requests = [];
    const replacedURLs = [];
    const robot = {id: "robot0", connected, step: 10, rotaryAxes: ""};
    const get = id => (elements[id] ??= new Element());
    get("panel").hidden = true;
    let resolvePrepare, resolveHome;
    let deferPrepare = false;
    const ctx = vm.createContext({
        URLSearchParams, AbortController, setTimeout, clearTimeout, performance,
        setInterval: () => 0, clearInterval() {},
        crypto: require("node:crypto").webcrypto,
        location: {hash, pathname: "/", search: ""},
        history: {replaceState: (_state, _title, url) => { replacedURLs.push(url); }},
        window: new Element(),
        document: {
            getElementById: get,
            createElement: () => new Element(),
            addEventListener() {},
            querySelectorAll: (selector) => {
                if (selector === ".preset") return get("presets").children;
                if (selector === ".rotary button") return get("rotary").children;
                if (selector === "[data-robot-command]") return [];
                return [...get("xy-pad").children, ...get("z-rail").children,
                        ...get("rotary").children, ...get("presets").children];
            }
        },
        fetch: async (url, options) => {
            assert.equal(options.credentials, "same-origin");
            assert.equal(options.headers.Authorization, undefined);
            const data = JSON.parse(options.body);
            if (url === "/api/v1/pair") {
                requests.push({op: "pair"});
                paired = data.code === "test-code";
                return {ok: paired, json: async () => paired ? {ok: true, result: {}} :
                    {ok: false, error: {code: "pairing_expired", message: "Scan a new QR."}}};
            }
            if (url === "/api/v1/session/end") {
                requests.push({op: "session/end"});
                paired = false;
                return {ok: true, json: async () => ({ok: true, result: {}})};
            }
            assert.equal(url, "/api/v1/control");
            requests.push(data);
            if (!paired)
                return {ok: false, json: async () => ({ok: false, error: {code: "session_required"}})};
            const results = {
                status: {cell, devices: [robot]},
                "jog.prepare": {lease: "xyz"},
                "jog.stop": {state: "stopped"},
                "jog.step": {step: 10, commandId: "known-command"},
                "device.command": {commandId: "known-home"},
                "command.status": {state: "completed"}
            };
            if (data.op === "jog.step" && stepReply) results["jog.step"] = await stepReply(data);
            if (data.op === "jog.prepare" && deferPrepare) await new Promise(resolve => { resolvePrepare = resolve; });
            if (data.op === "device.command" && homeError) return {ok: true, json: async () =>
                ({ok: false, error: {code: "rejected", message: homeError}})};
            if (data.op === "command.status" && data.commandId === "known-home" && deferHome)
                await new Promise(resolve => { resolveHome = resolve; });
            return {ok: true, json: async () => ({ok: true, result: results[data.op] || {}})};
        }
    });
    vm.runInContext(script, ctx);
    if (chooseRobot) get("robot-tool").handlers.click();
    const run = code => vm.runInContext(code, ctx);
    const buttons = () => [...get("xy-pad").children, ...get("z-rail").children];
    return {get, run, requests, replacedURLs, buttons, robot, defer: () => { deferPrepare = true; },
            resolve: () => resolvePrepare(), finishHome: () => resolveHome()};
}

const flush = () => new Promise(resolve => setImmediate(resolve));
const pointer = {button: 0, isPrimary: true, pointerId: 41, preventDefault() {}};

test("rapid Step taps keep only the latest direction, with one robot move at a time", async () => {
    let finish;
    const app = browserStub({stepReply: ({id}) => new Promise(resolve => {
        finish = () => resolve({commandId: id, state: "completed", step: 10});
    })});
    await flush();
    const axis = dir => app.buttons().find(b => b.dataset.mode === "step" && b.dataset.direction === dir);
    const moves = () => app.requests.filter(r => r.op === "jog.step");
    const moving = axis("X+").handlers.click();
    assert.equal(axis("X+").disabled, false);
    for (const dir of ["X+", "X+", "Y-"]) await axis(dir).handlers.click();
    assert.equal(app.get("cell-status").textContent, "Next Y-");
    assert.equal(moves().length, 1);
    assert.equal(moves()[0].expectedStep, 10);
    finish();
    await flush();
    assert.deepEqual(moves().map(r => r.direction), ["X+", "Y-"]);
    assert.notEqual(moves()[0].id, moves()[1].id);
    finish();
    await moving;
    assert.equal(app.get("cell-status").textContent, "Ready");
    assert.equal(app.requests.filter(r => r.op === "command.status").length, 0);
});

test("stale taps, leaving the pad and failed steps discard the next move", async () => {
    for (const action of ["expire", "blur", "pagehide", "offline", "hidden", "tools", "failed"]) {
        let finish;
        const app = browserStub({stepReply: ({id}) => new Promise(resolve => {
            finish = () => resolve({commandId: id, state: action === "failed" ? "failed" : "completed"});
        })});
        await flush();
        const btn = app.buttons().find(b => b.dataset.mode === "step");
        const moving = btn.handlers.click();
        await btn.handlers.click();
        if (action === "expire") await new Promise(resolve => setTimeout(resolve, 270));
        else if (action === "hidden") app.run("document.hidden = true");
        else if (action === "tools") app.get("robot-tools").open = true;
        else if (action !== "failed") app.run(`window.handlers.${action}()`);
        finish();
        await moving;
        assert.equal(app.requests.filter(r => r.op === "jog.step").length, 1, action);
        if (action === "failed") assert.equal(app.get("messages").textContent, "The command failed.");
    }
});

test("QR pairs automatically and only reads status, without sending motion", async () => {
    const app = browserStub({hash: "#pair=test-code", paired: false});
    assert.deepEqual(app.replacedURLs, ["/"]);
    await flush();
    assert.equal(app.get("panel").hidden, false);
    assert.equal(app.get("pair").hidden, true);
    assert.deepEqual(app.requests.map(request => request.op), ["pair", "status"]);
});

test("expired pairing link shows rescan guidance and does not reveal controls", async () => {
    const app = browserStub({hash: "#pair=expired-code", paired: false});
    await flush();
    assert.deepEqual(app.replacedURLs, ["/"]);
    assert.equal(app.get("panel").hidden, true);
    assert.equal(app.get("pair").hidden, false);
    assert.match(app.get("pair-message").textContent, /Scan a new QR/);
    assert.deepEqual(app.requests.map(request => request.op), ["pair"]);
});

test("plain URL offers QR pairing, without a manual key form", async () => {
    const app = browserStub({paired: false});
    await flush();
    assert.equal(app.get("panel").hidden, true);
    assert.equal(app.get("pair").hidden, false);
    assert.deepEqual(app.requests.map(request => request.op), ["status"]);
});

test("phone renders six holds; pointer release stops the repeating request before Step", async () => {
    const app = browserStub();
    await flush();
    assert.equal(app.buttons().filter(button => button.className === "hold").length, 6);
    assert.equal(app.get("mode-step").attributes["aria-pressed"], "true");
    assert.equal(app.buttons().filter(button => !button.hidden).length, 6);
    const plus = app.buttons().find(button => button.className === "hold" && button.textContent === "X+");
    assert.equal(plus.disabled, true);
    app.get("mode-hold").handlers.click();
    assert.equal(plus.hidden, false);
    assert.equal(app.get("step-settings").hidden, true);
    plus.handlers.pointerdown(pointer);
    await flush();
    assert.equal(app.get("mode-step").disabled, true);
    assert.deepEqual(app.requests.slice(-2).map(r => r.op), ["jog.prepare", "jog.pulse"]);
    assert.equal(app.requests.at(-2).direction, "X+");
    assert.equal(app.get("step-info").textContent, "Hold step: 1 mm");
    plus.handlers.pointerup(pointer);
    await flush();
    assert.ok(app.requests.some(r => r.op === "jog.stop"));
    app.get("mode-step").handlers.click();
    assert.equal(plus.hidden, true);
    assert.equal(app.get("step-settings").hidden, false);
    const step = app.buttons().find(button => button.className === "step" && button.textContent === "X+");
    await step.handlers.click();
    assert.equal(app.requests.filter(request => request.op === "jog.step").length, 1);
    assert.equal(app.get("step-info").textContent, "10 mm");
    assert.equal(app.requests.filter(r => r.op === "jog.pulse").length, 1);
});

test("cancel before prepare completes never starts motion", async () => {
    const app = browserStub();
    await flush();
    app.get("mode-hold").handlers.click();
    app.defer();
    const hold = app.buttons().find(button => button.className === "hold");
    hold.handlers.pointerdown(pointer);
    await flush();
    hold.handlers.pointercancel(pointer);
    app.resolve();
    await flush();
    assert.deepEqual(app.requests.map(r => r.op), ["status", "jog.prepare", "jog.stop"]);
});

test("one Home tap sends one G28 without confirmation and waits for completion", async () => {
    const app = browserStub({deferHome: true});
    await flush();
    const home = app.get("home");
    assert.equal(home.disabled, false);
    const command = home.handlers.click(); // The browser stub deliberately has no confirm().
    await flush();
    assert.equal(home.disabled, true);
    assert.equal(home.textContent, "Homing…");
    assert.equal(app.get("home-status").textContent, "Waiting for the robot…");
    home.handlers.click();
    const sent = app.requests.filter(request => request.op === "device.command");
    assert.equal(sent.length, 1);
    assert.equal(sent[0].device, "robot0");
    assert.equal(sent[0].command, "G28");
    assert.equal(app.requests.at(-1).commandId, "known-home");
    app.finishHome();
    await command;
    assert.equal(app.get("home-status").textContent, "Robot homed.");
    assert.equal(home.disabled, false);
});

test("Home explains why it is unavailable and selects a sole robot when it connects", async () => {
    const auto = browserStub({cell: "AutoRunning"});
    await flush();
    assert.equal(auto.get("home").disabled, true);
    assert.match(auto.get("home-status").textContent, /Homing requires Ready/);
    auto.get("home").handlers.click();
    assert.ok(!auto.requests.some(request => request.op === "device.command"));

    const disconnected = browserStub({connected: false});
    await flush();
    assert.equal(disconnected.get("home").disabled, true);
    disconnected.robot.connected = true;
    await disconnected.run("refresh()");
    assert.equal(disconnected.get("robot").value, "robot0");
    assert.equal(disconnected.get("home").disabled, false);
});

test("Home shows the backend rejection beside the button", async () => {
    const detail = "Device is reserved by mouse control";
    const app = browserStub({homeError: detail});
    await flush();
    await app.get("home").handlers.click();
    assert.equal(app.get("home-status").textContent, detail);
    assert.ok(!app.requests.some(request => request.op === "command.status"));
});

test("scanning opens the workspace chooser and only redeems the pairing code", async () => {
    const app = browserStub({hash: "#pair=test-code", paired: false, chooseRobot: false});
    await flush();
    assert.equal(app.run("workspace"), "choose");
    assert.deepEqual(app.requests.map(request => request.op), ["pair"]);
    await app.get("robot-tool").handlers.click();
    assert.equal(app.get("robot-workspace").hidden, false);
    assert.equal(app.get("feeder-workspace").hidden, true);
    assert.deepEqual(app.requests.map(request => request.op), ["pair", "status"]);
});

test("joint bank uses step mode and only exposes the configured joints", async () => {
    const app = browserStub();
    await flush();
    assert.equal(app.get("bank-rotary").hidden, true);
    app.robot.rotaryAxes = "W";
    await app.run("refresh()");
    app.get("mode-hold").handlers.click();
    app.get("bank-rotary").handlers.click();
    assert.equal(app.get("directions").hidden, true);
    assert.equal(app.get("mode-hold").hidden, true);
    assert.equal(app.get("mode-step").attributes["aria-pressed"], "true");
    assert.equal(app.get("step-unit").textContent, "(deg)");
    assert.deepEqual(app.get("rotary").children.filter(button => !button.hidden).map(button => button.textContent), ["W−", "W+"]);
    assert.ok(app.requests.every(request => request.op === "status"));
    app.robot.rotaryAxes = "";
    await app.run("refresh()");
    assert.equal(app.get("directions").hidden, false);
    assert.equal(app.get("step-unit").textContent, "(mm)");
});

test("jog controls say why they are unavailable, once and above the pad", async () => {
    const app = browserStub();
    await flush();
    assert.equal(app.get("jog-blocked").hidden, true);
    assert.equal(app.get("panel").dataset.blocked, "false");
    assert.equal(app.get("mode-hint").hidden, false);

    app.robot.connected = false;
    await app.run("refresh()");
    assert.equal(app.get("robot").value, "robot0");
    assert.equal(app.get("jog-blocked").textContent, "Robot 1 is offline. Connect it in Delta X Software.");
    assert.equal(app.get("jog-blocked").hidden, false);
    assert.equal(app.get("panel").dataset.blocked, "true");
    assert.equal(app.get("mode-hint").hidden, true);
    assert.equal(app.get("robot-status").textContent, "Offline");
    assert.deepEqual(app.get("robot").children.map(option => option.textContent), ["Select robot", "Robot 1"]);

    const fault = browserStub({cell: "Fault"});
    await flush();
    assert.match(fault.get("jog-blocked").textContent, /Jogging needs Ready\. The cell is Fault\./);
    assert.ok(fault.buttons().every(button => button.disabled));

    const none = browserStub({connected: false});
    await flush();
    assert.equal(none.get("jog-blocked").textContent, "No robot is online. Connect one in Delta X Software.");
});

test("large steps are marked and the hint warns before a tap", async () => {
    const app = browserStub();
    await flush();
    const presets = app.get("presets").children;
    assert.deepEqual(presets.filter(button => "large" in button.dataset).map(button => button.textContent), [50, 100]);
    assert.equal(app.get("mode-hint").textContent, "Tap an axis to step.");
    app.robot.step = 100;
    await app.run("refresh()");
    assert.equal(app.get("mode-hint").textContent,
                 "Large step: each tap moves 100 mm. Check that the path is clear.");
    app.get("mode-hold").handlers.click();
    assert.equal(app.get("mode-hint").textContent, "Hold an axis to jog in 1 mm steps. Release to stop.");
});
