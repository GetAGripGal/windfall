# SPDX-License-Identifier: GPL-3.0-or-later
"""The part of "blender-bench.sh" with ANIMATION=1 that runs inside Blender: DIR repair|settings|cpu|apple|card|picture RUNS NAME

The shot is 030_0020_A of "Sprite Fright" by the Blender Studio, CC-BY 4.0, https://studio.blender.org/films/sprite-fright/"""
import json
import os
import statistics
import sys
import time

import bpy
import numpy

VERSION = "4.2.0"
WIDTH, HEIGHT = 2048, 858  # the film's
SAMPLES = 16
FIRST, LAST = 101, 170  # the whole shot
CHECK_FRAME, CHECK_SAMPLES, CHECK_PERCENT, CHECK_LIMIT = 136, 8, 50, 5.5
# The ground is a little brighter on every GPU than on the CPU: an M4 and an RTX PRO 6000 both differ by 4.6, and agree with each other.
# Another seed differs by 14, another frame by 10.

folder, what, _, name = (sys.argv[sys.argv.index("--") + 1:] + [""])[:4]


def say(*a):
    print("[bench]", *a, flush=True)


def fail(why):
    say("FAILED:", why)
    sys.exit(1)


def repair():
    """The film was made with Blender 3.0. Blender 4.2 dropped some of its geometry nodes, and an object with one of them vanishes.

    This puts today's nodes in their place for the characters: the sprites and the snails. Some moss, grass and leaves stay away."""
    count = 0
    for tree in bpy.data.node_groups:
        gone = [n for n in tree.nodes if n.bl_idname == "NodeUndefined"]
        if tree.library or tree.type != "GEOMETRY" or not gone:
            continue
        start = next(n for n in tree.nodes if n.bl_idname == "NodeGroupInput")
        end = next(n for n in tree.nodes if n.bl_idname == "NodeGroupOutput")
        position = tree.nodes.new("GeometryNodeInputPosition").outputs[0]
        if tree.name.startswith("store_coordinates"):
            stored = [("coordinates", "FLOAT_VECTOR", position)]
        elif tree.name.startswith("Snail-attribute_expose"):
            xyz = tree.nodes.new("ShaderNodeSeparateXYZ")
            tree.links.new(position, xyz.inputs[0])
            stored = []
            for attribute, axis, low, high in (("height", 2, 0.0, 0.09), ("length", 1, -0.055, 0.07)):
                scale = tree.nodes.new("ShaderNodeMapRange")
                scale.clamp = False
                scale.inputs["From Min"].default_value, scale.inputs["From Max"].default_value = low, high
                tree.links.new(xyz.outputs[axis], scale.inputs["Value"])
                stored.append((attribute, "FLOAT", scale.outputs[0]))
            index = next((s for s in start.outputs if "Index" in s.name), None)
            if index:
                stored.append(("material_index_proxy", "FLOAT", index))
        else:
            continue
        for n in gone:
            tree.nodes.remove(n)
        geometry = start.outputs[0]
        for attribute, kind, value in stored:
            store = tree.nodes.new("GeometryNodeStoreNamedAttribute")
            store.data_type, store.domain = kind, "POINT"
            store.inputs["Name"].default_value = attribute
            tree.links.new(geometry, store.inputs["Geometry"])
            tree.links.new(value, store.inputs["Value"])
            geometry = store.outputs[0]
        tree.links.new(geometry, end.inputs[0])
        count += 1
    if not count:
        fail(f"nothing to repair in {bpy.data.filepath}: is this the right download?")
    bpy.ops.wm.save_mainfile()
    say(f"repaired {count} node groups in {os.path.basename(bpy.data.filepath)}")


def settings():
    scene = bpy.context.scene
    r, c = scene.render, scene.cycles
    if (scene.frame_start, scene.frame_end) != (FIRST, LAST):
        fail("this isn't the shot's lighting file")
    # Finer subdivision takes tens of GB of memory, and the cards' computers have 8 to 32.
    r.use_simplify = True
    r.simplify_subdivision = r.simplify_subdivision_render = 0
    r.engine = "CYCLES"
    r.resolution_x, r.resolution_y, r.resolution_percentage = WIDTH, HEIGHT, 100
    r.use_persistent_data = True  # what stays the same isn't loaded again for each frame
    r.use_motion_blur = False
    r.image_settings.file_format, r.image_settings.color_mode = "PNG", "RGB"
    c.samples, c.seed = SAMPLES, 0
    # The same work everywhere: every pixel gets all samples, and cards have no light tree or denoiser.
    c.use_adaptive_sampling = c.use_denoising = c.use_light_tree = False
    bpy.ops.wm.save_mainfile()
    say("settings saved")


