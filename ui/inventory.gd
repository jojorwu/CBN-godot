extends "res://ui/view.gd"
## Inventory and every item picker CBN builds on inventory_selector (wield, wear, drop, eat, apply...):
## view "inventory" from cbn_patched/inventory_ui.cpp. Columns on the left as CBN lays them out, the
## selected item's description on the right, mode and filter at the bottom. CBN keeps the input; items are
## mouse targets.

const L10n := preload("res://ui/l10n.gd")
const Rich := preload("res://ui/rich.gd")

const BG := Color("17130f")
const FRAME := Color("5c4b36")
const ACTIVE_FRAME := Color("a8844a")
const GOLD := Color("c9a35a")
const TEXT := Color("d0cabc")
const DIM := Color("6d6355")
const SEL_BG := Color(0.43, 0.33, 0.19, 0.85)

var _v := {}
var _font: SystemFont
var _details: RichTextLabel
var _fs := 16
var _lh := 20.0


func _ready() -> void:
	mouse_filter = MOUSE_FILTER_IGNORE
	set_anchors_preset(PRESET_FULL_RECT)
	_font = SystemFont.new()
	_font.font_names = PackedStringArray(["DejaVu Sans Mono", "Consolas", "Liberation Mono", "monospace"])
	_details = RichTextLabel.new()
	_details.bbcode_enabled = true
	_details.scroll_active = false
	_details.clip_contents = true
	_details.mouse_filter = MOUSE_FILTER_IGNORE
	_details.add_theme_font_override("normal_font", _font)
	_details.add_theme_color_override("default_color", TEXT)
	add_child(_details)
	resized.connect(_layout)


func set_view(view: Dictionary) -> void:
	_v = view
	_details.text = view.get("details", "")
	_layout()


func _m() -> float:
	return _lh * 0.8


func _top() -> float:
	return _m() + _lh * 2.6


func _bottom() -> float:
	return size.y - _m() - _lh * 1.8


func _list_rect() -> Rect2:
	return Rect2(_m(), _top(), (size.x - _m() * 2) * 0.6, _bottom() - _top())


func _details_rect() -> Rect2:
	var l := _list_rect()
	var x := l.end.x + _lh * 0.5
	return Rect2(x, l.position.y, size.x - _m() - x, l.size.y)


func _layout() -> void:
	_fs = clampi(int(size.y / 50.0), 12, 26)
	_lh = _fs * 1.35
	_details.add_theme_font_size_override("normal_font_size", _fs)
	var d := _details_rect().grow(-_lh * 0.5)
	_details.position = d.position
	_details.size = d.size
	queue_redraw()


func _draw() -> void:
	_clear_hits()
	if _v.is_empty():
		return
	draw_rect(Rect2(Vector2.ZERO, size), BG)
	var base := _lh * 0.75
	var full_w := size.x - _m() * 2
	# Header: title and hint left, weight/volume right.
	var stats: Array = _v.get("stats", [])
	var stats_w := 0.0
	for i in stats.size():
		var sw := Rich.width(_font, _fs, stats[i])
		stats_w = maxf(stats_w, sw)
	for i in stats.size():
		Rich.draw(self, _font, _fs, Vector2(size.x - _m() - stats_w, _m() + i * _lh + base), stats[i])
	Rich.draw(self, _font, _fs, Vector2(_m(), _m() + base), _v.title, full_w - stats_w - _lh, GOLD)
	if _v.hint != "":
		Rich.draw(self, _font, _fs, Vector2(_m(), _m() + _lh + base), _v.hint, full_w - stats_w - _lh)

	var list := _list_rect()
	draw_rect(_details_rect(), FRAME, false, 1.0)
	var cols: Array = _v.get("columns", [])
	if cols.is_empty():
		draw_rect(list, FRAME, false, 1.0)
	var gap := _lh * 0.5
	var cw := (list.size.x - gap * maxi(cols.size() - 1, 0)) / maxi(cols.size(), 1)
	for i in cols.size():
		var r := Rect2(list.position.x + i * (cw + gap), list.position.y, cw, list.size.y)
		draw_rect(r, ACTIVE_FRAME if cols[i].active else FRAME, false, 1.0)
		_draw_column(r.grow(-_lh * 0.4), cols[i], base)

	# Footer: filter on the left, navigation mode in the middle.
	var fy := size.y - _m() - _lh * 1.2
	draw_line(Vector2(_m(), fy - _lh * 0.3), Vector2(size.x - _m(), fy - _lh * 0.3), FRAME)
	var filter: String = _v.get("filter", "")
	var ftext := "[%s] %s" % [_v.filter_key, L10n.t("Filter")]
	if filter != "" or _v.filtering:
		ftext += ": " + filter + ("_" if _v.filtering else "")
	draw_string(_font, Vector2(_m(), fy + base), ftext, HORIZONTAL_ALIGNMENT_LEFT, full_w * 0.45, _fs,
			GOLD if _v.filtering else TEXT)
	var footer: String = _v.get("footer", "")
	if footer != "":
		var w := Rich.width(_font, _fs, footer)
		Rich.draw(self, _font, _fs, Vector2(_m() + (full_w - w) / 2 + full_w * 0.1, fy + base), footer)


