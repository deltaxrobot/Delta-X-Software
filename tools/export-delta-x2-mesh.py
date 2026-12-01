"""Export the rigid Delta X 2 CAD meshes for the workcell renderer.

Blender --background --disable-autoexec Delta_X_2_Rigged.blend \
    --python tools/export-delta-x2-mesh.py -- X2_rig_mechanism.json \
    resources/simulation/delta-x2.mesh
"""

import json
import math
import struct
import sys
from pathlib import Path

import bmesh
import bpy
from mathutils import Vector


PALETTE = ((250, 250, 248), (74, 89, 103), (181, 192, 202), (58, 72, 82), (128, 143, 155))
GROUPS = (
    "Fixed base", "KIN • Upper 1", "KIN • Upper 2", "KIN • Upper 3",
    *(f"KIN • Rod {i}" for i in range(1, 7)), "KIN • Moving platform",
)


def appearance(label):
    # Retain features visible at workcell scale. Internal hardware, threads and
    # springs are omitted. Link and joint locations come from the CAD assembly.
    if label == "LidMainBox":
        return 0, 100
    if label == "MainBox V2 Version Cut":
        return 0, 380
    if label.startswith(("HomeButton", "ResetButton", "Wifi-Bluetooth Switch")):
        return 1, 24
    if label.startswith(("Stepper Servo", "Part MB")):
        return 1, 42
    if label.startswith(("Carrier", "AluminumBase", "Moving Base")):
        return 2, 135
    if label.startswith("Carbon Stick"):
        return 3, 24
    # These small parts close the load path visibly from the carrier and
    # moving plate to each ball. Keep them even at the lowest workcell LOD.
    if label.startswith(("Bearing ", "Bushing Shaft", "Lot RodEnd")):
        return 4, 42
    if label.startswith("RodEnd"):
        return 4, 96
    if label.startswith("Joint Ball"):
        return 2, 72
    if label.startswith(("Flanges", "Inox")):
        return 4, 40
    return None


def quantize(point):
    return tuple(round(component * 20) for component in point)  # 0.05 mm


def write_mesh(stream, vertices, triangles):
    stream.write(struct.pack("<HH", len(vertices), len(triangles)))
    for v in vertices:
        stream.write(struct.pack("<hhh", *v))
    for face in triangles:
        stream.write(struct.pack("<HHHB", *face))


def main():
    mechanism_path, output = map(Path, sys.argv[sys.argv.index("--") + 1:])
    mechanism = json.loads(mechanism_path.read_text())
    assert mechanism["key"] == "X2" and mechanism["units"] == "meters"
    bpy.context.view_layer.update()
    graph = bpy.context.evaluated_depsgraph_get()
    meshes = {group: ([], [], {}) for group in GROUPS}
    source = bpy.data.collections["01 • CAD geometry"]
    fixed_bounds = []
    platform_min = math.inf
    for obj in source.objects:
        style = appearance(obj["CAD_label"])
        if style is None:
            continue
        color, budget = style
        mesh_group = obj["Motion group"]
        vertices, triangles, indices = meshes[mesh_group]
        world = obj.matrix_world.copy()
        welded = bmesh.new()
        welded.from_mesh(obj.data)
        bmesh.ops.remove_doubles(welded, verts=list(welded.verts), dist=0.00002)
        if obj["CAD_label"] == "LidMainBox":
            # Use the exterior silhouette of the closed lid. This drops interior
            # ribs and recessed fasteners without distorting the broad top face.
            hull = bmesh.ops.convex_hull(welded, input=list(welded.verts), use_existing_faces=False)
            simple_lid = bmesh.new()
            new_vertices = {}
            for face in hull["geom"]:
                if not isinstance(face, bmesh.types.BMFace):
                    continue
                for vertex in face.verts:
                    if vertex not in new_vertices:
                        new_vertices[vertex] = simple_lid.verts.new(vertex.co)
                simple_lid.faces.new([new_vertices[v] for v in face.verts])
            welded.free()
            welded = simple_lid
        welded.to_mesh(obj.data)
        welded.free()
        obj.data.update()
        planar = obj.modifiers.new("Remove coplanar CAD edges", "DECIMATE")
        planar.decimate_type = "DISSOLVE"
        planar.angle_limit = math.radians(3)
        planar.use_dissolve_boundaries = False
        bpy.context.view_layer.update()
        simplified = obj.evaluated_get(graph).data
        simplified.calc_loop_triangles()
        if len(simplified.loop_triangles) > budget:
            collapse = obj.modifiers.new("Runtime mesh budget", "DECIMATE")
            collapse.ratio = budget / len(simplified.loop_triangles)
            bpy.context.view_layer.update()
        evaluated = obj.evaluated_get(graph).data
        evaluated.calc_loop_triangles()
        points = [quantize((world @ v.co) * 1000) for v in evaluated.vertices]
        if mesh_group == GROUPS[0]:
            fixed_bounds.extend(points)
        if mesh_group == GROUPS[-1]:
            platform_min = min(platform_min, *(pt[2] for pt in points))
        for triangle in evaluated.loop_triangles:
            corners = [points[i] for i in triangle.vertices]
            p, q, r = map(Vector, corners)
            if (q - p).cross(r - p).length_squared == 0:
                continue
            face = []
            for point in corners:
                if point not in indices:
                    indices[point] = len(vertices)
                    vertices.append(point)
                face.append(indices[point])
            triangles.append((*face, color))

    with output.open("wb") as stream:
        stream.write(b"DXM1")
        def point(p):
            stream.write(struct.pack("<hhh", *quantize(Vector(p) * 1000)))
        point(mechanism["platform"])
        for upper in mechanism["upper"]:
            point(upper["shoulder"])
            # Direction components stored as signed thousandths.
            stream.write(struct.pack("<hhh", *(round(axis * 1000) for axis in upper["axis"])))
        for rod in mechanism["rods"]:
            upper = next(i for i, u in enumerate(mechanism["upper"]) if u["name"] == rod["upper"])
            stream.write(struct.pack("<B", upper))
            point(rod["top"])
            point(rod["bottom"])
        for rgb in PALETTE:
            stream.write(bytes(rgb))
        for group in GROUPS:
            vertices, triangles, _ = meshes[group]
            assert vertices and triangles, group
            write_mesh(stream, vertices, triangles)
            print(group, len(vertices), len(triangles))
    print("Total", sum(len(group[1]) for group in meshes.values()), "triangles", output.stat().st_size, "bytes")
    print("Fixed bounds (mm)", [min(v[i] for v in fixed_bounds) / 20 for i in range(3)],
          [max(v[i] for v in fixed_bounds) / 20 for i in range(3)])
    print("Platform bottom relative to centre (mm)", platform_min / 20 - mechanism["platform"][2] * 1000)


if __name__ == "__main__":
    main()