def pixels(path):
    image = bpy.data.images.load(path)
    image.colorspace_settings.name = "Non-Color"
    values = numpy.empty(len(image.pixels), dtype=numpy.float32)
    image.pixels.foreach_get(values)
    return values


def render(frame, path):
    """Seconds for moving everything to the frame, and for rendering and saving it."""
    scene.render.filepath = path
    start = time.perf_counter()
    scene.frame_set(frame)
    moved = time.perf_counter()
    bpy.ops.render.render(write_still=True)
    return moved - start, time.perf_counter() - moved


def check_picture(path):
    full = scene.render.resolution_percentage
    scene.render.resolution_percentage, scene.cycles.samples = CHECK_PERCENT, CHECK_SAMPLES
    render(CHECK_FRAME, path)
    scene.render.resolution_percentage, scene.cycles.samples = full, SAMPLES


if bpy.app.version_string.split()[0] != VERSION:
    fail(f"this is Blender {bpy.app.version_string}, the charts use {VERSION}")
if what in ("repair", "settings"):
    {"repair": repair, "settings": settings}[what]()
    sys.exit(0)

scene = bpy.context.scene
reference = os.path.join(folder, "cpu-animation.png")
if what in ("cpu", "picture"):
    scene.cycles.device = "CPU"
    device = f"CPU, {os.cpu_count()} threads"
else:
    prefs = bpy.context.preferences.addons["cycles"].preferences
    prefs.compute_device_type = "METAL"
    prefs.get_devices()
    wanted = "Apple" if what == "apple" else name
    for d in prefs.devices:
        d.use = d.type == "METAL" and wanted in d.name
    used = [d.name for d in prefs.devices if d.use]
    if len(used) != 1 or not prefs.has_active_device():
        fail(f"Cycles must have one GPU with {wanted!r} in its name. It found {[d.name for d in prefs.devices if d.type != 'CPU']}")
    device = used[0]
    # Not Blender's default, FULL: that compiles kernels for each frame's own values again, which took an M4 mini's CPU 20 to 26 s a frame
    # while the GPU waited. OFF uses the same kernels for all frames.
    prefs.kernel_optimization_level = os.environ.get("KERNELS", "OFF")
    if what == "card":
        prefs.metalrt = "ON" if os.environ.get("CYCLES_METALRT") == "1" else "OFF"
        device += ", ray tracing hardware " + prefs.metalrt.lower()
    scene.cycles.device = "GPU"

say(f"Blender {VERSION}, {device}")
if what == "picture":
    check_picture(reference)
    sys.exit(0)

frames = os.path.join(folder, "frames-" + what)
os.makedirs(frames, exist_ok=True)
first, last = (int(n) for n in os.environ.get("FRAMES", f"{FIRST}-{LAST}").split("-"))
if what != "cpu":  # also compiles the kernels
    picture = os.path.join(folder, what + "-animation.png")
    start = time.perf_counter()
    check_picture(picture)
    apart = float(numpy.abs(pixels(picture) - pixels(reference)).mean()) * 255
    say(f"check of frame {CHECK_FRAME}: {time.perf_counter() - start:.1f} s, not counted; mean difference from the CPU's: {apart:.4f} of 255")
    if apart > CHECK_LIMIT:
        fail("this isn't the CPU's picture")
warm = sum(render(first, os.path.join(folder, "warm-up.png")))
say(f"warm-up, frame {first}: {warm:.2f} s, not counted")

times = {}
began = time.perf_counter()
for frame in range(first, last + 1):
    times[frame] = render(frame, os.path.join(frames, f"{frame:04}.png"))
    say(f"frame {frame}: {sum(times[frame]):.2f} s, {times[frame][0]:.2f} of it for the animation")
total = time.perf_counter() - began
# The first frame once more: a computer that got hot or slow in the meantime takes longer for it. It comes after the last frame, so
# it is compared with a frame like it: loading what moved is part of both.
again = sum(render(first, os.path.join(folder, "again.png")))
with open(os.path.join(folder, f"times-{what}.json"), "w") as f:
    json.dump({"device": device, "samples": SAMPLES, "total": total, "again": again, "frames": times}, f)

count = len(times)
each = [sum(t) for t in times.values()]
say(f"per frame: median {statistics.median(each):.2f} s, fastest {min(each):.2f} s, slowest {max(each):.2f} s; "
    f"the animation takes {sum(t[0] for t in times.values()):.0f} s of all")
say(f"first frame at the end: {again:.2f} s, against {each[0]:.2f} s at the start")
if count == LAST - FIRST + 1:
    say(f"RESULT {device}: {count * 3600 / total:.1f} frames per hour ({int(total // 60)}:{int(total % 60):02} for {count} frames)")
else:
    say(f"PART of the shot, not for the charts: {count} frames in {total:.1f} s")
time.sleep(2)  # Blender can abort when it quits right after a render on a card
