# SPDX-License-Identifier: GPL-3.0-or-later
"""Small scenes for what the charts' scene doesn't have: hair, points, motion blur, see-through shadows, skin and smoke.

    Blender -b --factory-startup --python shapes.py -- DIR cpu            the CPU's pictures
    Blender -b --factory-startup --python shapes.py -- DIR NAME [SCENE..] a GPU's, by a part of its name, compared with them

SHAPES_LIKE=DIR compares with the pictures of another GPU there instead. Hair needs that: in Cycles it looks a little different on
every GPU than on the CPU, on Apple's too (0.6 of 255), and moving hair with ray tracing hardware very different (3.9).
SHAPES_RT=1 turns ray tracing hardware on (Cycles needs CYCLES_METALRT=1 too on a card)."""
import math
import os
import sys
import time

import bpy
import numpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scene as ours  # noqa: E402

SAMPLES = 128


def ground():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    ours.add(bpy.ops.mesh.primitive_plane_add, ours.material("Floor", (0.3, 0.3, 0.32), roughness=0.5), size=30)
    ours.light("AREA", "Key", 700, 2, (3, -4, 5), (0, 0, 1), (1, 0.9, 0.8))
    ours.light("AREA", "Fill", 250, 4, (-5, -2, 3), (0, 0, 1), (0.6, 0.75, 1))
    bpy.ops.object.camera_add(location=(0, -6.5, 2.4), rotation=(math.radians(76), 0, 0))
    bpy.context.scene.camera = bpy.context.object


def ball(mat, x=0.0, radius=1.0):
    return ours.add(bpy.ops.mesh.primitive_uv_sphere_add, mat, segments=48, ring_count=24, radius=radius, location=(x, 0, radius + 0.2))


def moving(o):
    """Turns and moves o, so that frame 2 is in the middle."""
    for frame, side in ((1, -0.35), (3, 0.35)):
        o.location.x += side
        o.rotation_euler.z = side
        o.keyframe_insert("location", frame=frame)
        o.keyframe_insert("rotation_euler", frame=frame)
        o.location.x -= side
    bpy.context.scene.render.use_motion_blur = True


def group(o, name):
    """A new group of geometry nodes for o, and what adds a node to it"""
    g = bpy.data.node_groups.new(name, "GeometryNodeTree")
    for way in "INPUT", "OUTPUT":
        g.interface.new_socket("Geometry", in_out=way, socket_type="NodeSocketGeometry")
    o.modifiers.new(name, "NODES").node_group = g
    return g, g.nodes.new


def fur(o, mat):
    """One bent hair on each corner of the ball, divided once more: the same in every run, unlike a particle system's. It's a
    Curves object, as only those are drawn as hair."""
    skin, o = o, bpy.data.objects.new("Fur", bpy.data.hair_curves.new("Fur"))
    bpy.context.collection.objects.link(o)
    o.parent = skin
    g, n = group(o, "Fur")
    hair = n("GeometryNodeCurveQuadraticBezier")
    hair.inputs["Resolution"].default_value = 6
    for name, at in (("Start", (0, 0, 0)), ("Middle", (0.02, 0.05, 0.3)), ("End", (0.2, 0.0, 0.55))):
        hair.inputs[name].default_value = at
    normal, turn = n("GeometryNodeInputNormal"), n("FunctionNodeAlignEulerToVector")
    turn.axis = "Z"
    each, whole, thick, colour, ball_mesh = (n("GeometryNode" + k) for k in (
        "InstanceOnPoints", "RealizeInstances", "SetCurveRadius", "SetMaterial", "ObjectInfo"))
    dense = n("GeometryNodeSubdivisionSurface")
    dense.inputs["Level"].default_value = 1
    thick.inputs["Radius"].default_value = 0.008
    colour.inputs["Material"].default_value = mat

    def way(x, i, y, j):
        g.links.new(x.outputs[i], y.inputs[j])

    end = n("NodeGroupOutput")
    ball_mesh.inputs["Object"].default_value = skin
    way(ball_mesh, "Geometry", dense, "Mesh")
    way(dense, 0, each, "Points")
    way(hair, 0, each, "Instance")
    way(normal, 0, turn, "Vector")
    way(turn, 0, each, "Rotation")
    way(each, 0, whole, 0)
    way(whole, 0, thick, "Curve")
    way(thick, 0, colour, 0)
    way(colour, 0, end, 0)


def hair_thick():
    mat = ours.material("Fur", (0.45, 0.2, 0.08))
    fur(ball(mat), mat)
    bpy.context.scene.cycles_curves.shape = "THICK"


def hair_ribbons():
    mat = ours.material("Fur", (0.45, 0.2, 0.08))
    fur(ball(mat), mat)
    bpy.context.scene.cycles_curves.shape = "RIBBONS"


def hair_moving():
    mat = ours.material("Fur", (0.45, 0.2, 0.08))
    o = ball(mat)
    fur(o, mat)
    bpy.context.scene.cycles_curves.shape = "THICK"
    moving(o)


def cloud(o, mat):
    g, n = group(o, "Points")
    a, b, c, d = (n(k) for k in ("NodeGroupInput", "GeometryNodeMeshToPoints", "GeometryNodeSetMaterial", "NodeGroupOutput"))
    b.inputs["Radius"].default_value = 0.045
    c.inputs["Material"].default_value = mat
    for x, y in ((a, b), (b, c), (c, d)):
        g.links.new(x.outputs[0], y.inputs[0])


