# SPDX-License-Identifier: GPL-3.0-or-later
"""The part of blender-demo.sh that runs inside Blender: card|mac NAME [--warm-up]"""
import os
import sys
import time
import traceback
import types

import blf
import bpy
import gpu
from gpu_extras.batch import batch_for_shader

SCENE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "renderer", "test", "blender", "scene.py")
what, name = sys.argv[sys.argv.index("--") + 1:][:2]
samples, check = int(os.environ["DEMO_SAMPLES"]), os.environ.get("DEMO_CHECK")


def say(*a):
    print("[demo]", *a, flush=True)


def shown(d):
    """the card's own name, out of the one that Cycles wants"""
    return d[d.index("(") + 1:d.index(")")] if d.startswith("Apple (") else d


def draw_devices(self, layout, device_type, devices):
    box = layout.box()
    for d in devices:
        box.prop(d, "use", text=shown(d.name))


def began(*_):
    now.update(state="running", start=time.monotonic())


def finished(*_):
    now.update(state="done", took=time.monotonic() - now["start"])
    say(f"rendered in {now['took']:.2f} s on {now['gpu']}")


def canceled(*_):
    say("render canceled")
    now.update(state="ready")


def lines():
    """text and its height in pixels; Blender tells no sample count to scripts while it renders in its window"""
    size = f"Cycles, 1920 x 1080, {samples} samples"
    if "took" not in now:  # Blender's window can stand still for it
        size += ". The first render compiles Cycles: minutes"
    if now["state"] == "running":
        return (now["gpu"], 44), (f"{time.monotonic() - now['start']:.1f} s", 96), (size, 34)
    if now["state"] == "done":
        return (now["gpu"], 44), (f"{now['took']:.1f} s", 96), (f"{size}, {samples / now['took']:.0f} samples a second", 34)
    return (now["gpu"], 44), (size, 34)


def draw():
    """over the window's region, so never part of the render"""
    text, pad, gap, left, low = lines(), 20, 14, 40, 8
    if bpy.context.region.width < 900:
        return
    wide = 0
    for t, h in text:
        blf.size(0, h)
        wide = max(wide, blf.dimensions(0, t)[0])
    x, y = left + wide + 2 * pad, low + sum(h for _, h in text) + gap * (len(text) - 1) + 2 * pad
    shader = gpu.shader.from_builtin("UNIFORM_COLOR")
    gpu.state.blend_set("ALPHA")
    shader.uniform_float("color", (0.02, 0.02, 0.03, 0.75))
    batch_for_shader(shader, "TRIS", {"pos": ((left, low), (x, low), (x, y), (left, y))}, indices=((0, 1, 2), (0, 2, 3))).draw(shader)
    gpu.state.blend_set("NONE")
    y -= pad
    for t, h in text:
        y -= h
        blf.size(0, h)
        blf.color(0, *((0.45, 0.95, 0.55, 1) if h > 90 and now["state"] == "done" else (1, 1, 1, 1)))
        blf.position(0, left + pad, y + h * 0.12, 0)
        blf.draw(0, t)
        y -= gap


def redraw():
    if now["state"] == "running" or now.get("drawn") != now["state"]:
        now["drawn"] = now["state"]
        for w in bpy.context.window_manager.windows:
            for a in w.screen.areas:
                if a.type in ("IMAGE_EDITOR", "VIEW_3D"):
                    a.tag_redraw()
    return 0.25


def set_up():
    window = bpy.context.window_manager.windows[0]
    # a timer has no active object in its context
    ours = types.ModuleType("scene")
    with open(SCENE) as f:
        exec(f.read().replace("bpy.context.object", "bpy.context.view_layer.objects.active"), ours.__dict__)
    with bpy.context.temp_override(window=window):
        ours.build()
    ours.cycles(samples, name)
    scene, preferences = bpy.context.scene, bpy.context.preferences
    cycles = preferences.addons["cycles"].preferences
    used = [d.name for d in cycles.devices if d.use]
    if len(used) != 1:
        say(f"FAILED: Cycles must have one GPU with {name!r} in its name, it found {[d.name for d in cycles.devices]}")
        return False
    now["gpu"] = shown(used[0]).replace("(GPU - ", "GPU, ").replace(")", "")
    say("Cycles renders on:", now["gpu"])
    cycles.kernel_optimization_level = "FULL"
    if what == "card":
        cycles.metalrt = "ON" if os.environ["CYCLES_METALRT"] == "1" else "OFF"
    type(cycles)._draw_devices = draw_devices
    scene.cycles.use_light_tree = False
    r = scene.render
    r.resolution_x, r.resolution_y, r.resolution_percentage = 1920, 1080, 100
    r.use_persistent_data = True
    preferences.view.render_display_type = "AREA"
    for a in window.screen.areas:
        if a.type == "PROPERTIES":
            a.spaces.active.context = "RENDER"
        if a.type == "VIEW_3D":
            a.spaces.active.region_3d.view_perspective = "CAMERA"
            a.spaces.active.overlay.show_overlays = False
            a.spaces.active.shading.type = "SOLID"
    for space in (bpy.types.SpaceImageEditor, bpy.types.SpaceView3D):
        space.draw_handler_add(draw, (), "WINDOW", "POST_PIXEL")
    bpy.app.timers.register(redraw, first_interval=0.1, persistent=True)
    return True


def steps():
    yield 1
    if not set_up():
        if check:
            os._exit(1)
        return
    if not check:
        say("Ready. F12 renders the picture. In the 3D view, Z > Rendered renders while you move.")
        return
    window = bpy.context.window_manager.windows[0]
    view = next(a for a in window.screen.areas if a.type == "VIEW_3D")
    view.spaces.active.shading.type = "RENDERED"
    yield float(os.environ.get("DEMO_WAIT", 30))
    bpy.ops.screen.screenshot(filepath=check + "-view.png")
    view.spaces.active.shading.type = "SOLID"
    yield 1
    done = []
    bpy.app.handlers.render_complete.append(lambda *a: done.append(True))
    with bpy.context.temp_override(window=window):
        bpy.ops.render.render("INVOKE_DEFAULT")
    while not done:
        yield 0.5
    yield 2
    bpy.ops.screen.screenshot(filepath=check + "-render.png")
    bpy.data.images["Render Result"].save_render(check + ".png")
    say("done")
    yield 2
    bpy.ops.wm.quit_blender()


def tick():
    try:
        return next(run)
    except StopIteration:
        return None
    except Exception:
        traceback.print_exc()
        say("FAILED")
        if check:
            os._exit(1)


now = {"state": "ready", "gpu": ""}
bpy.app.handlers.render_init.append(began)
bpy.app.handlers.render_complete.append(finished)
bpy.app.handlers.render_cancel.append(canceled)
bpy.context.preferences.view.show_splash = False
bpy.context.preferences.use_preferences_save = False
run = steps()
bpy.app.timers.register(tick, first_interval=2, persistent=True)
