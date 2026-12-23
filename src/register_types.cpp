#include "register_types.h"

#include <gdextension_interface.h>
#include <git2.h>

#include <godot_cpp/classes/editor_plugin_registration.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

#include "addon_files.h"
#include "editor/avatars.h"
#include "editor/filesystem_colors.h"
#include "editor/filesystem_menu.h"
#include "editor/git_diff_dock.h"
#include "editor/git_dock.h"
#include "editor/git_editor_plugin.h"
#include "editor/property_list.h"
#include "editor/script_marks.h"
#include "git/git_lfs.h"
#include "git/git_repository.h"
#include "git/git_watcher.h"

using namespace godot;

namespace {

// Set once this copy of the library is kept loaded after its addon was removed.
bool retired = false;

// Whether libgit2 started. Its start stops at the first part that fails and leaves the rest
// unset, and anything using it afterwards may call a null pointer: that's how a missing libssl
// crashed the editor at the first repository opened (issue #8, 2026-12-21). So if it fails, the
// panel stays off and Output says why, rather than crashing later.
bool libgit2_started = false;

// Godot unloads an extension whose .gdextension file disappears mid-session, which is what
// switching to a branch without the addon does. Engine objects we touched (EditorFileSystem,
// theme icons, ...) still hold godot-cpp binding callbacks into this library, and the engine
// calls them when it frees those objects later, so an unmapped library crashes the editor.
// Keeping it mapped leaves those callbacks harmless. Only then, so hot reload keeps working.
void keep_loaded_if_addon_removed() {
	if (godot_git::addon_manifest_path().is_empty()) {
		godot_git::keep_library_loaded();
		retired = true;
	}
}

// When the addon comes back in the same session (switching back to a branch that has it), the
// OS hands Godot this same, already shut down copy instead of loading the file again. godot-cpp
// can't initialize twice, so load as an empty extension and ask for a restart.
GDExtensionBool init_retired(GDExtensionInterfaceGetProcAddress p_get_proc_address, GDExtensionInitialization *r_initialization) {
	const GDExtensionInterfacePrintWarning print_warning = reinterpret_cast<GDExtensionInterfacePrintWarning>(p_get_proc_address("print_warning"));
	if (print_warning) {
		print_warning("Godot Git: the addon was removed and restored while the editor was open (for example by switching branches). Restart the editor to use the Git panel again.", __FUNCTION__, __FILE__, __LINE__, true);
	}
	r_initialization->minimum_initialization_level = GDEXTENSION_INITIALIZATION_SCENE;
	r_initialization->userdata = nullptr;
	r_initialization->initialize = [](void *, GDExtensionInitializationLevel) {};
	r_initialization->deinitialize = [](void *, GDExtensionInitializationLevel) {};
	return true;
}

} // namespace

void initialize_godot_git_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		if (git_libgit2_init() < 0) {
			const git_error *error = git_error_last();
			const String reason = error && error->klass != GIT_ERROR_NONE ? String::utf8(error->message) : String("unknown error");
			UtilityFunctions::push_error(vformat("Godot Git couldn't start libgit2 (%s), so the Git panel is off. Please report this at https://github.com/mssbabou/Godot-Git/issues.", reason));
			git_libgit2_shutdown(); // Its count went up all the same.
			return;
		}
		libgit2_started = true;
		godot_git::register_lfs_filter();
		// Out of GDScript's sight, except in the projects that test them (this repository's own, and
		// the smoke test's). Not only for tidiness: with a public class from an extension loaded
		// during the project's first scan, `godot --import` crashed inside Godot on its way out, on
		// every first import of a project with the addon (a fresh clone in CI, say), whether the
		// plugin was on or not (4.7.2 and 4.8, 2026-12-23).
		if (bool(ProjectSettings::get_singleton()->get_setting("godot_git/tests/public_classes", false))) {
			GDREGISTER_CLASS(GitRepository);
			GDREGISTER_CLASS(GitWatcher);
		} else {
			GDREGISTER_INTERNAL_CLASS(GitRepository);
			GDREGISTER_INTERNAL_CLASS(GitWatcher);
		}
	}

	if (p_level == MODULE_INITIALIZATION_LEVEL_EDITOR && libgit2_started) {
		GDREGISTER_INTERNAL_CLASS(GitDock);
		GDREGISTER_INTERNAL_CLASS(GitDiffHighlighter);
		GDREGISTER_INTERNAL_CLASS(GitDiffDock);
		GDREGISTER_INTERNAL_CLASS(GitConflictView);
		GDREGISTER_INTERNAL_CLASS(GitConflictHighlighter);
		GDREGISTER_INTERNAL_CLASS(GitFileSystemColors);
		GDREGISTER_INTERNAL_CLASS(GitFileSystemMenu);
		GDREGISTER_INTERNAL_CLASS(GitScriptMarks);
		GDREGISTER_INTERNAL_CLASS(GitChangePreview);
		GDREGISTER_INTERNAL_CLASS(GitScriptMenu);
		GDREGISTER_INTERNAL_CLASS(GitAvatars);
		GDREGISTER_INTERNAL_CLASS(GitPropertyList);
		GDREGISTER_INTERNAL_CLASS(GitEditorPlugin);
		EditorPlugins::add_by_type<GitEditorPlugin>();
	}
}

void uninitialize_godot_git_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_EDITOR && libgit2_started) {
		EditorPlugins::remove_by_type<GitEditorPlugin>();
	}

	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		if (libgit2_started) {
			godot_git::shutdown_lfs();
			git_libgit2_shutdown();
			libgit2_started = false;
		}
		// godot-cpp frees its bindings on engine singletons (Time, OS, ...) only in its CORE step,
		// which it skips after a hot reload (Godot then initializes only SCENE and up). Godot frees
		// those singletons after unloading us, so a binding left behind crashed the editor on quit.
		// Harmless when the CORE step does run: a freed binding leaves the list it works from.
		ClassDB::deinitialize(GDEXTENSION_INITIALIZATION_CORE);
		keep_loaded_if_addon_removed();
	}
}

extern "C" {
GDExtensionBool GDE_EXPORT godot_git_library_init(GDExtensionInterfaceGetProcAddress p_get_proc_address, GDExtensionClassLibraryPtr p_library, GDExtensionInitialization *r_initialization) {
	if (retired) {
		return init_retired(p_get_proc_address, r_initialization);
	}

	GDExtensionBinding::InitObject init_obj(p_get_proc_address, p_library, r_initialization);

	init_obj.register_initializer(initialize_godot_git_module);
	init_obj.register_terminator(uninitialize_godot_git_module);
	init_obj.set_minimum_library_initialization_level(MODULE_INITIALIZATION_LEVEL_SCENE);

	return init_obj.init();
}
}
