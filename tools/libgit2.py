"""Builds libgit2 as a static library with CMake and wires it into a SCons environment.

libgit2 is configured once per platform/arch and installed into
build/libgit2/<platform>.<arch>/. Delete that folder (or pass
`rebuild_libgit2=yes`) to force a fresh build.
"""

import os
import shutil
import subprocess

LIBGIT2_OPTIONS = {
    "BUILD_SHARED_LIBS": "OFF",
    "BUILD_TESTS": "OFF",
    "BUILD_CLI": "OFF",
    "BUILD_EXAMPLES": "OFF",
    "BUILD_FUZZERS": "OFF",
    "USE_BUNDLED_ZLIB": "ON",
    # libgit2 needs regex on every fetch and push (url.*.insteadOf). Windows has no system regex,
    # so it gets the bundled PCRE2 (~150 KB); Linux and macOS use their own (set below).
    "REGEX_BACKEND": "builtin",
    "USE_HTTP_PARSER": "builtin",
    # Off: fetch and push for SSH remotes go through the git program (is_ssh_url in
    # src/git/git_cli.cpp), so libgit2's own SSH transport was never reached.
    "USE_SSH": "OFF",
    "USE_GSSAPI": "OFF",
}


def _run(cmd):
    print("libgit2: " + " ".join(cmd))
    subprocess.check_call(cmd)


def _visual_studio_generator():
    """The generator for the installed Visual Studio, or None to leave CMake's default.

    `-A <arch>` only works with Visual Studio's generators. A stock CMake defaults to the newest
    Visual Studio, but MSYS2's (often first on the PATH) defaults to Ninja and then fails with
    "Ninja does not support platform specification" (2026-12-16).
    """
    if os.environ.get("CMAKE_GENERATOR"):
        return None  # The user's own choice.
    generators = subprocess.run(["cmake", "--help"], capture_output=True, text=True).stdout
    generators = generators[generators.find("Generators") :].splitlines()
    default = next((line for line in generators if line.startswith("*")), "")
    if "Visual Studio" in default:
        return None
    vswhere = os.path.join(
        os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Microsoft Visual Studio", "Installer", "vswhere.exe"
    )
    if not os.path.isfile(vswhere):
        return None
    version = subprocess.run(
        [vswhere, "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationVersion"],
        capture_output=True,
        text=True,
    ).stdout.strip()
    if not version:
        return None
    prefix = "Visual Studio %s " % version.split(".")[0]  # "Visual Studio 18 2026"
    for line in generators:
        name = line.lstrip("* ").split("=")[0].strip()
        if name.startswith(prefix):
            return name
    return None


