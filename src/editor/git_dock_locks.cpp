// Locked Files: the Git LFS locks on the server, yours and other people's, whether or not you've
// changed the files (issue #2: a file you locked but hadn't edited yet showed nowhere). The section
// appears once the locks have been read (with every fetch, and after locking or unlocking), so
// only in repositories whose LFS server does locking; after that it stays, like the other sections.
// Your locks come first, with Unlock on hover.

#include "editor/git_dock.h"

#include <godot_cpp/classes/editor_interface.hpp>
#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/classes/input_event_mouse_motion.hpp>
#include <godot_cpp/classes/time.hpp>

#include <algorithm>
#include <vector>

#include "editor/git_dock_util.h"
#include "editor/ui_text.h"

using namespace godot_git;

namespace {

// git-lfs's "locked_at" (RFC 3339: "2026-12-16T09:30:00Z", "...T09:30:00.123+01:00") as a Unix
// time, or 0 when it can't be read.
int64_t lock_time(const String &p_locked_at) {
	if (p_locked_at.length() < 19) {
		return 0;
	}
	int64_t time = Time::get_singleton()->get_unix_time_from_datetime_string(p_locked_at.left(19)); // Read as UTC.
	// After the seconds: maybe a fraction, then "Z" or an offset like "+01:00".
	const String rest = p_locked_at.substr(19);
	int i = 0;
	if (i < rest.length() && rest[i] == '.') {
		i++;
		while (i < rest.length() && rest[i] >= '0' && rest[i] <= '9') {
			i++;
		}
	}
	if (i + 6 <= rest.length() && (rest[i] == '+' || rest[i] == '-')) {
		const int64_t minutes = rest.substr(i + 1, 2).to_int() * 60 + rest.substr(i + 4, 2).to_int();
		time -= (rest[i] == '+' ? 1 : -1) * minutes * 60;
	}
	return time;
}

} // namespace

void GitDock::_build_locks(Control *p_parent) {
	locks_pane = memnew(FoldableContainer);
	// Nothing else in its header: this keeps it as tall as the others (see _update_icons).
	locks_header_strut = memnew(Control);
	locks_header_strut->set_mouse_filter(MOUSE_FILTER_IGNORE);
	locks_pane->add_title_bar_control(locks_header_strut);
	locks_pane->set_title("Locked Files");
	// "(LFS)" in the title was considered (maintainer, 2026-12-16): the section only shows where
	// LFS locking is used, so the tooltip says it instead.
	locks_pane->set_tooltip_text("Files locked with Git LFS, by you or your teammates. While a file is locked, only its owner can push changes to it.");
	locks_pane->hide(); // Until the locks have been read (_fill_locks).
	p_parent->add_child(locks_pane);

	locks_tree = memnew(Tree);
	locks_tree->set_hide_root(true);
	locks_tree->set_select_mode(Tree::SELECT_ROW);
	locks_tree->set_allow_rmb_select(true);
	locks_tree->set_v_scroll_enabled(false); // Grow to fit; the outer ScrollContainer scrolls.
	locks_tree->set_h_scroll_enabled(false);
	locks_tree->set_columns(2);
	locks_tree->set_column_expand(0, true);
	locks_tree->set_column_clip_content(0, true);
	locks_tree->set_column_expand(1, false);
	locks_tree->add_theme_constant_override("item_margin", 0); // Flat list, lined up with Changes' rows.
	locks_tree->connect("item_mouse_selected", callable_mp(this, &GitDock::_on_tree_mouse_selected).bind(locks_tree));
	locks_tree->connect("item_selected", callable_mp(this, &GitDock::_on_lock_item_selected));
	locks_tree->connect("item_activated", callable_mp(this, &GitDock::_on_row_activated).bind(locks_tree));
	locks_tree->connect("button_clicked", callable_mp(this, &GitDock::_on_lock_button_clicked));
	locks_tree->connect("gui_input", callable_mp(this, &GitDock::_on_locks_gui_input));
	locks_tree->connect("mouse_exited", callable_mp(this, &GitDock::_set_lock_hovered).bind((TreeItem *)nullptr));
	locks_empty = _make_body(locks_pane, locks_tree);
	locks_empty->set_text("No locked files.");
}

