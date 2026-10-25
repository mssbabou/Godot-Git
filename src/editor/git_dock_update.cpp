// GitDock: updating Godot Git itself. The work is the loader's (addons/godot_git/plugin.gd, in
// GDScript): it reads the addon's manifest, asks GitHub once a day for a newer release, and
// downloads, checks and installs one. The dock only shows it the way it shows everything else: an
// Update item in the ⋮ menu while there's one, and progress and the result in the status strip.
// Without a manifest (built from source) there's no loader and none of this shows.

#include "editor/git_dock.h"

#include <godot_cpp/classes/editor_interface.hpp>
#include <godot_cpp/classes/editor_settings.hpp>
#include <godot_cpp/classes/engine.hpp>

using namespace godot_git;

// The loader (plugin.gd registers itself under this name), or null.
Object *GitDock::_loader() const {
	Engine *engine = Engine::get_singleton();
	return engine->has_meta("godot_git_loader") ? Object::cast_to<Object>(engine->get_meta("godot_git_loader")) : nullptr;
}

// The loader may come up after the dock (Godot loads the library before plugins) or be replaced
// (the plugin switched off and on), so this runs on every refresh.
void GitDock::_connect_loader() {
	Object *loader = _loader();
	const Callable on_changed = callable_mp(this, &GitDock::_on_loader_changed);
	if (loader && !loader->is_connected("changed", on_changed)) {
		loader->connect("changed", on_changed);
		_on_loader_changed();
	}
}

void GitDock::_on_loader_changed() {
	Object *loader = _loader();
	if (!loader) {
		return;
	}
	const String notice = loader->get("notice");
	const String busy = loader->get("busy");
	if (!notice.is_empty()) {
		_set_status(bool(loader->get("notice_failed")) ? STATUS_WARNING : STATUS_SUCCESS, notice);
		loader->set("notice", String());
	} else if (!busy.is_empty() && _shown_network_op() == NETWORK_NONE) {
		_set_status(STATUS_BUSY, busy);
	}
	// A new release is said once, in an otherwise quiet strip; the ⋮ menu offers it until it's taken.
	const String latest = loader->get("latest");
	const Ref<EditorSettings> settings = EditorInterface::get_singleton()->get_editor_settings();
	if (!latest.is_empty() && status_kind == STATUS_IDLE && String(settings->get_project_metadata("godot_git", "update_announced", String())) != latest) {
		settings->set_project_metadata("godot_git", "update_announced", latest);
		// In words: a "⋮" in the strip's text reads as a colon.
		_set_status(STATUS_NEUTRAL, vformat("Godot Git %s is out. The menu at the top right of this panel can update it when you like.", latest));
	}
}

void GitDock::_add_update_item(PopupMenu *p_menu) {
	Object *loader = _loader();
	const String latest = loader ? String(loader->get("latest")) : String();
	if (latest.is_empty()) {
		return;
	}
	p_menu->add_icon_item(get_theme_icon("MoveDown", "EditorIcons"), vformat("Update Godot Git to %s...", latest), MORE_UPDATE);
	const bool busy = !String(loader->get("busy")).is_empty();
	p_menu->set_item_disabled(p_menu->get_item_count() - 1, busy);
	p_menu->set_item_tooltip(p_menu->get_item_count() - 1, busy ? String("Godot Git is downloading already.") : vformat("Downloads Godot Git %s; it's used from the next editor start.", latest));
}

void GitDock::_confirm_update() {
	Object *loader = _loader();
	if (!loader) {
		return;
	}
	const String latest = loader->get("latest");
	update_confirm->set_text(vformat("Download Godot Git %s and use it from the next editor start?\n\nThe addon's files in the project change with it. Commit them, and everyone on the project gets %s with their next pull.", latest, latest));
	update_confirm->popup_centered();
}

void GitDock::_start_update() {
	if (Object *loader = _loader()) {
		loader->call("update");
	}
}
