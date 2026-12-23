extends "res://tests/test_case.gd"
## The loader (addons/godot_git/loader.gd): what plugin.gd uses to fetch a library the addon came
## without, and to update it. Against zips made here like tools/package.py makes them, in a scratch
## addon folder: installing checks every file before writing any, a tampered or incomplete
## download changes nothing, a library in use is renamed aside, and an update brings the addon's
## own files with it. The downloading itself (HTTPRequest in plugin.gd) isn't covered here.

const Loader = preload("res://addons/godot_git/loader.gd")

const KEY := "windows.x86_64"
const LIBRARY := "bin/windows/libgodot_git.windows.editor.x86_64.dll"
const GDEXTENSION_TEXT := "[configuration]\nentry_symbol = \"godot_git_library_init\"\n"


func run() -> void:
	_versions()
	_manifest()
	_install()
	_refused()
	_in_use()
	_update()
	_leftovers()


func _versions() -> void:
	check("newer: 2.10.0 over 2.9.1", Loader.is_newer("2.10.0", "2.9.1"))
	check("newer: v2.2.0 over 2.1.9", Loader.is_newer("v2.2.0", "2.1.9"))
	check("not newer: the same version", not Loader.is_newer("2.1.0", "2.1.0"))
	check("not newer: an older one", not Loader.is_newer("2.0.9", "2.1.0"))
	check("newer: a release over its release candidate", Loader.is_newer("2.1.0", "2.1.0-rc1"))
	check("not newer: a release candidate over its release", not Loader.is_newer("2.1.0-rc1", "2.1.0"))
	check("this machine has a platform key", Loader.platform_key() != "", OS.get_name())


func _manifest() -> void:
	var addon := _addon("manifest")
	var loader := Loader.new(addon)
	check("manifest: none means nothing to do, and no error", not loader.read_manifest() and loader.error.is_empty())
	write(addon.path_join(Loader.MANIFEST), "{ not json")
	check("manifest: unreadable is an error", not loader.read_manifest() and loader.error.contains("can't be read"), loader.error)
	_write_manifest(addon, "2.1.0", _library_bytes("2.1.0"))
	check("manifest: read", loader.read_manifest() and loader.version() == "2.1.0")
	check("manifest: download URL", loader.download_url(KEY) == "https://example.com/v2.1.0/godot_git-v2.1.0-windows-x86_64.zip", loader.download_url(KEY))
	check("manifest: update URL", loader.update_url("2.2.0", KEY) == "https://example.com/v2.2.0/godot_git-v2.2.0-windows-x86_64.zip", loader.update_url("2.2.0", KEY))
	check("installed: nothing yet", loader.installed_version(KEY) == "")
	write(addon.path_join(Loader.GDEXTENSION), GDEXTENSION_TEXT)
	write(addon.path_join(LIBRARY), "built from source")
	check("installed: a library without a stamp is a build from source", loader.installed_version(KEY) == "dev")


func _install() -> void:
	var addon := _addon("install")
	var library := _library_bytes("2.1.0")
	_write_manifest(addon, "2.1.0", library)
	var loader := Loader.new(addon)
	loader.read_manifest()
	var zip := _zip("install", "2.1.0", library)
	check("install: succeeds", loader.install(KEY, zip, false), loader.error)
	check("install: the library is written as it was in the zip", FileAccess.get_file_as_bytes(addon.path_join(LIBRARY)) == library)
	check("install: the .gdextension too", read(addon.path_join(Loader.GDEXTENSION)) == GDEXTENSION_TEXT)
	check("install: the version is stamped", loader.installed_version(KEY) == "2.1.0", loader.installed_version(KEY))
	check("install: the platform is listed as installed", loader.installed_platforms() == PackedStringArray([KEY]))


