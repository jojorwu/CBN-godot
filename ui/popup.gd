extends "res://ui/view.gd"
## CBN list menus (uilist, view "uilist" from cbn_patched/ui.cpp) and question/message popups
## (query_popup, view "popup" from cbn_patched/popup.cpp), drawn where CBN draws them, in the style of
## the construction and crafting menus. CBN keeps the input; rows and buttons are mouse targets. A menu
## with a callback keeps CBN's exact place and leaves its padding (the callback's panel) to CBN's frame.

const Rich := preload("res://ui/rich.gd")

const BG := Color("17130f")
const FRAME := Color("8a6d3b")
const GOLD := Color("e0c070")
const TITLE := Color("f0dcb0")
const SEL_BG := Color(0.43, 0.33, 0.19, 0.9)
const DIM := Color("8f887a")

var _v := {}
var _font: SystemFont
var _desc: RichTextLabel
var _rect := Rect2()  # where the last _draw() drew


func _ready() -> void:
	mouse_filter = MOUSE_FILTER_IGNORE
	set_anchors_preset(PRESET_FULL_RECT)
	_font = SystemFont.new()
	_font.font_names = PackedStringArray(["DejaVu Sans Mono", "Consolas", "Liberation Mono", "monospace"])
	_desc = RichTextLabel.new()
	_desc.bbcode_enabled = true
	_desc.scroll_active = false
	_desc.clip_contents = true
	_desc.mouse_filter = MOUSE_FILTER_IGNORE
	_desc.add_theme_font_override("normal_font", _font)
	add_child(_desc)
	resized.connect(queue_redraw)


func set_view(view: Dictionary) -> void:
	_v = view
	queue_redraw()


## CBN pixels -> this control.
func _scale() -> Vector2:
	var sc: Array = _v.get("screen", [1, 1])
	return size / Vector2(maxf(sc[0], 1), maxf(sc[1], 1))


func covers(pos: Vector2) -> bool:
	return _rect.has_point(pos)


