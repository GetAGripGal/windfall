# SPDX-License-Identifier: GPL-3.0-or-later
"""The part of blender-demo.sh that runs inside Blender: card|mac NAME [--warm-up]"""
import os
import sys
import time
import traceback

import bpy

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "renderer", "test", "blender"))
import scene as ours  # noqa: E402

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


def finished(scene, *a):
    if started:
        say(f"rendered in {time.time() - started.pop():.2f} s")


def start(scene, *a):
    started[:] = [time.time()]


def set_up():
    window = bpy.context.window_manager.windows[0]
    ours.build()
    ours.cycles(samples, name)
    scene, preferences = bpy.context.scene, bpy.context.preferences
    cycles = preferences.addons["cycles"].preferences
    used = [d.name for d in cycles.devices if d.use]
    if len(used) != 1:
        say(f"FAILED: Cycles must have one GPU with {name!r} in its name, it found {[d.name for d in cycles.devices]}")
        return False
    say("Cycles renders on:", shown(used[0]))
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
            a.spaces.active.shading.type = "SOLID"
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


started = []
bpy.app.handlers.render_init.append(start)
bpy.app.handlers.render_complete.append(finished)
bpy.context.preferences.view.show_splash = False
bpy.context.preferences.use_preferences_save = False
run = steps()
bpy.app.timers.register(tick, first_interval=2, persistent=True)
