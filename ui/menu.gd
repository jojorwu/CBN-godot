extends "res://ui/view.gd"

const L10n := preload("res://ui/l10n.gd")
## Construction and crafting menus (views "construction" and "crafting" from cbn_patched/construction.cpp
## and crafting_gui.cpp): tabs, the list on the left, details on the right, key hints at the bottom.
## CBN keeps the menu logic and input; this draws its state. Rows and tabs are mouse targets.

const BG := Color("17130f")
const FRAME := Color("5c4b36")
const TAB := Color("c9a35a")
const TAB_SEL_BG := Color("6e5530")
const TAB_SEL := Color("f3e3c0")
const SUB_DIM := Color("6d6355")
const TEXT := Color("d0cabc")
const SEL_BG := Color(0.43, 0.33, 0.19, 0.85)
const NEW_COLOR := Color("8fd45a")

var _v := {}
var _details: RichTextLabel
var _hints: RichTextLabel
var _font: SystemFont
var _fs := 16
var _lh := 20.0


func _ready() -> void:
	mouse_filter = MOUSE_FILTER_IGNORE
	set_anchors_preset(PRESET_FULL_RECT)
	_font = SystemFont.new()
	_font.font_names = PackedStringArray(["DejaVu Sans Mono", "Consolas", "Liberation Mono", "monospace"])
	_details = _rich()
	_hints = _rich()
	resized.connect(_layout)


func _rich() -> RichTextLabel:
	var r := RichTextLabel.new()
	r.bbcode_enabled = true
	r.scroll_active = false
	r.clip_contents = true
	r.mouse_filter = MOUSE_FILTER_IGNORE
	r.add_theme_font_override("normal_font", _font)
	r.add_theme_color_override("default_color", TEXT)
	add_child(r)
	return r


func set_view(view: Dictionary) -> void:
	_v = view
	var head := ""
	if view.get("kind", "") == "crafting":  # can-craft state and hidden recipes on top of the details
		head = " ".join(PackedStringArray([view.status, view.hidden])).strip_edges()
	_details.text = (head + "\n\n" if head != "" else "") + view.get("details", "")
	var keys := PackedStringArray()
	for k in view.get("keys", []):
		if k[1] == "LEFT":  # shortcut: arrows assumed bound (CBN default), the list gives h/l first
			keys.append("[color=#e0c070][lb]←/→][/color] %s" % L10n.t("Tab"))
			continue
		if k[1] == "RIGHT":
			continue
		var label: String = "Filter" if k[1] == "FILTER" and _crafting() else KEY_LABELS.get(k[1], k[1])
		keys.append("[color=#e0c070][lb]%s][/color] %s" % [_key_name(k[0]), L10n.t(label)])
	_hints.text = "    ".join(keys)
	_layout()


const KEY_LABELS := {
	"FILTER": "Search", "RESET_FILTER": "Reset filter",
	"TOGGLE_UNAVAILABLE_CONSTRUCTIONS": "Hide unavailable", "SHOW_UNAVAILABLE": "Show unavailable",
	"TOGGLE_FAVORITE": "Favorite", "HELP_KEYBINDINGS": "Keys", "CONFIRM": "Craft", "CYCLE_BATCH": "Batch",
}


## CBN key names as in the mockups: arrows as symbols, RETURN kept.
func _key_name(k: String) -> String:
	return {"LEFT": "←", "RIGHT": "→", "UP": "↑", "DOWN": "↓"}.get(k, k)


func _crafting() -> bool:
	return _v.get("kind", "") == "crafting"


# Layout: margin, header (2 lines), two framed panels, hints.
func _layout() -> void:
	_fs = clampi(int(size.y / 50.0), 12, 26)
	_lh = _fs * 1.35
	for r in [_details, _hints]:
		r.add_theme_font_size_override("normal_font_size", _fs)
	var right := _right_panel().grow(-_lh * 0.5)
	_details.position = right.position
	_details.size = right.size
	_hints.position = Vector2(_m() + _lh * 0.3, size.y - _m() - _lh * 1.4)
	_hints.size = Vector2(size.x - _m() * 2, _lh * 1.5)
	queue_redraw()


func _m() -> float:
	return _lh * 0.8


func _body_top() -> float:
	return _m() + _lh * 2.4


func _body_bottom() -> float:
	return size.y - _m() - _lh * 1.8


func _left_panel() -> Rect2:
	var w := (size.x - _m() * 2) * 0.38
	return Rect2(_m(), _body_top(), w, _body_bottom() - _body_top())


func _right_panel() -> Rect2:
	var l := _left_panel()
	var x := l.end.x + _lh * 0.5
	return Rect2(x, l.position.y, size.x - _m() - x, l.size.y)


func _text(pos: Vector2, s: String, color: Color, w := -1.0, align := HORIZONTAL_ALIGNMENT_LEFT) -> void:
	draw_string(_font, pos + Vector2(0, _fs), s, align, w, _fs, color)


func _width(s: String) -> float:
	return _font.get_string_size(s, HORIZONTAL_ALIGNMENT_LEFT, -1, _fs).x


