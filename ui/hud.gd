extends Control

const L10n := preload("res://ui/l10n.gd")
## In-game HUD over the map: health panel (body figure, needs, weapon, load), round minimap and the
## message log. Data: CbnGame.ui_state (cbn_ui_data.cpp). Shown while the game screen is CBN's top window.

const GOLD := Color("c9a35a")
const FRAME := Color("8a6d3b")
const BG := Color(0.09, 0.075, 0.055, 0.92)
const TEXT := Color("d8d2c4")
const DIM := Color("8f887a")
const GREEN := Color("6fbf4a")

var has_data := false
var _st := {}
var _minimap: ImageTexture
var _log: RichTextLabel
var _k := 1.0


func _ready() -> void:
	mouse_filter = MOUSE_FILTER_IGNORE
	set_anchors_preset(PRESET_FULL_RECT)
	texture_filter = TEXTURE_FILTER_NEAREST
	_log = RichTextLabel.new()
	_log.bbcode_enabled = true
	_log.scroll_following = true
	_log.mouse_filter = MOUSE_FILTER_IGNORE
	_log.add_theme_color_override("default_color", TEXT)
	add_child(_log)
	resized.connect(_layout)


func set_state(st: Dictionary) -> void:
	has_data = st.get("enabled", false) and st.get("in_game", false)
	if not has_data:
		return
	_st = st
	if st.has("minimap"):
		if _minimap and _minimap.get_size() == Vector2(st.minimap.get_size()):
			_minimap.update(st.minimap)
		else:
			_minimap = ImageTexture.create_from_image(st.minimap)
	if st.has("messages"):
		_log.text = "\n".join(PackedStringArray(st.messages.slice(-30)))
	queue_redraw()


func _layout() -> void:
	_k = clampf(size.y / 820.0, 0.75, 2.0)
	var r := _log_rect()
	_log.position = r.position + Vector2(10, 26) * _k
	_log.size = r.size - Vector2(20, 34) * _k
	_log.add_theme_font_size_override("normal_font_size", int(12 * _k))
	queue_redraw()


func _log_rect() -> Rect2:
	return Rect2(12 * _k, size.y - 186 * _k, 396 * _k, 174 * _k)


func _draw() -> void:
	if not has_data:
		return
	_draw_health(Rect2(12 * _k, 12 * _k, 330 * _k, 384 * _k))
	_draw_minimap(Vector2(size.x - 118 * _k, 118 * _k), 96 * _k)
	_panel(_log_rect(), L10n.t("Messages"))


# --- drawing helpers -----------------------------------------------------------------------------

func _f() -> Font:
	return get_theme_default_font()


func _text(pos: Vector2, s: String, fs: float, color: Color, align := HORIZONTAL_ALIGNMENT_LEFT, w := -1.0) -> void:
	draw_string(_f(), pos, s, align, w, int(fs * _k), color)


func _panel(r: Rect2, title: String) -> void:
	draw_rect(r, BG)
	draw_rect(r, FRAME, false, maxf(1.0, _k))
	for c in [r.position, Vector2(r.end.x, r.position.y), Vector2(r.position.x, r.end.y), r.end]:
		draw_circle(c, 3 * _k, FRAME)
	var tw := _f().get_string_size(title, HORIZONTAL_ALIGNMENT_LEFT, -1, int(12 * _k)).x + 12 * _k
	var chip := Rect2(r.position + Vector2(8, -8) * _k, Vector2(tw, 17 * _k))
	draw_rect(chip, Color("2a2116"))
	draw_rect(chip, FRAME, false, maxf(1.0, _k))
	_text(chip.position + Vector2(6 * _k, 13 * _k), title, 12, Color("f0dcb0"))


