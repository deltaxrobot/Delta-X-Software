import {
  Body, Box, ContactMaterial, Material, Plane, Quaternion, RaycastResult, Vec3, World,
} from "./vendor/cannon-es-0.20.0.mjs";

export const traySize = {
  width: 0.5,
  depth: 0.3,
  rim: 0.094,
  wallX: 0.0225,
  wallY: 0.018,
};
export const shapes = {
  chip: { label: "IC", width: 0.039, depth: 0.036, height: 0.008, mass: 0.005 },
  socket: { label: "Connector", width: 0.037, depth: 0.022, height: 0.014, mass: 0.009 },
};
export const stepSeconds = 1 / 720;
export const trayCapacity = 25;

const burstSeconds = 0.50;
const rampSeconds = 0.040;
const vibrationHz = 50;
const pickingGroup = 1;
const trayGroup = 2;
const visibleTrayGroup = 4;
const viewRayGroup = 8;
const pourBatchSize = 5;
const mixedKinds = ["chip", "socket"];
const pourSlots = Array.from({ length: 4 }, (_, row) =>
  Array.from({ length: 7 }, (_, column) => ({
    x: (column - 3) * 0.055,
    y: (row - 1.5) * 0.055,
  }))).flat().sort((a, b) => Math.hypot(a.x, a.y + 0.025) - Math.hypot(b.x, b.y + 0.025));
const cavity = [
  { axis: "x", min: -traySize.width / 2 + traySize.wallX, max: traySize.width / 2 - traySize.wallX },
  { axis: "y", min: -traySize.depth / 2 + traySize.wallY, max: traySize.depth / 2 - traySize.wallY },
  { axis: "z", min: 0, max: traySize.rim - 0.008 },
];
const speeds = {
  soft: { slide: 0.0006, lift: 0.00055, rock: 0.0009 },
  normal: { slide: 0.00125, lift: 0.00125, rock: 0.0019 },
  strong: { slide: 0.0019, lift: 0.0021, rock: 0.0028 },
};

function makeTray() {
  const { width, depth, rim, wallX, wallY } = traySize;
  return [
    { x: 0, y: 0, z: -0.005, width, depth, height: 0.010, kind: "floor" },
    ...[-1, 1].map(sign => ({
      x: sign * (width - wallX) / 2, y: 0, z: rim / 2,
      width: wallX, depth, height: rim, kind: "rim",
    })),
    ...[-1, 1].map(sign => ({
      x: 0, y: sign * (depth - wallY) / 2, z: rim / 2,
      width: width - 2 * wallX, depth: wallY, height: rim, kind: "rim",
    })),
  ];
}

export const trayPieces = makeTray();

function box({ width, depth, height }) {
  return new Box(new Vec3(width / 2, depth / 2, height / 2));
}

export class FeederPhysics {
  constructor() {
    this.platePosition = new Vec3();
    this.plateOrientation = new Quaternion();
    this.rotation = new Quaternion();
    this.inverse = new Quaternion();
    this.axis = new Vec3();
    this.rayResult = new RaycastResult();
    this.localCenter = new Vec3();
    this.localVelocity = new Vec3();
    this.surfaceVelocity = new Vec3();
    this.faceNormal = new Vec3();
    this.reset();
  }

  reset() {
    this.world = new World({ gravity: new Vec3(0, 0, -9.81), allowSleep: true });
    this.world.solver.iterations = 22;
    this.world.solver.tolerance = 1e-7;
    const plateMaterial = new Material("plate");
    const chipMaterial = new Material("chip");
    const socketMaterial = new Material("socket");
    const guardMaterial = new Material("clear guard");
    this.partMaterials = { chip: chipMaterial, socket: socketMaterial };
    const contact = (a, b, friction, restitution) => {
      this.world.addContactMaterial(new ContactMaterial(a, b, { friction, restitution }));
    };
    contact(plateMaterial, chipMaterial, 0.48, 0.22);
    contact(plateMaterial, socketMaterial, 0.65, 0.19);
    contact(chipMaterial, chipMaterial, 0.37, 0.15);
    contact(chipMaterial, socketMaterial, 0.45, 0.16);
    contact(socketMaterial, socketMaterial, 0.53, 0.12);
    contact(guardMaterial, chipMaterial, 0.18, 0.10);
    contact(guardMaterial, socketMaterial, 0.18, 0.10);

    // Inward-facing contact planes enforce the closed tray volume. They keep
    // the same contact normal even if a hard hit penetrates a surface briefly.
    this.plate = new Body({
      type: Body.STATIC, material: plateMaterial,
      collisionFilterGroup: trayGroup, collisionFilterMask: pickingGroup,
    });
    const addPlane = (x, y, z, tiltX, tiltY, material = plateMaterial) => {
      const surface = new Plane();
      surface.material = material;
      this.plate.addShape(surface, new Vec3(x, y, z),
        new Quaternion().setFromEuler(tiltX, tiltY, 0));
    };
    addPlane(0, 0, 0, 0, 0);
    addPlane(0, 0, cavity[2].max, Math.PI, 0, guardMaterial);
    addPlane(cavity[0].max, 0, 0, 0, -Math.PI / 2);
    addPlane(cavity[0].min, 0, 0, 0, Math.PI / 2);
    addPlane(0, cavity[1].max, 0, Math.PI / 2, 0);
    addPlane(0, cavity[1].min, 0, -Math.PI / 2, 0);
    this.world.addBody(this.plate);

    // Picking is allowed after the plate returns to its reference pose. Rays
    // use the visible rim and floor at that pose, without the clear cover.
    const visibleTray = new Body({
      type: Body.STATIC,
      collisionFilterGroup: visibleTrayGroup,
      collisionFilterMask: viewRayGroup,
    });
    for (const piece of trayPieces) {
      visibleTray.addShape(box(piece), new Vec3(piece.x, piece.y, piece.z));
    }
    this.world.addBody(visibleTray);
    this.phase = "idle";
    this.elapsed = 0;
    this.motor = null;
    this.parts = [];
    this.nextPartId = 0;
  }

