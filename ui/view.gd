extends Control
## Base of the Godot views of CBN windows (ui/ui.gd): the areas _draw() made clickable. CbnTerminal sends
## hit(pos) with each mouse event; the patched CBN menu reacts to it (cbn_mouse_target).

var _hits := []  # [Rect2, target], in draw order


## Call at the start of _draw().
func _clear_hits() -> void:
	_hits.clear()


func _add_hit(r: Rect2, target: String) -> void:
	_hits.append([r, target])


## Target under pos (this control's coordinates): "row:3", "tab:1"..., or "" over nothing clickable.
func hit(pos: Vector2) -> String:
	for i in range(_hits.size() - 1, -1, -1):
		if _hits[i][0].has_point(pos):
			return _hits[i][1]
	return ""


## Covers the point, so views below don't get it.
func covers(_pos: Vector2) -> bool:
	return true
