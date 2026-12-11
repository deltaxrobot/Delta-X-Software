import { Vec3 } from "./vendor/cannon-es-0.20.0.mjs";
import { shapes, trayPieces, traySize } from "./feeder-physics.mjs";

const faces = [
  { indices: [3, 2, 1, 0], normal: new Vec3(0, 0, -1), name: "bottom" },
  { indices: [4, 5, 6, 7], normal: new Vec3(0, 0, 1), name: "top" },
  { indices: [0, 1, 5, 4], normal: new Vec3(0, -1, 0) },
  { indices: [1, 2, 6, 5], normal: new Vec3(1, 0, 0) },
  { indices: [2, 3, 7, 6], normal: new Vec3(0, 1, 0) },
  { indices: [3, 0, 4, 7], normal: new Vec3(-1, 0, 0) },
];

function trace(ctx, points) {
  ctx.beginPath();
  ctx.moveTo(points[0].x, points[0].y);
  for (let i = 1; i < points.length; i++) ctx.lineTo(points[i].x, points[i].y);
  ctx.closePath();
}

function pointOnFace(points, u, v) {
  return {
    x: points[0].x + u * (points[1].x - points[0].x) + v * (points[3].x - points[0].x),
    y: points[0].y + u * (points[1].y - points[0].y) + v * (points[3].y - points[0].y),
  };
}

export class FeederView {
  constructor(canvas) {
    this.canvas = canvas;
    this.ctx = canvas.getContext("2d");
    this.cameraMode = "top";
    this.closeFit = false;
    this.sin = 0;
    this.cos = 1;
    this.eye = new Vec3(0, 0, 1);
    const css = getComputedStyle(canvas);
    this.colors = Object.fromEntries([
      "bed", "bed-wall", "bed-wall-light", "part-shadow",
      "chip", "chip-edge", "chip-pin", "chip-mark", "chip-bottom",
      "socket", "socket-edge", "socket-hole", "socket-mark", "socket-bottom",
      "shade-light", "shade-dark",
    ].map(name => [name, css.getPropertyValue("--" + name).trim()]));
  }

  resize() {
    const rect = this.canvas.getBoundingClientRect();
    this.width = rect.width;
    this.height = rect.height;
    this.dpr = Math.min(window.devicePixelRatio || 1, 2);
    this.canvas.width = Math.max(1, Math.round(this.width * this.dpr));
    this.canvas.height = Math.max(1, Math.round(this.height * this.dpr));
    this.fit();
  }

  fit() {
    const angle = this.cameraMode === "top" ? 0 : 27 * Math.PI / 180;
    this.sin = Math.sin(angle);
    this.cos = Math.cos(angle);
    this.eye.set(0, this.sin, this.cos);
    this.scale = Math.min(
      this.width / (traySize.width + (this.closeFit ? 0.006 : 0.036)),
      this.height / (traySize.depth * this.cos + traySize.rim * this.sin + (this.closeFit ? 0.006 : 0.032)),
    );
    this.centerY = this.height / 2 + traySize.rim * this.sin * this.scale / 2;
  }

  toggleCamera() {
    this.cameraMode = this.cameraMode === "top" ? "angle" : "top";
    this.fit();
    return this.cameraMode;
  }

  project({ x, y, z }) {
    return {
      x: this.width / 2 + x * this.scale,
      y: this.centerY + (y * this.cos - z * this.sin) * this.scale,
      depth: y * this.sin + z * this.cos,
    };
  }

  ray(x, y) {
    const right = (x - this.width / 2) / this.scale;
    const down = (y - this.centerY) / this.scale;
    const atDepth = depth => new Vec3(
      right, down * this.cos + depth * this.sin, -down * this.sin + depth * this.cos,
    );
    return [atDepth(0.7), atDepth(-0.5)];
  }

  boxVertices(body, { width, depth, height, x = 0, y = 0, z = 0 }) {
    const corners = [[-1, -1], [1, -1], [1, 1], [-1, 1]];
    return [-1, 1].flatMap(side => corners.map(([right, down]) => body.pointToWorldFrame(new Vec3(
      x + right * width / 2, y + down * depth / 2, z + side * height / 2,
    ))));
  }

