extends Control

const L10n := preload("res://ui/l10n.gd")
## Loading screen: CBN's loading image (from the world's mods) with progress, stage dots and a time
## estimate. Shown while CBN loads a world's data; stays on "done" until the game idles (world loaded).

const GOLD := Color("d9b26a")
const TEXT := Color("d8d2c4")
const DIM := Color("8a8478")
const STAGES := ["Mods", "Items", "World map", "Monsters", "Recipes", "Done"]
const TITLES := ["Loading mods", "Processing items", "Building the world map", "Processing monsters",
		"Processing recipes", "Loading the world"]
# Finalizing entries (cbn_patched/init.cpp, finalize_loaded_data) where a stage starts: items...,
# overmap terrain from "Overmap land use codes" (15), monsters from "Monster types" (25), recipes
# from "Constructions" (29).
const FINALIZE_STAGES := [[29, 4], [25, 3], [15, 2], [0, 1]]

var active := false  # shown (live view or the done state)
var _live := false   # CBN's loading_ui exists
var _view := {}
var _progress := 0.0
var _stage := 0
var _start := 0
var _done_at := 0
var _done_top := -1
var _image_path := ""
var _image: Texture2D


func _ready() -> void:
	mouse_filter = MOUSE_FILTER_IGNORE
	set_anchors_preset(PRESET_FULL_RECT)


func set_view(view) -> void:
	if view == null:
		if _live:  # loading_ui finished: the world itself loads now, without progress
			_live = false
			_done_at = Time.get_ticks_msec()
			_done_top = -1
			_stage = STAGES.size() - 1
			_progress = 1.0
			queue_redraw()
		return
	if not active:
		active = true
		_start = Time.get_ticks_msec()
		_progress = 0.0
	_live = true
	_view = view
	var count := maxi(int(view.count), 1)
	var at := minf((int(view.index) + float(view.sub)) / count, 1.0)
	var p := 0.0
	match view.phase:
		"files":
			_stage = 0
			p = 0.7 * at
		"finalize":
			for s in FINALIZE_STAGES:
				if int(view.index) >= s[0]:
					_stage = s[1]
					break
			p = 0.7 + 0.25 * at
		_:
			_stage = 4
			p = 0.95 + 0.05 * at
	_progress = maxf(_progress, p)  # the second "files" pass starts at 0 again
	if view.image != _image_path:
		_image_path = view.image
		var img: Image = Image.load_from_file(_image_path) if _image_path != "" else null
		_image = ImageTexture.create_from_image(img) if img else null
	queue_redraw()


## After loading_ui: the world loads without progress. The screen goes once CBN shows another window
## (character creation, a popup, the game screen) or the game runs; a minute at most.
func update_done(top_seq: int, in_game: bool) -> void:
	if not active or _live:
		return
	if _done_top < 0:
		_done_top = top_seq
	if in_game or top_seq != _done_top or Time.get_ticks_msec() - _done_at > 60000:
		active = false
		_image = null
		_image_path = ""


func _draw() -> void:
	var s := size
	draw_rect(Rect2(Vector2.ZERO, s), Color.BLACK)
	if _image:
		# Cover the whole screen, centered; the overhanging side is cropped (draw_texture_rect_region).
		var img := Vector2(_image.get_size())
		var zoom := maxf(s.x / img.x, s.y / img.y)
		var src := Rect2((img - s / zoom) / 2, s / zoom)
		draw_texture_rect_region(_image, Rect2(Vector2.ZERO, s), src)
	# Darken the bottom for the text.
	var g0 := s.y * 0.62
	draw_polygon(PackedVector2Array([Vector2(0, g0), Vector2(s.x, g0), s, Vector2(0, s.y)]),
			PackedColorArray([Color(0, 0, 0, 0), Color(0, 0, 0, 0), Color(0, 0, 0, 0.92), Color(0, 0, 0, 0.92)]))

	var font := get_theme_default_font()
	var k := clampf(s.y / 820.0, 0.75, 2.0)
	var fs := int(14 * k)
	var x0 := s.x * 0.14
	var x1 := s.x * 0.86
	var y := s.y - 112 * k

	draw_string(font, Vector2(x0, y), L10n.t(TITLES[_stage]), HORIZONTAL_ALIGNMENT_LEFT, -1, int(18 * k), GOLD)
	if _live and int(_view.count) > 0:
		var counter := "%d / %d" % [mini(int(_view.index) + 1, int(_view.count)), int(_view.count)]
		draw_string(font, Vector2(x0, y), counter, HORIZONTAL_ALIGNMENT_RIGHT, x1 - x0, fs, TEXT)

	# Progress bar
	var bar := Rect2(x0, y + 10 * k, x1 - x0, 16 * k)
	draw_rect(bar, Color(0.08, 0.07, 0.05, 0.9))
	draw_rect(Rect2(bar.position, Vector2(bar.size.x * _progress, bar.size.y)), Color("c9963f"))
	draw_rect(bar, GOLD, false, maxf(1.0, k))
	var pct := "%d%%" % int(_progress * 100)
	draw_string(font, Vector2(bar.position.x, bar.end.y - 3 * k), pct, HORIZONTAL_ALIGNMENT_CENTER,
			bar.size.x, int(11 * k), Color("2a2116") if _progress > 0.5 else TEXT)

	# What is loading, time left
	var line_y := bar.end.y + 22 * k
	if _live:
		var what: String = "%s  —  %s…" % [_view.entry, String(_view.context).to_lower()] if _view.entry != "" \
				else String(_view.context) + "…"
		draw_string(font, Vector2(x0, line_y), what, HORIZONTAL_ALIGNMENT_LEFT, (x1 - x0) * 0.8, fs, TEXT)
		var elapsed := (Time.get_ticks_msec() - _start) / 1000.0
		if _progress > 0.05 and elapsed > 1.0:
			var left := ceili(elapsed * (1.0 - _progress) / _progress)
			draw_string(font, Vector2(x0, line_y), "~ %d %s" % [left, L10n.t("sec")],
					HORIZONTAL_ALIGNMENT_RIGHT, x1 - x0, int(12 * k), DIM)

	# Stage dots
	var dot_y := line_y + 26 * k
	draw_line(Vector2(x0, dot_y), Vector2(x1, dot_y), Color(GOLD, 0.45), maxf(1.0, k))
	for i in STAGES.size():
		var p := Vector2(lerpf(x0, x1, float(i) / (STAGES.size() - 1)), dot_y)
		var r := 6 * k
		draw_circle(p, r, Color.BLACK)
		if i <= _stage:
			draw_circle(p, r - 1.5 * k, GOLD if i == _stage else Color(GOLD, 0.6))
		draw_arc(p, r, 0, TAU, 24, GOLD, maxf(1.0, k), true)
		draw_string(font, p + Vector2(-60 * k, 22 * k), L10n.t(STAGES[i]), HORIZONTAL_ALIGNMENT_CENTER,
				120 * k, int(12 * k), GOLD if i == _stage else DIM)

	if _live and _view.author != "":
		draw_string(font, Vector2(0, s.y - 6 * k), L10n.t("by %s") % _view.author, HORIZONTAL_ALIGNMENT_RIGHT,
				s.x - 8 * k, int(11 * k), DIM)


func _process(_delta: float) -> void:
	if visible and _live:
		queue_redraw()  # time estimate
