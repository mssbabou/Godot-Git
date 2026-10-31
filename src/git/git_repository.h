#pragma once

#include <godot_cpp/templates/hash_set.hpp>

#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/callable.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_string_array.hpp>
#include <godot_cpp/variant/string.hpp>
#include <godot_cpp/variant/variant.hpp>

struct git_oid;
struct git_repository;

using namespace godot;

// Thin wrapper around a libgit2 repository handle.
// Paths passed in and returned are relative to the repository's working directory.
//
// A GitRepository must only be used from one thread at a time. For network operations
// (fetch/pull/push) open a separate instance on the worker thread.
class GitRepository : public RefCounted {
	GDCLASS(GitRepository, RefCounted)

	git_repository *repo = nullptr;
	String notice;
	int pulled_commits = 0;
	bool pull_merged = false;
	PackedStringArray pull_carried;
	PackedStringArray pull_conflicts;
	PackedStringArray pull_scenes; // See get_pull_result()["scenes"].
	Callable progress_callback;
	// get_commits' last result, and what it depended on (HEAD and every branch's commit): reading
	// history is slow in big repositories (150 ms in Godot's own), and most refreshes change neither.
	mutable String commits_key;
	mutable Dictionary commits_cache; // "max|path|query" -> the commits.
	bool login_prompts_allowed = true;
	int diff_context_lines = 3; // See set_diff_options.
	bool diff_ignore_whitespace = false;

	void close();
	Error _fetch_remote(const String &p_remote);
	Error _fetch_lfs_files(const char *p_refname, const git_oid *p_commit);
	Error _commit_with_git(const String &p_message, bool p_amend);
	Error _commit_merge(const String &p_message);
	Error _write_resolution(const String &p_path, const char *p_data, size_t p_size);
	Dictionary _line_stats_through_libgit2(bool p_staged) const;
	Error _run_lfs_lock_command(const PackedStringArray &p_args, const String &p_step, String &r_output);
	Error _restore_stash_into_conflicts(const String &p_hash, size_t p_index, const PackedStringArray &p_regenerated, const HashSet<String> &p_touched, const HashSet<String> &p_untracked);
	void _end_stash_restore(bool p_drop);
	Error _abort_stash();
	Error _abort_pull();
	void _end_pull_merge(const Dictionary &p_state);
	Error _push_with_git(const String &p_remote, const String &p_refspec, bool p_ssh);
	Error _fetch_with_git(const String &p_remote);
	Error _run_operation_step(const PackedStringArray &p_args, const String &p_step);

protected:
	static void _bind_methods();

public:
	Error open(const String &p_path);
	bool is_open() const;

	String get_workdir() const;
	String get_current_branch() const;
	PackedStringArray get_branches() const;
	PackedStringArray get_remote_branches() const;
	Array get_branch_list() const;
	PackedStringArray get_remotes() const;
	Dictionary get_sync_status() const;
	Array get_status() const;
	Dictionary get_line_stats(bool p_staged) const;
	Dictionary get_diff(const String &p_path, bool p_staged) const;
	Array get_commit_files(const String &p_hash) const;
	Dictionary get_commit_diff(const String &p_hash, const String &p_path) const;
	Array get_stashes() const;
	Array get_stash_files(const String &p_hash) const;
	Dictionary get_stash_diff(const String &p_hash, const String &p_path) const;
	Dictionary get_file_bytes(const String &p_version, const String &p_path) const;
	Array get_commits(int p_max_count, const String &p_path = String(), const String &p_query = String()) const;
	Dictionary get_commit(const String &p_revision) const;
	Dictionary get_line_commit(const String &p_path, const String &p_text, int p_line) const;
	bool uses_lfs() const;
	bool has_file_at(const String &p_revision, const String &p_path) const;
	Dictionary get_git_needs() const;
	String get_remote_url(const String &p_remote) const;
	Array get_large_staged_files(int64_t p_min_size) const;
	PackedStringArray get_pull_blockers() const;
	Array get_merge_branches() const;
	Dictionary get_merge_preview(const String &p_branch) const;
	Dictionary get_operation() const;
	Dictionary get_branch_details(const String &p_branch) const;