func _refused() -> void:
	var library := _library_bytes("2.1.0")
	# A download whose library isn't what the manifest says.
	var addon := _addon("tampered")
	_write_manifest(addon, "2.1.0", library)
	var loader := Loader.new(addon)
	loader.read_manifest()
	var tampered := library.duplicate()
	tampered[0] = tampered[0] ^ 0xff
	check("tampered: refused", not loader.install(KEY, _zip("tampered", "2.1.0", tampered), false))
	check("tampered: says it doesn't match", loader.error.contains("doesn't match"), loader.error)
	check("tampered: nothing was written, not even the .gdextension", not exists(addon.path_join(LIBRARY)) and not exists(addon.path_join(Loader.GDEXTENSION)))
	# A download that lacks a file.
	var incomplete := _zip("incomplete", "2.1.0", library, false)
	check("incomplete: refused", not loader.install(KEY, incomplete, false) and loader.error.contains("missing"), loader.error)
	check("incomplete: nothing was written", not exists(addon.path_join(LIBRARY)))
	# Not a zip at all (a proxy's error page, say).
	write(dir.path_join("not_a_zip.zip"), "<html>Blocked</html>")
	check("not a zip: refused", not loader.install(KEY, dir.path_join("not_a_zip.zip"), false) and loader.error.contains("isn't a zip"), loader.error)
	# A platform the manifest has no build for.
	check("unknown platform: refused", not loader.install("linux.riscv64", incomplete, false) and loader.error.contains("no Godot Git build"), loader.error)


func _in_use() -> void:
	var addon := _addon("in_use")
	var old := _library_bytes("2.1.0")
	var new := _library_bytes("2.1.1")
	_write_manifest(addon, "2.1.0", old)
	var loader := Loader.new(addon)
	loader.read_manifest()
	loader.install(KEY, _zip("in_use_old", "2.1.0", old), false)
	_write_manifest(addon, "2.1.1", new)
	loader.read_manifest()
	check("in use: installs", loader.install(KEY, _zip("in_use_new", "2.1.1", new), true), loader.error)
	check("in use: the old library was renamed aside", FileAccess.get_file_as_bytes(addon.path_join(LIBRARY + ".old")) == old)
	check("in use: the new one is in its place", FileAccess.get_file_as_bytes(addon.path_join(LIBRARY)) == new)
	check("in use: stamped with the new version", loader.installed_version(KEY) == "2.1.1")
	loader.remove_old_files()
	check("in use: the next start removes the old one", not exists(addon.path_join(LIBRARY + ".old")))
	# The manifest decides in both directions.
	check("follows: nothing to do at the manifest's version", not loader.needs_install(KEY))
	_write_manifest(addon, "2.0.0", _library_bytes("2.0.0"))
	loader.read_manifest()
	check("follows: an older manifest (a reverted update) means fetching that version", loader.needs_install(KEY))
	_write_manifest(addon, "2.2.0", _library_bytes("2.2.0"))
	loader.read_manifest()
	check("follows: a newer one too", loader.needs_install(KEY))


func _update() -> void:
	var addon := _addon("update")
	var old := _library_bytes("2.1.0")
	var new := _library_bytes("2.2.0")
	_write_manifest(addon, "2.1.0", old)
	write(addon.path_join("plugin.gd"), "# 2.1.0\n")
	var loader := Loader.new(addon)
	loader.read_manifest()
	loader.install(KEY, _zip("update_old", "2.1.0", old), false)
	var zip := _zip("update_new", "2.2.0", new)
	check("update: takes the release's manifest", loader.use_manifest_from(zip) and loader.version() == "2.2.0", loader.error)
	check("update: installs the library", loader.install(KEY, zip, true), loader.error)
	check("update: installs the addon's own files", loader.install_addon_files(zip), loader.error)
	check("update: plugin.gd is the new one", read(addon.path_join("plugin.gd")) == "# 2.2.0\n", read(addon.path_join("plugin.gd")))
	var reread := Loader.new(addon)
	check("update: the manifest on disk is the new one", reread.read_manifest() and reread.version() == "2.2.0")
	# An update whose script doesn't match its own manifest is refused.
	var bad := _zip("update_bad", "2.3.0", _library_bytes("2.3.0"), true, "# not what the manifest says\n")
	loader.use_manifest_from(bad)
	check("update: a file that doesn't match its manifest is refused", not loader.install_addon_files(bad) and loader.error.contains("doesn't match"), loader.error)
	check("update: and nothing of it was written", read(addon.path_join("plugin.gd")) == "# 2.2.0\n")