## Bar with a fill fraction, or with a gradient and a marker.
func _bar(r: Rect2, frac: float, color: Color, gradient := PackedColorArray()) -> void:
	draw_rect(r, Color(1, 1, 1, 0.08))
	if gradient.is_empty():
		draw_rect(Rect2(r.position, Vector2(r.size.x * clampf(frac, 0, 1), r.size.y)), color)
		return
	var n := 24
	for i in n:
		var t := float(i) / (n - 1)
		var seg := t * (gradient.size() - 1)
		var c := gradient[int(seg)].lerp(gradient[mini(int(seg) + 1, gradient.size() - 1)], seg - int(seg))
		draw_rect(Rect2(r.position.x + r.size.x * i / n, r.position.y, r.size.x / n + 1, r.size.y), c)
	var mx := r.position.x + r.size.x * clampf(frac, 0, 1)
	draw_colored_polygon(PackedVector2Array([Vector2(mx - 4 * _k, r.position.y - 3 * _k),
			Vector2(mx + 4 * _k, r.position.y - 3 * _k), Vector2(mx, r.end.y + 1)]), Color.WHITE)


## Label left, value right, bar below. Returns the y below it.
func _stat(x: float, y: float, w: float, label: String, value: String, value_color: Color, frac: float,
		bar_color: Color, gradient := PackedColorArray(), dot := Color.TRANSPARENT) -> float:
	var lx := x
	if dot.a > 0:
		draw_circle(Vector2(x + 4 * _k, y - 4 * _k), 4 * _k, dot)
		lx += 12 * _k
	_text(Vector2(lx, y), label, 11, TEXT)
	_text(Vector2(x, y), value, 11, value_color, HORIZONTAL_ALIGNMENT_RIGHT, w)
	_bar(Rect2(x, y + 6 * _k, w, 5 * _k), frac, bar_color, gradient)
	return y + 27 * _k


func _hp_color(hp: int, hp_max: int, broken: bool) -> Color:
	var f := float(hp) / maxf(hp_max, 1)
	if broken or hp <= 0:
		return Color("7a2a24")
	if f > 0.75:
		return GREEN
	if f > 0.5:
		return Color("d8c24a")
	if f > 0.25:
		return Color("e0893a")
	return Color("d2483a")


func _bar_text(key: String, fallback: String) -> Array:
	var b: Dictionary = _st.get(key, {})
	var s: String = b.get("text", "")
	return [s if s != "" else L10n.t(fallback), Color(b.get("color", "#c0c0c0")), float(b.get("frac", 0))]


# --- health panel --------------------------------------------------------------------------------

