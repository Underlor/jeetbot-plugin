#pragma once

#include <util/base.h>

#include <cstdarg>
#include <cstdio>

// The module's name in the prefix of its log lines. Each module defines it once; the shared library is linked into each
// module, so a line written by shared code carries the name of the module it was linked into.
extern const char jb_log_name[];

// All log lines of a module go through here so they carry one prefix.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
inline void
jb_log(int level, const char *fmt, ...)
{
	char buf[1024];
	va_list args;
	va_start(args, fmt);
	vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);
	blog(level, "[%s] %s", jb_log_name, buf);
}
