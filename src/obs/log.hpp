#pragma once

#include <util/base.h>

#include <cstdarg>
#include <cstdio>

// All plugin log lines go through here so they carry one prefix.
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
	blog(level, "[jeetbot] %s", buf);
}