func _draw_column(r: Rect2, col: Dictionary, base: float) -> void:
	var rows: Array = col.rows
	var fit := maxi(int(r.size.y / _lh) - (1 if col.page != "" else 0), 1)
	var sel := -1
	for i in rows.size():
		if rows[i].get("sel", false):
			sel = i
	var first: int = clampi(int(sel - fit / 2.0), 0, maxi(rows.size() - fit, 0)) if sel >= 0 and rows.size() > fit else 0
	# Right-hand cells: one width per cell index across the visible rows.
	var widths := []
	for row in rows:
		var cells: Array = row.cells
		for c in range(1, cells.size()):
			while widths.size() < c:
				widths.append(0.0)
			widths[c - 1] = maxf(widths[c - 1], Rich.width(_font, _fs, cells[c]))
	var gap := _font.get_string_size("  ", HORIZONTAL_ALIGNMENT_LEFT, -1, _fs).x
	var right_w := 0.0
	for w in widths:
		right_w += w + gap
	var letter_w := _font.get_string_size("a ", HORIZONTAL_ALIGNMENT_LEFT, -1, _fs).x

	for i in range(first, mini(first + fit, rows.size())):
		var row: Dictionary = rows[i]
		var y := r.position.y + (i - first) * _lh
		var cells: Array = row.cells
		if row.cat:
			var cat_name := Rich.plain(cells[0]) if not cells.is_empty() else ""
			draw_string(_font, Vector2(r.position.x, y + base), cat_name.to_upper(), HORIZONTAL_ALIGNMENT_LEFT,
					r.size.x - right_w, _fs, GOLD)
			_draw_cells(cells, widths, r, y + base, gap, DIM)
			continue
		var selected: bool = row.get("sel", false)
		_add_hit(Rect2(r.position.x - _lh * 0.15, y, r.size.x + _lh * 0.3, _lh), "inv:%s:%d" % [col.id, int(row.i)])
		if selected:
			draw_rect(Rect2(r.position.x - _lh * 0.15, y, r.size.x + _lh * 0.3, _lh), SEL_BG)
		var x := r.position.x
		if row.invlet != "":
			draw_string(_font, Vector2(x, y + base), row.invlet, HORIZONTAL_ALIGNMENT_LEFT, -1, _fs,
					Color(row.invlet_color))
		x += letter_w
		if row.mark != "":
			draw_string(_font, Vector2(x, y + base), row.mark, HORIZONTAL_ALIGNMENT_LEFT, -1, _fs,
					Color("8fd45a") if row.mark != "-" else DIM)
			x += letter_w
		var tint := Color.WHITE if selected else Rich.NO_TINT
		if row.denial != "":
			var dw := minf(_font.get_string_size(row.denial, HORIZONTAL_ALIGNMENT_LEFT, -1, _fs).x, r.size.x * 0.45)
			draw_string(_font, Vector2(r.end.x - dw, y + base), row.denial, HORIZONTAL_ALIGNMENT_LEFT, dw, _fs,
					Color("d2483a"))
			Rich.draw(self, _font, _fs, Vector2(x, y + base), cells[0], r.end.x - dw - gap - x, tint)
			continue
		if not cells.is_empty():
			Rich.draw(self, _font, _fs, Vector2(x, y + base), cells[0], r.end.x - right_w - x, tint)
		_draw_cells(cells, widths, r, y + base, gap, null, tint)
	if col.page != "":
		draw_string(_font, Vector2(r.position.x, r.end.y - _lh * 0.25), col.page, HORIZONTAL_ALIGNMENT_LEFT, -1,
				_fs, DIM)


## Cells after the first, right-aligned in their own columns.
func _draw_cells(cells: Array, widths: Array, r: Rect2, baseline: float, gap: float, color, tint := Rich.NO_TINT) -> void:
	var x := r.end.x
	for c in range(cells.size() - 1, 0, -1):
		var w: float = widths[c - 1]
		var tw := Rich.width(_font, _fs, cells[c])
		if color != null:
			draw_string(_font, Vector2(x - tw, baseline), Rich.plain(cells[c]), HORIZONTAL_ALIGNMENT_LEFT, -1, _fs, color)
		else:
			Rich.draw(self, _font, _fs, Vector2(x - tw, baseline), cells[c], -1, tint)
		x -= w + gap