def points():
    mat = ours.material("Dots", (0.1, 0.4, 0.8), roughness=0.2)
    cloud(ball(mat), mat)


def points_moving():
    mat = ours.material("Dots", (0.1, 0.4, 0.8), roughness=0.2)
    o = ball(mat)
    cloud(o, mat)
    moving(o)


def move_object():
    moving(ball(ours.material("Teal", (0.0, 0.32, 0.36), roughness=0.2), -1.3))
    ball(ours.material("Still", (0.6, 0.1, 0.05)), 1.3)


def move_shape():
    """The triangles themselves move."""
    o = ball(ours.material("Gold", (1.0, 0.62, 0.22), 1.0, 0.2))
    o.shape_key_add(name="Basis")
    k = o.shape_key_add(name="Stretched")
    for p in k.data:
        p.co = (p.co.x * 1.6, p.co.y, p.co.z * 0.7)
    for frame, value in ((1, 0.0), (3, 1.0)):
        k.value = value
        k.keyframe_insert("value", frame=frame)
    bpy.context.scene.render.use_motion_blur = True


def move_camera():
    ball(ours.material("Red", (0.6, 0.1, 0.05)), -1.2)
    ball(ours.material("Glass", (0.9, 0.95, 1.0), roughness=0.02, glass=1.0), 1.2)
    moving(bpy.context.scene.camera)


def see_through():
    m = ours.material("Leaf", (0.1, 0.5, 0.1))
    n = m.node_tree
    check = n.nodes.new("ShaderNodeTexChecker")
    check.inputs["Scale"].default_value = 14
    n.links.new(check.outputs["Fac"], n.nodes["Principled BSDF"].inputs["Alpha"])
    for i in range(5):
        ours.add(bpy.ops.mesh.primitive_plane_add, m, smooth=False, size=2, location=(-1.6 + 0.8 * i, 0, 1.2), rotation=(1.2, 0.2 * i, 0.3))


def skin():
    m = ours.material("Skin", (0.8, 0.45, 0.35))
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Subsurface Weight"].default_value = 1
    b.inputs["Subsurface Radius"].default_value = (0.5, 0.2, 0.1)
    ball(m)


def smoke():
    m = bpy.data.materials.new("Smoke")
    m.use_nodes = True
    n = m.node_tree
    n.nodes.remove(n.nodes["Principled BSDF"])
    v = n.nodes.new("ShaderNodeVolumePrincipled")
    noise = n.nodes.new("ShaderNodeTexNoise")
    n.links.new(noise.outputs["Fac"], v.inputs["Density"])
    n.links.new(v.outputs[0], n.nodes["Material Output"].inputs["Volume"])
    ours.add(bpy.ops.mesh.primitive_cube_add, m, smooth=False, size=2, location=(0, 0, 1.2))
    ball(ours.material("Red", (0.6, 0.1, 0.05)), 0, 0.5)


SCENES = [hair_thick, hair_ribbons, hair_moving, points, points_moving, move_object, move_shape, move_camera, see_through, skin, smoke]


def pixels(path):
    image = bpy.data.images.load(path)
    image.colorspace_settings.name = "Non-Color"
    values = numpy.empty(len(image.pixels), dtype=numpy.float32)
    image.pixels.foreach_get(values)
    return values


folder, what, *only = sys.argv[sys.argv.index("--") + 1:]
wrong = 0
for make in SCENES:
    if only and make.__name__ not in only:
        continue
    bpy.ops.wm.read_factory_settings()
    ground()
    s = bpy.context.scene
    make()
    r, c = s.render, s.cycles
    if what == "cpu":
        r.engine, c.device = "CYCLES", "CPU"
        c.use_adaptive_sampling = c.use_denoising = False
    else:
        ours.cycles(SAMPLES, what)
        prefs = bpy.context.preferences.addons["cycles"].preferences
        if sum(d.use for d in prefs.devices) != 1:
            sys.exit(f"Cycles must have one GPU with {what!r} in its name")
        prefs.metalrt = "ON" if os.environ.get("SHAPES_RT") == "1" else "OFF"
    c.samples, c.seed, c.use_light_tree = SAMPLES, 0, False
    r.resolution_x, r.resolution_y, r.resolution_percentage = 480, 270, 100
    r.image_settings.file_format = "PNG"
    s.frame_set(2)
    start = time.perf_counter()
    bpy.ops.render.render()
    took = time.perf_counter() - start
    picture = os.path.join(folder, f"{make.__name__}-{'cpu' if what == 'cpu' else 'gpu'}.png")
    bpy.data.images["Render Result"].save_render(picture)
    text = ""
    if what != "cpu":
        like = os.environ.get("SHAPES_LIKE")
        other = os.path.join(like, os.path.basename(picture)) if like else picture.replace("-gpu.png", "-cpu.png")
        apart = numpy.abs(pixels(picture) - pixels(other)) * 255
        bad = float((apart > 32).mean()) * 100
        ok = apart.mean() < 0.5 and bad < 0.1
        whose = "the other GPU" if like else "the CPU"
        wrong += not ok
        text = f", {apart.mean():.3f} of 255 from {whose}'s, {bad:.3f}% of the values by more than 32: {'PASS' if ok else 'FAIL'}"
    print(f"[shapes] {make.__name__}: {took:.2f} s{text}", flush=True)
time.sleep(2)  # Blender can abort when it quits right after a render on a card
sys.exit(1 if wrong else 0)