## Tab labels in a row from x; the selected one boxed. Scrolls so the selected tab is visible.
func _tabs(y: float, labels: Array, selected: int, color: Color, sel_color: Color, sel_bg: Color,
		target: String, dim := []) -> void:
	var gap := _width("  ")
	var max_x := size.x - _m() - _width("  ")
	var first := 0
	while first < selected:
		var w := 0.0
		for i in range(first, selected + 1):
			w += _width(labels[i]) + gap
		if _m() + w <= max_x * 0.75:
			break
		first += 1
	var x := _m() + _lh * 0.4
	if first > 0:
		_text(Vector2(_m() - _width("<"), y), "<", TEXT)
	for i in range(first, labels.size()):
		var s: String = labels[i]
		var w := _width(s)
		if x + w > max_x:
			_text(Vector2(max_x, y), ">", TEXT)
			break
		_add_hit(Rect2(x - _fs * 0.3, y + _fs * 0.05, w + _fs * 0.6, _lh * 0.95), "%s:%d" % [target, i])
		if i == selected:
			draw_rect(Rect2(x - _fs * 0.3, y + _fs * 0.05, w + _fs * 0.6, _lh * 0.95), sel_bg)
		var c: Color = sel_color if i == selected else (SUB_DIM if i < dim.size() and dim[i] else color)
		_text(Vector2(x, y), s, c)
		x += w + gap * 1.5


func _draw() -> void:
	_clear_hits()
	if _v.is_empty():
		return
	draw_rect(Rect2(Vector2.ZERO, size), BG)
	var y1 := _m()
	var y2 := _m() + _lh * 1.1
	var right_w := size.x - _m() * 2 - _lh * 0.4
	if _crafting():
		_tabs(y1, _v.tabs, int(_v.tab), TAB, TAB_SEL, TAB_SEL_BG, "tab")
		var names := []
		var empty := []
		for st in _v.subtabs:
			names.append(st.name)
			empty.append(st.empty)
		_tabs(y2, names, int(_v.subtab), Color("b39a70"), TAB, Color(0, 0, 0, 0), "subtab", empty)
	else:
		_tabs(y1, _v.tabs, int(_v.tab), TAB, TAB_SEL, TAB_SEL_BG, "tab")
		if _v.speed != "":
			_text(Vector2(_m() + _lh * 0.4, y2), _v.speed, Color(_v.speed_color))
		var total := "%s %d" % [L10n.t("Total in category:"), int(_v.total)]
		_text(Vector2(_m(), y2), total, TAB, right_w, HORIZONTAL_ALIGNMENT_RIGHT)
	if _v.filter != "":
		var f := "%s %s" % [L10n.t("Filter:"), _v.filter]
		_text(Vector2(_m(), y1), f, Color("e0c070"), right_w, HORIZONTAL_ALIGNMENT_RIGHT)

	var left := _left_panel()
	var right := _right_panel()
	draw_rect(left, FRAME, false, 1.0)
	draw_rect(right, FRAME, false, 1.0)
	draw_line(Vector2(_m(), _body_bottom() + _lh * 0.6), Vector2(size.x - _m(), _body_bottom() + _lh * 0.6), FRAME)
	_draw_list(left.grow(-_lh * 0.4))


## CBN sends the rows it shows (offset..); draw as many as fit, keeping the selection in view.
func _draw_list(r: Rect2) -> void:
	var rows: Array = _v.rows
	var sel := int(_v.selected) - int(_v.offset)
	var fit := maxi(int(r.size.y / _lh), 1)
	var first: int = clampi(int(sel - fit / 2.0), 0, maxi(rows.size() - fit, 0)) if rows.size() > fit else 0
	var new_label: String = _v.get("new_label", "")
	var new_w := _width(new_label)
	for i in range(first, mini(first + fit, rows.size())):
		var row: Dictionary = rows[i]
		var y := r.position.y + (i - first) * _lh
		var name_w := r.size.x
		_add_hit(Rect2(r.position.x - _lh * 0.15, y, r.size.x + _lh * 0.3, _lh), "row:%d" % (int(_v.offset) + i))
		if i == sel:
			draw_rect(Rect2(r.position.x - _lh * 0.15, y, r.size.x + _lh * 0.3, _lh), SEL_BG)
		if row.get("new", false):
			_text(Vector2(r.position.x, y + _lh * 0.1), new_label, NEW_COLOR, r.size.x, HORIZONTAL_ALIGNMENT_RIGHT)
			name_w -= new_w + _width(" ")
		var c := Color(row.color)
		if i == sel:
			c = c.lightened(0.25)
		_text(Vector2(r.position.x, y + _lh * 0.1), row.name, c, name_w)
	var count := int(_v.count)
	if count > fit:  # scrollbar
		var bar_h := maxf(r.size.y * fit / count, _lh)
		var pos := (r.size.y - bar_h) * clampf(float(_v.selected) / maxi(count - 1, 1), 0, 1)
		draw_rect(Rect2(r.end.x + _lh * 0.25, r.position.y + pos, 3, bar_h), FRAME)