  draw(physics) {
    if (!this.scale) return;
    const ctx = this.ctx;
    ctx.setTransform(this.dpr, 0, 0, this.dpr, 0, 0);
    ctx.clearRect(0, 0, this.width, this.height);
    const floor = this.boxVertices(physics.plate, trayPieces[0]).slice(4).map(point => this.project(point));
    const solids = [];
    trace(ctx, floor);
    ctx.fillStyle = this.colors.bed;
    ctx.fill();
    ctx.save();
    ctx.clip();
    const normal = physics.plate.quaternion.vmult(faces[1].normal);
    const origin = physics.plate.position;
    for (const { body, kind } of physics.parts) {
      const vertices = this.boxVertices(body, shapes[kind]);
      const shadow = vertices.slice(4).map(part => {
        const height = Math.max(0, part.z - origin.z);
        const x = part.x + height * 0.28;
        const y = part.y + height * 0.19;
        const z = origin.z - (normal.x * (x - origin.x) + normal.y * (y - origin.y)) / normal.z;
        return this.project({ x, y, z });
      });
      trace(ctx, shadow);
      ctx.fillStyle = this.colors["part-shadow"];
      ctx.fill();
      this.collectFaces(solids, vertices, body, kind);
    }
    ctx.restore();
    for (const piece of trayPieces.slice(1)) {
      this.collectFaces(solids, this.boxVertices(physics.plate, piece), physics.plate, piece.kind);
    }
    solids.sort((a, b) => a.depth - b.depth);
    for (const face of solids) this.paintFace(face);

  }

  collectFaces(solids, vertices, body, kind) {
    for (const face of faces) {
      const normal = body.quaternion.vmult(face.normal);
      if (normal.dot(this.eye) < 0.00001) continue;
      const points = face.indices.map(i => this.project(vertices[i]));
      const depth = points.reduce((sum, point) => sum + point.depth, 0) / points.length;
      solids.push({ points, normal, depth, kind, name: face.name });
    }
  }

  paintFace({ points, normal, kind, name }) {
    const ctx = this.ctx;
    const color = name === "bottom" ? kind + "-bottom" : kind;
    trace(ctx, points);
    ctx.fillStyle = kind === "rim" ? this.colors[name ? "bed-wall-light" : "bed-wall"] :
      this.colors[name ? color : kind + "-edge"];
    ctx.fill();
    if (kind !== "rim" && name) this.paintMarkings(points, kind, name);
    const light = normal.z * 0.66 - normal.x * 0.46 - normal.y * 0.39;
    trace(ctx, points);
    ctx.fillStyle = light >= 0.66 ? this.colors["shade-light"] : this.colors["shade-dark"];
    ctx.globalAlpha = Math.min(0.4, Math.abs(light - 0.66) * 0.25);
    ctx.fill();
    ctx.globalAlpha = 1;
  }

  paintMarkings(points, kind, face) {
    const fill = (color, coords) => {
      trace(this.ctx, coords.map(([u, v]) => pointOnFace(points, u, v)));
      this.ctx.fillStyle = this.colors[color];
      this.ctx.fill();
    };
    const rect = (color, x, y, width, height) => {
      fill(color, [[x, y], [x + width, y], [x + width, y + height], [x, y + height]]);
    };
    if (kind === "chip") {
      for (let pin = 0; pin < 7; pin++) {
        const x = 0.068 + pin * 0.127;
        rect("chip-pin", x, 0.045, 0.057, face === "top" ? 0.16 : 0.24);
        rect("chip-pin", x, face === "top" ? 0.795 : 0.715, 0.057, face === "top" ? 0.16 : 0.24);
      }
      if (face === "bottom") rect("chip-mark", 0.38, 0.34, 0.24, 0.32);
      else fill("chip-mark", [[0.12, 0.31], [0.2, 0.31], [0.2, 0.4], [0.12, 0.4]]);
    } else {
      for (let pin = 0; pin < 4; pin++) {
        rect(face === "top" ? "socket-hole" : "socket-mark", 0.09 + pin * 0.225, 0.19, 0.105, 0.62);
      }
    }
  }
}