func _draw_health(r: Rect2) -> void:
	_panel(r, L10n.t("Health"))
	var parts := {}
	var worst := 1.0
	var notes := PackedStringArray()
	for p in _st.parts:
		parts[p.id] = p
		worst = minf(worst, float(p.hp) / maxf(p.max, 1))
		var flags := PackedStringArray()
		for f in ["broken", "bleeding", "infected", "bandaged", "disinfected"]:
			if p.get("bleed" if f == "bleeding" else f, false):
				flags.append(L10n.t(f))
		if not flags.is_empty():
			notes.append("%s: %s" % [String(p.name).capitalize(), ", ".join(flags)])
	_draw_body(Rect2(r.position + Vector2(18, 24) * _k, Vector2(118, 196) * _k), parts)

	var x := r.position.x + 155 * _k
	var w := r.end.x - x - 14 * _k
	var y := r.position.y + 32 * _k
	var status: String = "Healthy" if worst >= 0.95 else "Wounded" if worst >= 0.4 else "Badly wounded"
	var status_color: Color = GREEN if worst >= 0.95 else Color("e0893a") if worst >= 0.4 else Color("d2483a")
	_text(Vector2(x, y), L10n.t(status), 15, status_color)
	var sw := _f().get_string_size(L10n.t(status), HORIZONTAL_ALIGNMENT_LEFT, -1, int(15 * _k)).x
	_text(Vector2(x + sw + 12 * _k, y - 2 * _k), L10n.t("SAFE ON") if _st.safe else L10n.t("SAFE OFF"), 9,
			GREEN if _st.safe else Color("d2483a"))
	y += 18 * _k
	_text(Vector2(x, y), "; ".join(notes.slice(0, 2)), 9, DIM, HORIZONTAL_ALIGNMENT_LEFT, w)
	y += 24 * _k

	var temp := _bar_text("temp", "")
	y = _stat(x, y, w, L10n.t("Temperature"), temp[0], temp[1], temp[2], Color.WHITE,
			PackedColorArray([Color("4a7fd0"), Color("6fbf4a"), Color("d8c24a"), Color("d2483a")]), Color("6fbf4a"))
	_text(Vector2(x, y - 8 * _k), L10n.t("cold"), 8, DIM)
	_text(Vector2(x, y - 8 * _k), L10n.t("hot"), 8, DIM, HORIZONTAL_ALIGNMENT_RIGHT, w)
	y += 4 * _k
	y = _stat(x, y, w, L10n.t("Focus"), str(int(_st.focus)), Color("e8d9a8"), _st.focus / 100.0,
			Color("e8d9a8"), PackedColorArray(), Color("e8d9a8"))
	var pain := _bar_text("pain_text", "no pain")
	var pain_value: String = "%d · %s" % [int(_st.pain), pain[0]] if int(_st.pain) > 0 else pain[0]
	y = _stat(x, y, w, L10n.t("Pain"), pain_value, Color("e0893a"), pain[2], Color("e0893a"),
			PackedColorArray(), Color("e0893a"))
	var morale := int(_st.morale)
	var mood: String = "terrible" if morale <= -50 else "bad" if morale <= -10 else "neutral" if morale < 10 \
			else "good" if morale < 50 else "great"
	_stat(x, y, w, L10n.t("Mood"), L10n.t(mood), TEXT, (morale + 100) / 200.0, Color.WHITE,
			PackedColorArray([Color("d2483a"), Color("d8c24a"), Color("6fbf4a")]), Color("d8c24a"))

	# Needs: two columns under the figure
	var nx := r.position.x + 16 * _k
	var nw := (r.size.x - 48 * _k) / 2
	var ny := r.position.y + 250 * _k
	var cols := [["hunger", "Hunger", "fed", Color("e0a040")], ["thirst", "Thirst", "not thirsty", Color("5aa8e0")],
			["fatigue", "Fatigue", "rested", Color("a07ae0")], ["stamina", "Stamina", "", GREEN]]
	for i in cols.size():
		var c: Array = cols[i]
		var b := _bar_text(c[0], c[2])
		_stat(nx + (i % 2) * (nw + 16 * _k), ny + floorf(i / 2.0) * 27 * _k, nw, L10n.t(c[1]), b[0], b[1], b[2], c[3],
				PackedColorArray(), c[3])
	ny += 62 * _k
	draw_line(Vector2(nx, ny), Vector2(r.end.x - 16 * _k, ny), Color(FRAME, 0.6), maxf(1.0, _k))
	ny += 18 * _k
	_text(Vector2(nx, ny), L10n.t("Weapon:"), 10, DIM)
	_text(Vector2(nx + 60 * _k, ny), _st.weapon, 12, Color("f0e6d0"), HORIZONTAL_ALIGNMENT_LEFT, r.size.x - 90 * _k)
	ny += 16 * _k
	var dmg := PackedStringArray()
	for d in [["bash", "bash."], ["cut", "cut."], ["stab", "stab."]]:
		if int(_st[d[0]]) > 0:
			dmg.append("%d %s" % [int(_st[d[0]]), L10n.t(d[1])])
	var style := "%s %s" % [L10n.t("Style:"), _st.style]
	if not dmg.is_empty():
		style += "  ·  %s %s" % [L10n.t("damage"), ", ".join(dmg)]
	_text(Vector2(nx, ny), style, 9, DIM, HORIZONTAL_ALIGNMENT_LEFT, r.size.x - 32 * _k)
	ny += 22 * _k
	_stat(nx, ny, nw, L10n.t("Weight"), _st.weight, Color("a8d070"), _st.weight_frac, GREEN)
	_stat(nx + nw + 16 * _k, ny, nw, L10n.t("Volume"), _st.volume, Color("a8d070"), _st.volume_frac, GREEN)


