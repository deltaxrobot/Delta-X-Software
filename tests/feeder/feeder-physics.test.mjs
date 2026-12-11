import assert from "node:assert/strict";
import { test } from "node:test";
import { FeederPhysics, shapes, stepSeconds, trayCapacity, traySize } from "../../resources/feeder/feeder-physics.mjs";
import { Vec3 } from "../../resources/feeder/vendor/cannon-es-0.20.0.mjs";

function runBurst(feeder, { stopAt = Infinity, observe = () => {} } = {}) {
  const local = new Vec3();
  for (let step = 0; step < 8 / stepSeconds && feeder.phase !== "ready"; step++) {
    if (step * stepSeconds >= stopAt) feeder.stop();
    feeder.step();
    for (const { body } of feeder.parts) {
      feeder.plate.pointToLocalFrame(body.position, local);
      assert.ok(Math.abs(local.x) < traySize.width / 2 && Math.abs(local.y) < traySize.depth / 2 &&
                local.z > -0.011, "part escaped the tray");
    }
    observe();
  }
  assert.equal(feeder.phase, "ready");
  for (const { body } of feeder.parts) {
    assert.equal(body.velocity.length(), 0);
    assert.equal(body.angularVelocity.length(), 0);
  }
}

function loadedFeeder() {
  const feeder = new FeederPhysics();
  for (let batch = 0; batch < 2; batch++) {
    assert.equal(feeder.addParts("mixed").length, 5);
    runBurst(feeder);
  }
  return feeder;
}

test("the plate runs a half-second 50 Hz burst before the tray settles", () => {
  const feeder = loadedFeeder();
  feeder.start("normal", 0);
  const upwardCrossings = [];
  let previousZ = 0;
  let driveSeconds = 0;
  for (let step = 1; step <= 2 / stepSeconds && feeder.phase !== "ready"; step++) {
    feeder.step();
    const time = step * stepSeconds;
    if (!driveSeconds && feeder.phase === "settling") driveSeconds = time;
    const z = feeder.plate.position.z;
    if (time > 0.07 && time < 0.44 && previousZ <= 0 && z > 0) upwardCrossings.push(time);
    previousZ = z;
  }
  assert.ok(Math.abs(driveSeconds - 0.5) < 2 * stepSeconds);
  assert.ok(upwardCrossings.length >= 17);
  const measuredHz = (upwardCrossings.length - 1) / (upwardCrossings.at(-1) - upwardCrossings[0]);
  assert.ok(Math.abs(measuredHz - 50) < 1);
  assert.equal(feeder.phase, "ready");
});

test("normal and strong shake produce airborne, flipped, and supported stacked parts", () => {
  const up = new Vec3(0, 0, 1);
  const low = new Vec3();
  const high = new Vec3();

  for (const intensity of ["normal", "strong"]) {
    let airborne = 0;
    let flips = 0;
    let stacked = false;
    for (let heading = 0; heading < 12; heading++) {
      const feeder = loadedFeeder();
      const consecutiveContact = new Map();
      feeder.start(intensity, heading * Math.PI / 6);
      runBurst(feeder, { observe() {
        for (const { body } of feeder.parts) {
          body.shapes[0].calculateWorldAABB(body.position, body.quaternion, low, high);
          if (low.z > feeder.plate.position.z + 0.014) airborne++;
          if (body.quaternion.vmult(up).z < -0.85) flips++;
        }
        const seen = new Set();
        for (const { bi, bj, ni } of feeder.world.contacts) {
          if (!bi.mass || !bj.mass || Math.abs(ni.z) < 0.78) continue;
          if (Math.abs(bi.position.z - bj.position.z) < 0.007) continue;
          if (bi.velocity.length() > 0.12 || bj.velocity.length() > 0.12) continue;
          const key = [bi.id, bj.id].sort().join(":");
          if (seen.has(key)) continue;
          seen.add(key);
          const count = (consecutiveContact.get(key) ?? 0) + 1;
          consecutiveContact.set(key, count);
          if (count * stepSeconds >= 1 / 30) stacked = true;
        }
        for (const key of consecutiveContact.keys()) if (!seen.has(key)) consecutiveContact.delete(key);
      } });
    }
    assert.ok(airborne > 0, "expected a part to leave the plate");
    assert.ok(flips > 0, "expected the underside to face up");
    assert.ok(stacked, "expected one part to rest on another");
  }
});

