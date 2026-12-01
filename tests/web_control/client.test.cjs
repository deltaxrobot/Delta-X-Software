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

function browserStub({hash = "", paired = true} = {}) {
    const elements = {};
    const requests = [];
    const replacedURLs = [];
    const robot = {id: "robot0", connected: true, step: 10, rotaryAxes: ""};
    const get = id => (elements[id] ??= new Element());
    get("panel").hidden = true;
    let resolvePrepare;
    let deferPrepare = false;
    const ctx = vm.createContext({
        URLSearchParams, AbortController, setTimeout, clearTimeout,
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
                return [...get("directions").children.filter(el => el.type === "button"),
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
                status: {cell: "Ready", devices: [robot]},
                "jog.prepare": {lease: "xyz"},
                "jog.stop": {state: "stopped"},
                "jog.step": {step: 10, commandId: "known-command"},
                "command.status": {state: "completed"}
            };
            if (data.op === "jog.prepare" && deferPrepare) await new Promise(resolve => { resolvePrepare = resolve; });
            return {ok: true, json: async () => ({ok: true, result: results[data.op] || {}})};
        }
    });
    vm.runInContext(script, ctx);
    const run = code => vm.runInContext(code, ctx);
    const buttons = () => get("directions").children.filter(el => el.type === "button");
    return {get, run, requests, replacedURLs, buttons, defer: () => { deferPrepare = true; },
            resolve: () => resolvePrepare()};
}

const flush = () => new Promise(resolve => setImmediate(resolve));
const pointer = {button: 0, isPrimary: true, pointerId: 41, preventDefault() {}};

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
    const plus = app.buttons().find(button => button.className === "hold" && button.textContent === "X+");
    plus.handlers.pointerdown(pointer);
    await flush();
    assert.deepEqual(app.requests.slice(-2).map(r => r.op), ["jog.prepare", "jog.pulse"]);
    assert.equal(app.requests.at(-2).direction, "X+");
    assert.equal(app.get("step-info").textContent, "Hold step: 1 mm");
    plus.handlers.pointerup(pointer);
    await flush();
    assert.ok(app.requests.some(r => r.op === "jog.stop"));
    const step = app.buttons().find(button => button.className === "step" && button.textContent === "X+");
    await step.handlers.click();
    assert.equal(app.get("step-info").textContent, "10 mm");
    assert.equal(app.requests.filter(r => r.op === "jog.pulse").length, 1);
});

test("cancel before prepare completes never starts motion", async () => {
    const app = browserStub();
    await flush();
    app.defer();
    const hold = app.buttons().find(button => button.className === "hold");
    hold.handlers.pointerdown(pointer);
    await flush();
    hold.handlers.pointercancel(pointer);
    app.resolve();
    await flush();
    assert.deepEqual(app.requests.map(r => r.op), ["status", "jog.prepare", "jog.stop"]);
});