## Front view: the character's right side is on the viewer's left.
func _draw_body(r: Rect2, parts: Dictionary) -> void:
	var u := r.size.x / 118.0
	var cx := r.position.x + r.size.x / 2
	var top := r.position.y
	var shapes := {
		"head": [Rect2(cx - 13 * u, top + 6 * u, 26 * u, 26 * u), Vector2(cx, top + 2 * u)],
		"torso": [Rect2(cx - 21 * u, top + 36 * u, 42 * u, 64 * u), Vector2(cx, top + 72 * u)],
		"arm_r": [Rect2(cx - 35 * u, top + 38 * u, 11 * u, 62 * u), Vector2(cx - 50 * u, top + 70 * u)],
		"arm_l": [Rect2(cx + 24 * u, top + 38 * u, 11 * u, 62 * u), Vector2(cx + 50 * u, top + 70 * u)],
		"leg_r": [Rect2(cx - 19 * u, top + 103 * u, 16 * u, 82 * u), Vector2(cx - 34 * u, top + 196 * u)],
		"leg_l": [Rect2(cx + 3 * u, top + 103 * u, 16 * u, 82 * u), Vector2(cx + 34 * u, top + 196 * u)],
	}
	for id in shapes:
		var shape: Array = shapes[id]
		var rect: Rect2 = shape[0]
		var p: Dictionary = parts.get(id, {})
		var color: Color = _hp_color(int(p.get("hp", 0)), int(p.get("max", 1)), p.get("broken", false)) if p \
				else Color(0.3, 0.3, 0.3)
		if id == "head":
			draw_circle(rect.get_center(), rect.size.x / 2, color)
		else:
			draw_rect(rect, color)
			if id.begins_with("arm"):  # hand
				draw_circle(Vector2(rect.get_center().x, rect.end.y + 4 * u), 5 * u, color)
			elif id.begins_with("leg"):  # foot
				draw_rect(Rect2(rect.position.x - 2 * u, rect.end.y, rect.size.x + 4 * u, 6 * u), color)
		if p.get("bandaged", false):
			draw_rect(Rect2(rect.position.x, rect.get_center().y - 3 * u, rect.size.x, 6 * u), Color(0.95, 0.95, 0.9))
		if p:
			var label_pos: Vector2 = shape[1]
			var hp_text := str(int(p.hp))
			var c: Color = Color("1a1a1a") if id == "torso" or id == "head" else color.lightened(0.2)
			if id == "head":
				label_pos = rect.get_center() + Vector2(0, 4 * u)
			_text(label_pos + Vector2(-20 * u, 0), hp_text, 9, c, HORIZONTAL_ALIGNMENT_CENTER, 40 * u)


# --- minimap -------------------------------------------------------------------------------------

func _draw_minimap(c: Vector2, radius: float) -> void:
	draw_circle(c, radius + 6 * _k, Color("2a2116"))
	draw_circle(c, radius, Color.BLACK)
	if _minimap:
		var pts := PackedVector2Array()
		var uvs := PackedVector2Array()
		for i in 64:
			var a := TAU * i / 64
			var d := Vector2(cos(a), sin(a))
			pts.append(c + d * radius)
			uvs.append(Vector2(0.5, 0.5) + d * 0.5)
		draw_colored_polygon(pts, Color.WHITE, uvs, _minimap)
	draw_circle(c, 3 * _k, Color.WHITE)
	draw_arc(c, radius + 3 * _k, 0, TAU, 96, GOLD, 4 * _k, true)
	draw_arc(c, radius + 6 * _k, 0, TAU, 96, FRAME, maxf(1.0, _k), true)
	var off := radius + 16 * _k
	for d in [["N", Vector2(0, -1)], ["E", Vector2(1, 0)], ["S", Vector2(0, 1)], ["W", Vector2(-1, 0)]]:
		var p: Vector2 = c + d[1] * off
		draw_circle(p, 8 * _k, Color("2a2116"))
		_text(p + Vector2(-10 * _k, 4 * _k), L10n.t(d[0]), 10, Color("f0dcb0"), HORIZONTAL_ALIGNMENT_CENTER, 20 * _k)
