extends RefCounted
## One-line colored text from CBN (cbn_bbcode(): [color], [bgcolor] spans, "[" as [lb]) drawn with
## draw_string, for list rows where a RichTextLabel per row would be too heavy.

const DEFAULT := Color("c0c0c0")
const NO_TINT := Color(0, 0, 0, 0)

static var _re := RegEx.create_from_string(
		"\\[bgcolor=#([0-9a-f]{6})\\]\\[color=#([0-9a-f]{6})\\](.*?)\\[/color\\]\\[/bgcolor\\]" +
		"|\\[color=#([0-9a-f]{6})\\](.*?)\\[/color\\]")


## [[text, color, background or null], ...]
static func spans(s: String) -> Array:
	var out := []
	var pos := 0
	for m in _re.search_all(s):
		if m.get_start() > pos:
			out.append([_plain(s.substr(pos, m.get_start() - pos)), DEFAULT, null])
		if m.get_string(1) != "":
			out.append([_plain(m.get_string(3)), Color("#" + m.get_string(2)), Color("#" + m.get_string(1))])
		else:
			out.append([_plain(m.get_string(5)), Color("#" + m.get_string(4)), null])
		pos = m.get_end()
	if pos < s.length():
		out.append([_plain(s.substr(pos)), DEFAULT, null])
	return out


static func _plain(t: String) -> String:
	return t.replace("[lb]", "[")


static func plain(s: String) -> String:
	var t := ""
	for sp in spans(s):
		t += sp[0]
	return t


static func width(font: Font, fs: int, s: String) -> float:
	return font.get_string_size(plain(s), HORIZONTAL_ALIGNMENT_LEFT, -1, fs).x


## Draws s with its baseline at pos, cut at max_w (-1 = no limit). tint (unless NO_TINT) replaces the
## colors (selection).
## Returns the drawn width.
static func draw(ci: CanvasItem, font: Font, fs: int, pos: Vector2, s: String, max_w := -1.0,
		tint := NO_TINT) -> float:
	var x := 0.0
	for sp in spans(s):
		var text: String = sp[0]
		if text == "":
			continue
		var w := font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, fs).x
		var room := max_w - x if max_w >= 0 else -1.0
		if max_w >= 0 and room <= 0:
			break
		if sp[2] != null:
			var bw := w if room < 0 else minf(w, room)
			ci.draw_rect(Rect2(pos.x + x, pos.y - fs, bw, fs * 1.25), sp[2])
		ci.draw_string(font, Vector2(pos.x + x, pos.y), text, HORIZONTAL_ALIGNMENT_LEFT, room, fs,
				tint if tint.a > 0 else sp[1], TextServer.JUSTIFICATION_NONE)
		x += w
	return x if max_w < 0 else minf(x, max_w)