func _draw() -> void:
	_clear_hits()
	_rect = Rect2()
	if _v.is_empty():
		return
	var k := _scale()
	var rc: Array = _v.rect
	var r := Rect2(rc[0] * k.x, rc[1] * k.y, rc[2] * k.x, rc[3] * k.y)
	var pad: Array = _v.get("pad", [0, 0])
	r.position.x += pad[0] * _v.cell[0] * k.x
	r.size.x -= (pad[0] + pad[1]) * _v.cell[0] * k.x
	# A bit larger than CBN's window, around its center: the monospace font is narrower than CBN's cells.
	# Not with a callback: its panel is drawn by CBN next to the list (or around the window).
	var zoom := 1.0 if _v.get("callback", false) else minf(1.3, minf(size.x / maxf(r.size.x, 1), size.y / maxf(r.size.y, 1)))
	var center := r.get_center()
	r.size *= zoom
	r.position = (center - r.size / 2).clamp(Vector2.ZERO, (size - r.size).max(Vector2.ZERO))
	_rect = r
	var lh: float = _v.cell[1] * k.y * zoom
	var cw: float = _v.cell[0] * k.x * zoom
	var fs := maxi(int(lh * 0.78), 8)
	var base := lh * 0.8  # baseline inside a line

	draw_rect(r, BG)
	draw_rect(r, FRAME, false, maxf(1.0, k.y))
	draw_rect(r.grow(-3 * k.y), Color(FRAME, 0.35), false, 1.0)

	var x := r.position.x + cw * 2
	var w := r.size.x - cw * 4
	var y := r.position.y + lh
	var title: String = _v.get("title", "")
	if title != "":  # chip on the top border, as the HUD panels
		var tw := Rich.width(_font, fs, title) + cw * 2
		var chip := Rect2(r.position.x + cw, r.position.y - lh * 0.5, minf(tw, r.size.x - cw * 2), lh)
		draw_rect(chip, Color("2a2116"))
		draw_rect(chip, FRAME, false, 1.0)
		Rich.draw(self, _font, fs, chip.position + Vector2(cw, base), title, chip.size.x - cw * 2, TITLE)

	var text: String = _v.get("text", "")
	if text != "":
		for line in text.split("\n"):
			Rich.draw(self, _font, fs, Vector2(x, y + base), line, w)
			y += lh
		draw_line(Vector2(r.position.x + cw, y + lh * 0.5), Vector2(r.end.x - cw, y + lh * 0.5), Color(FRAME, 0.7))
		y += lh

	if _v.kind == "popup":
		_draw_buttons(x, w, r.end.y - lh * 2, lh, cw, fs, base)
		_desc.visible = false
		return

	var category: String = _v.get("category", "")
	if category != "":
		draw_string(_font, Vector2(x, y + base), "‹ %s ›" % category, HORIZONTAL_ALIGNMENT_LEFT, w, fs, GOLD)
		y += lh
	if _v.get("more_above", false):
		draw_string(_font, Vector2(r.end.x - cw * 3, y + base), "▲", HORIZONTAL_ALIGNMENT_LEFT, -1, fs, DIM)
	for row in _v.rows:
		if row.enabled:
			_add_hit(Rect2(r.position.x + cw, y, r.size.x - cw * 2, lh), "row:%d" % int(row.id))
		if row.selected:
			draw_rect(Rect2(r.position.x + cw, y, r.size.x - cw * 2, lh), SEL_BG)
		if row.key != "":
			draw_string(_font, Vector2(x, y + base), row.key, HORIZONTAL_ALIGNMENT_LEFT, -1, fs,
					GOLD if row.enabled else DIM)
		var right_w := Rich.width(_font, fs, row.right) if row.right != "" else 0.0
		var tint := Color.WHITE if row.selected else Rich.NO_TINT
		Rich.draw(self, _font, fs, Vector2(x + cw * 2, y + base), row.text, w - cw * 3 - right_w, tint)
		if right_w > 0:
			Rich.draw(self, _font, fs, Vector2(x + w - right_w, y + base), row.right, right_w, tint)
		y += lh
	y = maxf(y, r.position.y + lh * (1 + int(_v.get("vmax", 0))))
	if _v.get("more_below", false):
		draw_string(_font, Vector2(r.end.x - cw * 3, y - lh + base), "▼", HORIZONTAL_ALIGNMENT_LEFT, -1, fs, DIM)

	var desc: String = _v.get("desc", "")
	_desc.visible = desc != ""
	if desc != "":
		draw_line(Vector2(r.position.x + cw, y + lh * 0.5), Vector2(r.end.x - cw, y + lh * 0.5), Color(FRAME, 0.7))
		_desc.position = Vector2(x, y + lh)
		_desc.size = Vector2(w, maxf(r.end.y - y - lh * 1.5, lh))
		_desc.add_theme_font_size_override("normal_font_size", fs)
		_desc.text = desc

	var filter: String = _v.get("filter", "")
	if filter != "" or _v.get("filtering", false):
		var f := "‹ %s%s ›" % [filter, "_" if _v.filtering else ""]
		draw_rect(Rect2(r.position.x + cw, r.end.y - lh * 0.5, _font.get_string_size(f, HORIZONTAL_ALIGNMENT_LEFT, -1, fs).x + cw, lh), BG)
		draw_string(_font, Vector2(r.position.x + cw * 1.5, r.end.y - lh * 0.5 + base), f, HORIZONTAL_ALIGNMENT_LEFT,
				-1, fs, GOLD)


func _draw_buttons(x: float, w: float, y: float, lh: float, cw: float, fs: int, base: float) -> void:
	var buttons: Array = _v.get("buttons", [])
	if buttons.is_empty():
		return
	var widths := []
	var total := 0.0
	for b in buttons:
		var bw := Rich.width(_font, fs, b.text) + cw * 2
		widths.append(bw)
		total += bw + cw
	var bx := x + maxf((w - total + cw) / 2, 0)
	for i in buttons.size():
		var b: Dictionary = buttons[i]
		var box := Rect2(bx, y, widths[i], lh * 1.2)
		_add_hit(box, "button:%d" % i)
		draw_rect(box, SEL_BG if b.selected else Color("2a2116"))
		draw_rect(box, GOLD if b.selected else FRAME, false, 1.0)
		Rich.draw(self, _font, fs, Vector2(bx + cw, y + base + lh * 0.1), b.text, widths[i] - cw * 2,
				Color.WHITE if b.selected else Rich.NO_TINT)
		bx += widths[i] + cw
