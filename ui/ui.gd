extends Control

const L10n := preload("res://ui/l10n.gd")
## Godot UI over the game frame (CBN option GODOT_UI): HUD, loading screen and the views CBN publishes for
## its windows (CbnGame.get_view: menus, inventory, list menus, popups, and parts of CBN's frame where its
## own windows are above them). CBN keeps all input; mouse events carry the element under the mouse
## (hit()), which the patched CBN menus act on.

const SCENES := {
	"construction": preload("res://ui/menu.gd"),
	"crafting": preload("res://ui/menu.gd"),
	"inventory": preload("res://ui/inventory.gd"),
	"uilist": preload("res://ui/popup.gd"),
	"popup": preload("res://ui/popup.gd"),
	"curses": preload("res://ui/curses.gd"),
}

@export var game: CbnGame
@export var terminal: CbnTerminal
@export var poll_interval := 0.25

@onready var _hud: Control = $Hud
@onready var _views: Control = $Views
@onready var _loading: Control = $Loading

var _seq := -1
var _wait := 0.0
var _in_game := false


func _ready() -> void:
	game.ui_state.connect(_on_ui_state)
	terminal.set_mouse_hit(hit)


## Element under the mouse (pos: terminal coordinates, the same as ours) in the topmost view there.
func hit(pos: Vector2) -> String:
	if _loading.visible:
		return ""
	var nodes := _views.get_children()
	for i in range(nodes.size() - 1, -1, -1):
		var n = nodes[i]
		if not n.is_queued_for_deletion() and n.covers(pos - n.position):
			return n.hit(pos - n.position)
	return ""


func _process(delta: float) -> void:
	var v: Dictionary = game.get_view(_seq)
	if v.seq != _seq:
		_seq = v.seq
		_show_views(v.views if v.views is Array else [])
	_loading.update_done(v.top_seq, _in_game)
	_loading.visible = _loading.active
	_hud.visible = v.hud and _hud.has_data and not _loading.visible
	_wait -= delta
	if _wait <= 0.0:
		_wait = poll_interval
		game.request_ui_state()


## views: bottom first. One node per view, reused while the kinds stay the same.
func _show_views(views: Array) -> void:
	var loading = null
	var shown := []
	for view in views:
		if view.has("lang"):
			L10n.lang = view.lang
		if view.kind == "loading":
			loading = view
		elif SCENES.has(view.kind):
			shown.append(view)
	_loading.set_view(loading)
	if loading != null:
		_in_game = false  # a new world loads; the last answer may be from the previous game
	var nodes := _views.get_children()
	for i in shown.size():
		var script: Script = SCENES[shown[i].kind]
		if i < nodes.size() and nodes[i].get_script() == script:
			continue
		for j in range(i, nodes.size()):
			nodes[j].queue_free()
		nodes.resize(i)
		for j in range(i, shown.size()):
			var n: Control = SCENES[shown[j].kind].new()
			if shown[j].kind == "curses":
				n.terminal = terminal
			_views.add_child(n)
			n.set_anchors_and_offsets_preset(PRESET_FULL_RECT)  # created in code: offsets too, not just anchors
			nodes.append(n)
		break
	for j in range(shown.size(), nodes.size()):
		nodes[j].queue_free()
	for i in shown.size():
		nodes[i].set_view(shown[i])


func _on_ui_state(state: Dictionary) -> void:
	L10n.lang = state.get("lang", L10n.lang)
	_in_game = state.get("in_game", false)
	_hud.set_state(state)