test("repeated shakes and early stops contain all remaining parts", () => {
  const feeder = loadedFeeder();
  for (let round = 0; round < 24; round++) {
    feeder.start(round % 3 ? "strong" : "soft", round * 2.39996);
    runBurst(feeder, { stopAt: round % 4 === 0 ? 0.18 : Infinity });
    if (round === 6) {
      const picked = feeder.parts[0];
      feeder.pick(picked);
      runBurst(feeder);
      assert.ok(!feeder.world.bodies.includes(picked.body));
    }
    assert.equal(feeder.parts.length, round < 6 ? 10 : 9);
  }
});

test("top-down contact hits an exposed part before the covered part", () => {
  const feeder = loadedFeeder();
  const [bottom, top] = feeder.parts;
  const setPose = (part, height) => {
    part.body.position.set(0, 0, height);
    part.body.quaternion.set(0, 0, 0, 1);
    part.body.aabbNeedsUpdate = true;
  };
  setPose(bottom, shapes.chip.height / 2);
  setPose(top, shapes.chip.height + shapes.socket.height / 2);
  const from = new Vec3(0, 0, 0.5);
  const to = new Vec3(0, 0, -0.1);
  assert.equal(feeder.raycast(from, to).body, top.body);
  feeder.pick(top);
  runBurst(feeder);
  assert.equal(feeder.raycast(from, to).body, bottom.body);
});

test("a second strong burst after two picks can stop with no ejected parts", () => {
  for (const pickedIds of [[0, 1], [2, 4]]) {
    const feeder = loadedFeeder();
    feeder.start("strong", Math.PI / 4);
    runBurst(feeder);
    for (const id of pickedIds) {
      feeder.pick(feeder.parts.find(part => part.id === id));
      runBurst(feeder);
    }
    feeder.start("strong", Math.PI / 4);
    runBurst(feeder, { stopAt: 0.47 });
    assert.equal(feeder.parts.length, 8);
  }
});

test("each pour adds only the chosen parts and preserves the existing bodies", () => {
  const feeder = new FeederPhysics();
  assert.equal(feeder.parts.length, 0);
  const chips = feeder.addParts("chip");
  assert.equal(chips.length, 5);
  assert.ok(chips.every(part => part.kind === "chip" && part.body.position.z > 0.05));
  assert.deepEqual(feeder.addParts("socket"), []);
  runBurst(feeder);
  const positions = chips.map(({ body }) => body.position.clone());
  const sockets = feeder.addParts("socket");
  assert.equal(sockets.length, 5);
  assert.ok(sockets.every(part => part.kind === "socket"));
  assert.deepEqual(feeder.parts.slice(0, 5), chips);
  assert.deepEqual(chips.map(({ body }) => body.position), positions);
  runBurst(feeder);
  const mixed = feeder.addParts("mixed");
  assert.equal(mixed.length, 5);
  assert.deepEqual(new Set(mixed.map(part => part.kind)), new Set(["chip", "socket"]));
  runBurst(feeder);
  assert.equal(feeder.parts.length, 15);
});

test("pours cap the tray and remain available after the last part is picked", () => {
  const feeder = new FeederPhysics();
  while (feeder.parts.length < trayCapacity) {
    assert.ok(feeder.addParts("mixed").length > 0);
    runBurst(feeder);
  }
  assert.deepEqual(feeder.addParts("mixed"), []);
  const previous = feeder.parts[0];
  feeder.pick(previous);
  runBurst(feeder);
  assert.equal(feeder.addParts("chip").length, 1);
  assert.equal(feeder.parts.length, trayCapacity);
  assert.ok(feeder.parts.every(part => part.id !== previous.id));
  runBurst(feeder);

  for (const part of feeder.parts) feeder.pick(part);
  assert.equal(feeder.parts.length, 0);
  assert.equal(feeder.addParts("socket").length, 5);
  runBurst(feeder);
});