// "you" or the owner's name.
String GitDock::_lock_owner_text(const Dictionary &p_lock) const {
	return bool(p_lock.get("mine", false)) ? String("you") : String(p_lock.get("owner", String()));
}

// The section, from lfs_locks. Rebuilt only when the locks changed, so the selection survives the
// refresh every save triggers; otherwise only the ages are updated.
void GitDock::_fill_locks() {
	locks_pane->set_visible(lfs_locks_read);
	if (!lfs_locks_read) {
		return;
	}
	locks_tree->set_visible(!lfs_locks.is_empty());
	locks_empty->get_parent_control()->set_visible(lfs_locks.is_empty());
	locks_pane->set_title(lfs_locks.is_empty() ? String("Locked Files") : vformat("Locked Files (%d)", lfs_locks.size()));
	// Other people's locks are as current as the last time they were read: a tooltip says when.
	const String as_of = vformat("As of %s (locks are read with every fetch).", time_ago(lfs_locks_time));
	locks_empty->set_tooltip_text(as_of);

	TreeItem *root = locks_tree->get_root();
	if (root && lfs_locks == locks_shown) {
		for (TreeItem *item = root->get_first_child(); item; item = item->get_next()) {
			const Dictionary lock = item->get_meta("git_lock");
			const int64_t when = lock_time(lock.get("locked_at", String()));
			item->set_text(1, when > 0 ? vformat(String::utf8("%s · %s"), _lock_owner_text(lock), relative_time(when)) : _lock_owner_text(lock));
		}
		return;
	}
	locks_shown = lfs_locks.duplicate();
	lock_hovered = 0;
	locks_tree->clear();
	root = locks_tree->create_item();

	// Yours first (the ones you can do something about), then by path.
	std::vector<Dictionary> locks;
	const Array values = lfs_locks.values();
	for (int i = 0; i < values.size(); i++) {
		locks.push_back(values[i]);
	}
	std::sort(locks.begin(), locks.end(), [](const Dictionary &a, const Dictionary &b) {
		const bool mine_a = a.get("mine", false), mine_b = b.get("mine", false);
		if (mine_a != mine_b) {
			return mine_a;
		}
		return String(a.get("path", String())) < String(b.get("path", String()));
	});

	const Color dim = _dim_color();
	const Color warning = get_theme_color("warning_color", "Editor");
	const Ref<Texture2D> lock_icon = get_theme_icon("Lock", "EditorIcons");
	for (const Dictionary &lock : locks) {
		const String path = lock.get("path", String());
		const bool mine = lock.get("mine", false);
		const int64_t when = lock_time(lock.get("locked_at", String()));
		TreeItem *item = locks_tree->create_item(root);
		item->set_meta("git_row", "lock");
		item->set_meta("git_lock", lock);
		item->set_metadata(COLUMN_NAME, path); // What the shared menu actions read (_selected_paths).
		item->set_icon(0, _file_icon(path));
		item->set_text(0, path.get_file());
		const String since = when > 0 ? vformat(" on %s", local_date_time(when)) : String();
		const String folder = path.get_base_dir();
		const String where = folder.is_empty() ? path : vformat(String::utf8("%s\nin %s"), path.get_file(), folder);
		item->set_tooltip_text(0, mine ? vformat("%s\n\nLocked by you%s: nobody else can push changes to it until you unlock it.", where, since) : vformat("%s\n\nLocked by %s%s: you can't push changes to it until they unlock it.\n%s", where, lock.get("owner", String()), since, as_of));
		item->set_text(1, when > 0 ? vformat(String::utf8("%s · %s"), _lock_owner_text(lock), relative_time(when)) : _lock_owner_text(lock));
		item->set_text_overrun_behavior(1, TextServer::OVERRUN_NO_TRIMMING);
		// The lock icon before the owner, as on a changed file's row (left of its letter), carries the
		// color: yours dim, someone else's in the warning color. The text stays dim; yellow text next
		// to a yellow icon was too much (maintainer, 2026-12-16).
		item->set_icon(1, lock_icon);
		item->set_icon_modulate(1, mine ? dim : warning);
		item->set_custom_color(1, dim);
		item->set_text_alignment(1, HORIZONTAL_ALIGNMENT_LEFT); // Owners line up (maintainer, 2026-12-16).
		item->set_tooltip_text(1, item->get_tooltip_text(0));
	}
}