	Error stage(const String &p_path);
	Error unstage(const String &p_path);
	Error stage_all();
	Error unstage_all();
	Error discard(const String &p_path);
	bool is_tracked(const String &p_path) const;
	Error stop_tracking(const String &p_path);
	Error commit(const String &p_message);
	Error amend(const String &p_message);
	Error stash(bool p_staged, const String &p_message = String());
	Error restore_stash(const String &p_hash, bool p_merge = false);
	PackedStringArray get_stash_conflicts(const String &p_hash) const;
	Array get_lfs_locks();
	void set_diff_options(int p_context, bool p_ignore_whitespace);
	Array get_pull_leftovers() const;
	Error resolve_pull_leftovers(const String &p_folder, bool p_put_back);
	Dictionary get_commit_details(const String &p_hash) const;
	bool is_lfs_file(const String &p_path) const;
	Error lock_file(const String &p_path);
	Error unlock_file(const String &p_path, bool p_force = false);
	Error delete_stash(const String &p_hash);
	bool commit_runs_git(bool p_amend) const;
	bool is_head_pushed() const;
	Error checkout_branch(const String &p_branch);
	Error create_branch(const String &p_name);
	Error create_branch_at(const String &p_name, const String &p_hash);
	Error restore_file_version(const String &p_revision, const String &p_path);
	Error undo_last_commit();
	Dictionary get_undo();
	Error undo_last_operation();
	Error apply_line_changes(const String &p_path, bool p_staged, const String &p_action, const Array &p_lines);
	Error revert_commit(const String &p_hash);
	Error rename_branch(const String &p_branch, const String &p_new_name);
	Error delete_branch(const String &p_branch);
	String get_ignore_file(const String &p_dir) const;
	PackedStringArray get_paths_ignored_by(const String &p_ignore_file, const PackedStringArray &p_lines, const PackedStringArray &p_paths);
	Error add_ignore_lines(const String &p_ignore_file, const PackedStringArray &p_lines);
	Error track_with_lfs(const PackedStringArray &p_patterns, const PackedStringArray &p_paths);
	Dictionary get_conflict(const String &p_path) const;
	Error resolve_conflict(const String &p_path, const String &p_text);
	Error resolve_conflict_with(const String &p_path, const String &p_side);
	Error resolve_settings_conflict(const String &p_path, const Dictionary &p_choices);
	static bool is_lfs_installed();
	Error add_remote(const String &p_name, const String &p_url);
	Dictionary get_identity() const;
	Error set_identity(const String &p_name, const String &p_email, bool p_global);

	Error fetch();
	Error pull(bool p_start_merge = false);
	PackedStringArray get_pull_conflicts() const;
	Error merge_branch(const String &p_branch, bool p_start_merge = false);
	Error push();
	Error abort_operation();
	Error continue_operation();
	String get_notice() const;
	Dictionary get_pull_result() const;
	void set_progress_callback(const Callable &p_callback);
	void set_login_prompts_allowed(bool p_allowed);
	Dictionary get_saved_login(const String &p_url) const;

	static Error init_repository(const String &p_path, const String &p_project_path, bool p_lfs = false);
	static void set_config_home(const String &p_path);

	static void cancel_network();
	static bool is_git_installed();
	static bool check_git_installed();
	static void set_git_program(const String &p_program);
	static String get_last_error();
	static String get_libgit2_version();
	static Array diff_lines(const String &p_old, const String &p_new);

	// The tests' way in: GDScript calls methods by name through these (project/tests/git_api.gd), so the
	// library doesn't carry a generated binding per method.
	Variant call_api(const String &p_name, const Array &p_args);
	static Variant call_static_api(const String &p_name, const Array &p_args);

	~GitRepository();
};