  addParts(selection) {
    if ((this.phase !== "idle" && this.phase !== "ready") ||
        (selection !== "mixed" && !mixedKinds.includes(selection))) return [];
    const count = Math.min(pourBatchSize, trayCapacity - this.parts.length);
    if (!count) return [];
    const added = [];
    for (const { body } of this.parts) body.updateAABB();
    for (let index = 0; index < count; index++) {
      const id = this.nextPartId;
      const kind = selection === "mixed" ? mixedKinds[id % mixedKinds.length] : selection;
      const shape = shapes[kind];
      const body = new Body({
        shape: box(shape),
        material: this.partMaterials[kind],
        collisionFilterGroup: pickingGroup,
        mass: shape.mass,
        linearDamping: 0.12,
        angularDamping: 0.24,
        sleepSpeedLimit: 0.075,
        sleepTimeLimit: 0.37,
      });
      body.quaternion.setFromAxisAngle(new Vec3(0, 0, 1), ((id * 47) % 180 - 90) * Math.PI / 180);
      const slot = pourSlots.find(({ x, y }) => {
        body.position.set(x, y, 0.051 + (id % 3) * 0.008);
        body.updateAABB();
        return this.parts.every(part => !body.aabb.overlaps(part.body.aabb));
      });
      if (!slot) break;
      body.velocity.set(slot.x * 0.35, (slot.y + 0.025) * 0.35, 0);
      body.angularVelocity.set(Math.sin(id * 2.4) * 1.3, Math.cos(id * 2.4) * 1.3, 0);
      this.world.addBody(body);
      const part = { id, kind, body };
      this.parts.push(part);
      added.push(part);
      this.nextPartId++;
    }
    if (added.length) {
      for (const { body } of this.parts) body.wakeUp();
      this.beginSettling();
    }
    return added;
  }

  start(intensity, heading = Math.random() * 2 * Math.PI) {
    this.motor = speeds[intensity] ?? speeds.normal;
    this.heading = heading;
    this.elapsed = 0;
    this.releaseAt = Infinity;
    this.phase = "shaking";
    this.plate.type = Body.KINEMATIC;
    for (const { body } of this.parts) {
      body.linearDamping = 0.12;
      body.angularDamping = 0.24;
      body.wakeUp();
    }
  }

  stop() {
    if (this.phase !== "shaking") return;
    this.releaseAt = this.elapsed;
    this.beginSettling();
  }

  beginSettling() {
    this.quietTime = 0;
    this.restPose = null;
    this.phase = "settling";
  }

  pick(part) {
    this.parts = this.parts.filter(candidate => candidate !== part);
    this.world.removeBody(part.body);
    for (const { body } of this.parts) body.wakeUp();
    this.motor = null;
    if (this.parts.length) this.beginSettling();
    else this.phase = "idle";
  }

  raycast(from, to) {
    const hit = this.world.raycastClosest(from, to, {
      skipBackfaces: true, collisionFilterGroup: viewRayGroup,
      collisionFilterMask: pickingGroup | visibleTrayGroup,
    }, this.rayResult);
    return hit ? this.rayResult : null;
  }