// One list keeps a selection.
void GitDock::_on_lock_item_selected() {
	TreeItem *item = locks_tree->get_selected();
	if (row_kind(item) != "lock") {
		return;
	}
	staged_pane.tree->deselect_all();
	changes_pane.tree->deselect_all();
	stashes_tree->deselect_all();
	history_tree->deselect_all();
}

// Unlock only on your own lock's row under the mouse, like the stash rows' buttons.
void GitDock::_on_locks_gui_input(const Ref<InputEvent> &p_event) {
	const Ref<InputEventMouseMotion> motion = p_event;
	if (motion.is_valid()) {
		TreeItem *item = locks_tree->get_item_at_position(motion->get_position());
		_set_lock_hovered(row_kind(item) == "lock" ? item : nullptr);
	}
}

void GitDock::_set_lock_hovered(TreeItem *p_item) {
	const uint64_t id = p_item ? (uint64_t)p_item->get_instance_id() : 0;
	if (id == lock_hovered) {
		return;
	}
	if (TreeItem *old = Object::cast_to<TreeItem>(ObjectDB::get_instance(ObjectID(lock_hovered)))) {
		while (old->get_button_count(0) > 0) {
			old->erase_button(0, 0);
		}
	}
	lock_hovered = id;
	if (p_item && bool(Dictionary(p_item->get_meta("git_lock")).get("mine", false)) && network_op == NETWORK_NONE) {
		// At the end of the first column, so they appear left of the owner/age column; a button in
		// that column widened it and pushed its text aside on hover (maintainer, 2026-12-16).
		p_item->add_button(0, get_theme_icon("Unlock", "EditorIcons"), LOCK_UNLOCK, false, "Unlock: let others push changes to it again");
	}
}

void GitDock::_on_lock_button_clicked(TreeItem *p_item, int p_column, int p_id, int p_mouse_button) {
	if (p_id == LOCK_UNLOCK) {
		lock_file(p_item->get_metadata(COLUMN_NAME), false);
	}
}

// The right-click menu on a lock's row: the file's actions, and Unlock for your own.
bool GitDock::_build_lock_menu() {
	TreeItem *item = locks_tree->get_selected();
	if (row_kind(item) != "lock") {
		return false;
	}
	const Dictionary lock = item->get_meta("git_lock");
	const String path = item->get_metadata(COLUMN_NAME);
	const bool exists = FileAccess::file_exists(repo->get_workdir().path_join(path));
	if (exists) {
		context_menu->add_icon_item(get_theme_icon("Load", "EditorIcons"), "Open", MENU_OPEN);
	}
	context_menu->add_icon_item(get_theme_icon("History", "EditorIcons"), "Show History", MENU_SHOW_HISTORY);
	context_menu->set_item_tooltip(-1, "Show the commits that changed this file, in History.");
	context_menu->add_separator();
	context_menu->add_icon_item(get_theme_icon("Unlock", "EditorIcons"), "Unlock (Git LFS)", MENU_UNLOCK);
	if (!bool(lock.get("mine", false))) {
		context_menu->set_item_disabled(-1, true);
		context_menu->set_item_tooltip(-1, vformat("Locked by %s: only they can unlock it (or someone who manages the repository, on its website).", lock.get("owner", String())));
	} else if (network_op != NETWORK_NONE) {
		context_menu->set_item_disabled(-1, true);
		context_menu->set_item_tooltip(-1, "Not while another operation runs.");
	} else {
		context_menu->set_item_tooltip(-1, "Let others push changes to it again.");
	}
	if (exists) {
		context_menu->add_separator();
		if (_to_res_path(path).begins_with("res://")) {
			context_menu->add_icon_item(get_theme_icon("Filesystem", "EditorIcons"), "Show in FileSystem", MENU_SHOW_IN_FILESYSTEM);
		}
		context_menu->add_icon_item(get_theme_icon("Folder", "EditorIcons"), "Show in File Manager", MENU_SHOW_IN_FILE_MANAGER);
	}
	context_menu->add_separator();
	context_menu->add_icon_item(get_theme_icon("ActionCopy", "EditorIcons"), "Copy Path", MENU_COPY_PATH);
	context_menu->add_icon_item(get_theme_icon("ActionCopy", "EditorIcons"), "Copy Relative Path", MENU_COPY_RELATIVE_PATH);
	return true;
}
