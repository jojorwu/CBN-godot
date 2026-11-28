extends Node
## Log files for analysing problems (autoload). Every launch writes logs/runs/<start time>.log with all
## output (CBN's debug log lines and Godot's messages); its errors also go to logs/errors/<start time>.log,
## created on the first error. A CBN crash report left by the previous run (user://config/crash.log and
## its .dmp minidump) is moved to logs/errors/ on start. logs/ is next to the exe (the project folder
## when run from the editor), or user://cbn_logs if that folder isn't writable.

const KEEP_RUNS := 30
const KEEP_ERRORS := 100


class FileLogger extends Logger:
	var _dir: String
	var _stamp: String
	var _run: FileAccess
	var _errors: FileAccess
	var _mtx := Mutex.new()

	func _init(dir: String, stamp: String, run: FileAccess) -> void:
		_dir = dir
		_stamp = stamp
		_run = run

	func _log_message(message: String, error: bool) -> void:
		_mtx.lock()
		_write(message, error or message.contains(" ERROR "))
		_mtx.unlock()

	func _log_error(function: String, file: String, line: int, code: String, rationale: String,
			_editor_notify: bool, error_type: int, _script_backtraces: Array[ScriptBacktrace]) -> void:
		var text := rationale if not rationale.is_empty() else code
		var warning := error_type == ERROR_TYPE_WARNING
		var entry := text + "\n" # CBN's debug log lines carry their own time and level
		if not text.contains(" ERROR ") and not text.contains(" WARNING "):
			entry = "%s %s: %s\n" % [Time.get_time_string_from_system(), "WARNING" if warning else "ERROR", text]
		if function != "push_error" and function != "push_warning": # CBN lines and script calls: the C++ caller says nothing
			entry += "   at: %s (%s:%d)\n" % [function, file, line]
		_mtx.lock()
		_write(entry, not warning)
		_mtx.unlock()

	func _write(text: String, is_error: bool) -> void:
		_run.store_string(text)
		_run.flush() # a crash must not lose the last lines
		if not is_error:
			return
		if _errors == null:
			_errors = FileAccess.open(_dir.path_join("errors/%s.log" % _stamp), FileAccess.WRITE)
			if _errors == null:
				return
		_errors.store_string(text)
		_errors.flush()


func _init() -> void:
	var stamp := Time.get_datetime_string_from_system().replace(":", "-").replace("T", "_")
	var dir := _logs_dir()
	var run: FileAccess = null
	if not dir.is_empty():
		run = FileAccess.open(dir.path_join("runs/%s.log" % stamp), FileAccess.WRITE)
	if run == null:
		dir = ProjectSettings.globalize_path("user://cbn_logs")
		if DirAccess.make_dir_recursive_absolute(dir.path_join("runs")) != OK:
			return
		DirAccess.make_dir_recursive_absolute(dir.path_join("errors"))
		run = FileAccess.open(dir.path_join("runs/%s.log" % stamp), FileAccess.WRITE)
		if run == null:
			return
	_move_crash_report(dir)
	_prune(dir.path_join("runs"), KEEP_RUNS)
	_prune(dir.path_join("errors"), KEEP_ERRORS)
	OS.add_logger(FileLogger.new(dir, stamp, run))


## logs/ next to the exe (project folder in the editor); "" if it can't be created.
func _logs_dir() -> String:
	var base := ProjectSettings.globalize_path("res://") if OS.has_feature("editor") \
			else OS.get_executable_path().get_base_dir()
	var dir := base.path_join("logs")
	if DirAccess.make_dir_recursive_absolute(dir.path_join("runs")) != OK \
			or DirAccess.make_dir_recursive_absolute(dir.path_join("errors")) != OK:
		return ""
	if not FileAccess.file_exists(dir.path_join(".gdignore")): # keep the editor from scanning logs
		FileAccess.open(dir.path_join(".gdignore"), FileAccess.WRITE)
	return dir


## CBN writes <user_dir>/config/crash.log (+ .dmp) when it crashes; keep them under the crash time.
func _move_crash_report(dir: String) -> void:
	var crash := ProjectSettings.globalize_path("user://config/crash.log")
	if not FileAccess.file_exists(crash):
		return
	var bias := Time.get_time_zone_from_system().get("bias", 0) as int
	var when := Time.get_datetime_string_from_unix_time(FileAccess.get_modified_time(crash) + bias * 60)
	var target := dir.path_join("errors/%s_crash.log" % when.replace(":", "-").replace("T", "_"))
	DirAccess.rename_absolute(crash, target)
	if FileAccess.file_exists(crash + ".dmp"):
		DirAccess.rename_absolute(crash + ".dmp", target + ".dmp")


## Deletes the oldest files beyond `keep` (names start with the time, so they sort by age).
func _prune(dir: String, keep: int) -> void:
	var files := Array(DirAccess.get_files_at(dir))
	files.sort()
	for i in range(files.size() - keep):
		DirAccess.remove_absolute(dir.path_join(files[i]))