  step() {
    if (this.phase !== "shaking" && this.phase !== "settling") return;
    this.elapsed += stepSeconds;
    if (this.phase === "shaking" && this.elapsed >= burstSeconds) this.stop();
    const driving = this.motor && this.elapsed < this.releaseAt + rampSeconds;
    this.movePlate(driving);
    if (!driving) for (const { body } of this.parts) {
      body.linearDamping = 0.30;
      body.angularDamping = 0.72;
    }
    this.world.step(stepSeconds);
    for (const { body, kind } of this.parts) this.resolveCrossedBoundary(body, shapes[kind]);
    if (this.phase === "settling" && !driving) {
      // Small contact-solver impulses can keep velocities nonzero in a stable
      // pile. Measure translation and rotation over a complete rest window.
      const quiet = this.restPose && this.parts.every(({ body }, index) => {
        const reference = this.restPose[index];
        const q = body.quaternion;
        const r = reference.rotation;
        const alignment = Math.abs(q.x * r.x + q.y * r.y + q.z * r.z + q.w * r.w);
        return body.position.distanceSquared(reference.position) < 0.0011 ** 2 && alignment > 0.9988;
      });
      if (quiet) this.quietTime += stepSeconds;
      else {
        this.quietTime = 0;
        this.restPose = this.parts.map(({ body }) => ({
          position: body.position.clone(),
          rotation: body.quaternion.clone(),
        }));
      }
      if (this.quietTime >= 0.22) {
        for (const { body } of this.parts) body.sleep();
        this.motor = null;
        this.phase = "ready";
      }
    }
  }

  resolveCrossedBoundary(body, shape) {
    // A simultaneous corner impact can carry a center through a face in one
    // step. Recover that contact at the support point of the rotated part.
    const plate = this.plate;
    const center = plate.pointToLocalFrame(body.position, this.localCenter);
    if (cavity.every(({ axis, min, max }) => center[axis] >= min && center[axis] <= max)) return;

    plate.getVelocityAtWorldPoint(body.position, this.surfaceVelocity);
    body.velocity.vsub(this.surfaceVelocity, this.localVelocity);
    const velocity = plate.vectorToLocalFrame(this.localVelocity, this.localVelocity);
    for (const { axis, min, max } of cavity) {
      const sign = center[axis] < min ? -1 : center[axis] > max ? 1 : 0;
      if (!sign) continue;
      const normal = this.faceNormal;
      normal.setZero();
      normal[axis] = 1;
      plate.vectorToWorldFrame(normal, normal);
      body.vectorToLocalFrame(normal, normal);
      const reach = (Math.abs(normal.x) * shape.width + Math.abs(normal.y) * shape.depth +
        Math.abs(normal.z) * shape.height) / 2;
      center[axis] = sign < 0 ? min + reach : max - reach;
      if (velocity[axis] * sign > 0) velocity[axis] *= -0.13;
    }
    plate.pointToWorldFrame(center, body.position);
    plate.getVelocityAtWorldPoint(body.position, this.surfaceVelocity);
    plate.vectorToWorldFrame(velocity, body.velocity);
    body.velocity.vadd(this.surfaceVelocity, body.velocity);
    body.aabbNeedsUpdate = true;
    body.wakeUp();
  }

  movePlate(driving) {
    const body = this.plate;
    if (!driving) {
      if (body.type === Body.STATIC) return;
      // The ramp ends at the reference pose. Remove the remaining integration
      // drift before treating the tray as a static support.
      body.type = Body.STATIC;
      body.position.setZero();
      body.quaternion.set(0, 0, 0, 1);
      body.velocity.setZero();
      body.angularVelocity.setZero();
      body.aabbNeedsUpdate = true;
      return;
    }
    const t = this.elapsed;
    const ramp = Math.min(1, t / rampSeconds, (this.releaseAt + rampSeconds - t) / rampSeconds);
    const gain = ramp * ramp * (3 - 2 * ramp);
    const cycle = t * 2 * Math.PI * vibrationHz;
    const heading = this.heading + 0.5 * Math.sin(cycle * 0.056);
    const sin = Math.sin(heading);
    const cos = Math.cos(heading);
    const stroke = this.motor.slide * gain * (0.90 * Math.sin(cycle) + 0.10 * Math.sin(cycle * 2));
    const cross = this.motor.slide * gain * 0.52 * Math.sin(cycle + 0.9);
    const lift = this.motor.lift * gain * Math.sin(cycle + 0.5);
    this.platePosition.set(cos * stroke - sin * cross, sin * stroke + cos * cross, lift);
    this.plateOrientation.setFromEuler(
      this.motor.rock * gain * Math.sin(cycle + heading),
      this.motor.rock * gain * Math.sin(cycle - heading + 0.65),
      0,
    );
    this.platePosition.vsub(body.position, body.velocity);
    body.velocity.scale(1 / stepSeconds, body.velocity);
    body.quaternion.conjugate(this.inverse);
    this.plateOrientation.mult(this.inverse, this.rotation);
    this.axis.set(this.rotation.x, this.rotation.y, this.rotation.z);
    const length = this.axis.length();
    // Use the signed shortest angle of the relative quaternion.
    const angle = 2 * Math.atan2(length, this.rotation.w);
    const swing = angle > Math.PI ? angle - 2 * Math.PI : angle;
    this.axis.scale(length > 1e-12 ? swing / (length * stepSeconds) : 0, body.angularVelocity);
  }
}