def _cmake_args(env):
    platform = env["platform"]
    arch = env["arch"]
    options = dict(LIBGIT2_OPTIONS)
    args = []

    if platform == "windows":
        if env.get("use_mingw", False):
            args += ["-G", "MinGW Makefiles"]
        else:
            generator = _visual_studio_generator()
            if generator:
                args += ["-G", generator]
            msvc_arch = {"x86_64": "x64", "x86_32": "Win32", "arm64": "ARM64"}.get(arch)
            if msvc_arch:
                args += ["-A", msvc_arch]
            options["STATIC_CRT"] = "ON" if env.get("use_static_cpp", True) else "OFF"
        # WinHTTP ships with Windows, so HTTPS needs no extra dependency.
        options["USE_HTTPS"] = "WinHTTP"
    elif platform == "macos":
        options["USE_HTTPS"] = "SecureTransport"
        options["USE_ICONV"] = "ON"
        # Both ship with every macOS: regcomp_l is libgit2's own default there, and zlib is
        # always present, so neither adds a dependency.
        options["REGEX_BACKEND"] = "regcomp_l"
        options["USE_BUNDLED_ZLIB"] = "OFF"
        options["CMAKE_OSX_ARCHITECTURES"] = "arm64;x86_64" if arch == "universal" else arch
        # Same minimum as the extension itself (set in SConstruct); must never be "default",
        # which would mean "the macOS version of the build machine".
        target = env.get("macos_deployment_target", "10.13")
        options["CMAKE_OSX_DEPLOYMENT_TARGET"] = "10.13" if target == "default" else target
    elif platform == "linux":
        # Loads OpenSSL at runtime, so the extension doesn't hard-depend on a libssl version.
        # OpenSSL 4's libssl.so.4 is a name libgit2 doesn't know yet; src/git/openssl_names.cpp adds it.
        options["USE_HTTPS"] = "OpenSSL-Dynamic"
        # Hashing never through OpenSSL: libgit2 would take SHA-256 from that same runtime-loaded
        # libssl, and hashes every config file it reads with it. Without a libssl it could load,
        # git_libgit2_init failed halfway and the first repository opened called a null pointer
        # (issue #8, Fedora 45 with only OpenSSL 4, 2026-12-21). SHA-1 is libgit2's own anyway.
        options["USE_SHA1"] = "CollisionDetection"
        options["USE_SHA256"] = "builtin"
        # glibc's POSIX regex (libgit2's patterns are all plain ERE). zlib stays bundled: a system
        # one would add a libz.so dependency.
        options["REGEX_BACKEND"] = "regcomp"
        options["CMAKE_POSITION_INDEPENDENT_CODE"] = "ON"
        # One section per function, so the extension's --gc-sections link can drop unused ones.
        options["CMAKE_C_FLAGS"] = "-ffunction-sections -fdata-sections"
    else:
        raise RuntimeError("libgit2 build is not set up for platform '%s' yet." % platform)

    args += ["-D%s=%s" % (k, v) for k, v in options.items()]
    return args


def _system_libs(env):
    platform = env["platform"]
    if platform == "windows":
        return ["winhttp", "rpcrt4", "crypt32", "ole32", "ws2_32", "secur32", "advapi32"]
    if platform == "linux":
        return ["pthread", "dl", "rt"]
    return ["iconv", "z"]  # macOS: its own zlib (USE_BUNDLED_ZLIB off).


def setup(env, root_dir):
    source_dir = os.path.join(root_dir, "thirdparty", "libgit2")
    if not os.path.isfile(os.path.join(source_dir, "CMakeLists.txt")):
        raise RuntimeError("thirdparty/libgit2 is empty. Run: git submodule update --init --recursive")

    triple = "%s.%s" % (env["platform"], env["arch"])
    build_dir = os.path.join(root_dir, "build", "libgit2", triple, "cmake")
    install_dir = os.path.join(root_dir, "build", "libgit2", triple, "install")
    lib_dir = os.path.join(install_dir, "lib")
    lib_file = "git2.lib" if env["platform"] == "windows" and not env.get("use_mingw", False) else "libgit2.a"

    if env.get("rebuild_libgit2", False):
        shutil.rmtree(os.path.dirname(build_dir), ignore_errors=True)

    if not env.GetOption("clean") and not os.path.isfile(os.path.join(lib_dir, lib_file)):
        if shutil.which("cmake") is None:
            raise RuntimeError("CMake is required to build libgit2 but was not found on PATH.")
        # Built for size: git work waits on the disk and network, not the CPU (see the measurements
        # by `optimize` in SConstruct); it took a quarter off the library.
        config = "MinSizeRel"
        _run(
            ["cmake", "-S", source_dir, "-B", build_dir, "-DCMAKE_BUILD_TYPE=" + config, "-DCMAKE_INSTALL_PREFIX=" + install_dir]
            + _cmake_args(env)
        )
        _run(["cmake", "--build", build_dir, "--config", config, "--parallel"])
        _run(["cmake", "--install", build_dir, "--config", config])

    env.Append(CPPPATH=[os.path.join(install_dir, "include")])
    env.Append(LIBPATH=[lib_dir])
    env.Append(LIBS=["git2"] + _system_libs(env))
    if env["platform"] == "macos":
        env.Append(LINKFLAGS=["-framework", "CoreFoundation", "-framework", "Security"])
