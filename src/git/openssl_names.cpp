// OpenSSL 4 for libgit2 on Linux.
//
// libgit2 loads OpenSSL at runtime there (USE_HTTPS=OpenSSL-Dynamic in tools/libgit2.py) and tries
// libssl.so.1.1, .so.1.0.0, .so.10 and .so.3, in that order (1.9.8, and its main branch as of
// 2026-12-21). OpenSSL 4 is libssl.so.4, so on a distribution that only has that (Fedora 45),
// HTTPS had no library (issue #8). Rather than patch libgit2, the Linux link wraps dlopen
// (-Wl,--wrap=dlopen in SConstruct): its last try, libssl.so.3, falls back to libssl.so.4.
// OpenSSL 4 exports every function libgit2 requires (checked against Fedora 45's 4.0.3); the ones
// it lacks are the same optional pre-1.1 names OpenSSL 3 already dropped.
// Remove this, and the link flag, once libgit2 knows libssl.so.4 itself.

#ifdef __linux__

#include <dlfcn.h>

#include <cstring>

extern "C" void *__real_dlopen(const char *p_file, int p_mode);

extern "C" void *__wrap_dlopen(const char *p_file, int p_mode) {
	void *handle = __real_dlopen(p_file, p_mode);
	if (!handle && p_file && std::strcmp(p_file, "libssl.so.3") == 0) {
		handle = __real_dlopen("libssl.so.4", p_mode);
	}
	return handle;
}

#endif
