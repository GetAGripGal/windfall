# SPDX-License-Identifier: MIT
# Loads the demo's level, turns the camera through it, saves pictures and times the frames.
# After "--": secs=N, shots=PATH-PREFIX, display=vendor id of the screen to fill
extends Node
var t := 0.0
var frames := 0
var times: Array[float] = []
var last := 0
var opt := {secs = "20", shots = ""}
var cam: Camera3D
var taken := 0
func _ready() -> void:
	for a in OS.get_cmdline_user_args():
		var p := a.split("=")
		opt[p[0]] = p[1]
	add_child(load("res://level/level.tscn").instantiate())
	cam = Camera3D.new()
	add_child(cam)
	print("BENCH start ", RenderingServer.get_video_adapter_name(), " ", get_window().size, " screens ", DisplayServer.get_screen_count())
var calls := 0
func _process(d: float) -> void:
	if frames > 60: calls += RenderingServer.get_rendering_info(RenderingServer.RENDERING_INFO_TOTAL_DRAW_CALLS_IN_FRAME)
	frames += 1
	var now := Time.get_ticks_usec()
	if frames == 60:
		t = 0
		times.clear()
	elif last:
		times.append((now - last) / 1000.0)
	last = now
	t += d
	cam.make_current()
	var at: Vector3 = $Level/PlayerSpawnpoints.get_child(0).global_position + Vector3(0, 2.2, 0)
	cam.look_at_from_position(at, at + Vector3(sin(t * 0.3), -0.08, cos(t * 0.3)))
	if opt.shots and frames > 60 and taken < 3 and t > 1 + taken * 5:
		get_viewport().get_texture().get_image().save_png("%s%d.png" % [opt.shots, taken])
		taken += 1
	if frames > 60 and t > float(opt.secs):
		times.sort()
		var sum := 0.0
		for x in times: sum += x
		print("BENCH %s: %d frames, %.1f fps, median %.1f ms, 99%% below %.1f ms, longest %.1f ms" % [RenderingServer.get_video_adapter_name(), times.size(), 1000.0 * times.size() / sum, times[times.size() / 2], times[times.size() * 99 / 100], times[-1]])
		print("DRAWS per frame ", float(calls) / max(1, times.size()))
		get_tree().quit()