# What Godot leaves next to the library on Windows (real names, seen 2026-12-23): out of git, and
# gone from the disk at the next start.
func _leftovers() -> void:
	var addon := _addon("leftovers")
	var repo := dir.path_join("leftovers")
	git(repo, ["init", "-q"])
	write(addon.path_join(".gitignore"), read("res://addons/godot_git/.gitignore"))
	var copy := LIBRARY.get_base_dir().path_join("~" + LIBRARY.get_file())
	var temporary: Array[String] = [copy + "~RF2f62f813.TMP", copy + "1444205.tmp", "bin/windows.x86_64.version1716260.tmp", LIBRARY + ".old"]
	var kept: Array[String] = [LIBRARY, "bin/windows.x86_64.version", "bin/linux/libgodot_git.linux.editor.x86_64.so", "plugin.gd", Loader.GDEXTENSION, Loader.MANIFEST]
	for file: String in temporary + kept + [copy, "plugin.gd1716261.tmp"]:
		write(addon.path_join(file), "x")
	FileAccess.set_hidden_attribute(addon.path_join(temporary[0]), true)
	var shown := git(repo, ["status", "--porcelain", "-uall"])
	check("leftovers: git shows none of them", not shown.contains("~") and not shown.to_lower().contains(".tmp") and not shown.contains(".old"), shown)
	check("leftovers: git still shows the addon's own files", kept.all(func(file: String) -> bool: return (shown + "\n").contains(file + "\n")), shown)
	Loader.new(addon).remove_old_files()
	check("leftovers: the next start removes them", not temporary.any(func(file: String) -> bool: return exists(addon.path_join(file))))
	check("leftovers: and nothing else", kept.all(func(file: String) -> bool: return exists(addon.path_join(file))) and exists(addon.path_join(copy)))


# --- Helpers ------------------------------------------------------------------

func _addon(p_name: String) -> String:
	var path := dir.path_join(p_name).path_join("addons/godot_git")
	DirAccess.make_dir_recursive_absolute(path)
	return path


func _library_bytes(p_version: String) -> PackedByteArray:
	return ("not really a library, version %s\n" % p_version).to_utf8_buffer()


func _manifest_for(p_version: String, p_library: PackedByteArray) -> Dictionary:
	return {
		"version": p_version,
		"release": "https://example.com/v%s/" % p_version,
		"releases": "https://example.com/{tag}/",
		"addon": { "plugin.gd": Loader.sha256(("# %s\n" % p_version).to_utf8_buffer()) },
		"platforms": {
			KEY: {
				"zip": "godot_git-v%s-windows-x86_64.zip" % p_version,
				"files": {
					Loader.GDEXTENSION: Loader.sha256(GDEXTENSION_TEXT.to_utf8_buffer()),
					LIBRARY: Loader.sha256(p_library),
				},
			},
		},
	}


func _write_manifest(p_addon: String, p_version: String, p_library: PackedByteArray) -> void:
	write(p_addon.path_join(Loader.MANIFEST), JSON.stringify(_manifest_for(p_version, p_library)))


# A platform zip as tools/package.py makes it, with p_library as the library; its manifest always
# lists the real library for p_version. p_complete false leaves the library out.
func _zip(p_name: String, p_version: String, p_library: PackedByteArray, p_complete := true, p_plugin := "") -> String:
	var path := dir.path_join(p_name + ".zip")
	var packer := ZIPPacker.new()
	packer.open(path)
	var files := {
		Loader.GDEXTENSION: GDEXTENSION_TEXT.to_utf8_buffer(),
		"plugin.gd": (p_plugin if p_plugin != "" else "# %s\n" % p_version).to_utf8_buffer(),
		Loader.MANIFEST: JSON.stringify(_manifest_for(p_version, _library_bytes(p_version))).to_utf8_buffer(),
	}
	if p_complete:
		files[LIBRARY] = p_library
	for file in files:
		packer.start_file("addons/godot_git/" + str(file))
		packer.write_file(files[file])
		packer.close_file()
	packer.close()
	return path
