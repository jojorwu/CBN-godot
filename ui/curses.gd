extends "res://ui/view.gd"
## A CBN window Godot doesn't draw, above a Godot view (view "curses" from publish_views in
## godot_sdl.cpp): shows that part of CBN's frame over the view, so the window keeps its curses look.

var terminal: CbnTerminal
var _v := {}


func _ready() -> void:
	mouse_filter = MOUSE_FILTER_IGNORE
	texture_filter = TEXTURE_FILTER_NEAREST  # CBN's pixels, as CbnTerminal draws them
	resized.connect(queue_redraw)


func set_view(view: Dictionary) -> void:
	_v = view
	queue_redraw()


func _rect() -> Rect2:
	var rc: Array = _v.get("rect", [0, 0, 0, 0])
	var sc: Array = _v.get("screen", [1, 1])
	var k := size / Vector2(maxf(sc[0], 1), maxf(sc[1], 1))
	return Rect2(rc[0] * k.x, rc[1] * k.y, rc[2] * k.x, rc[3] * k.y)


func covers(pos: Vector2) -> bool:
	return _rect().has_point(pos)


func _draw() -> void:
	var tex := terminal.get_screen_texture() if terminal != null else RID()
	if _v.is_empty() or not tex.is_valid():
		return
	var rc: Array = _v.rect
	# The frame texture is CBN's display buffer: "rect" is in its pixels already.
	RenderingServer.canvas_item_add_texture_rect_region(get_canvas_item(), _rect(), tex,
			Rect2(rc[0], rc[1], rc[2], rc[3]))
