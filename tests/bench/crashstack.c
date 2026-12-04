// Crash report of the bench, preloaded into OBS (run.sh, entry.sh). When OBS dies from SIGSEGV, SIGFPE, SIGBUS, SIGILL
// or SIGABRT, the signal, its si_code, the fault address (or the sender, for a signal sent by a process), the faulting
// thread and its stack (module path + offset of every frame) go to the file named by BENCH_CRASH_FILE and to stderr,
// the OBS log. Then the default action is restored and the signal raised again, so OBS still dies from it and the exit
// status stays 128 + signal.
//
// The handlers are installed from the constructor, before main: whoever installs one for the same signal later wins
// (OBS 32 and newer: SIGABRT). The handler makes only async-signal-safe calls, plus backtrace(), called once in the
// constructor so that the handler does not load libgcc_s, and dladdr(). It formats into a static buffer: a second
// thread that crashes while the first writes finds the default action back and ends the process.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <ucontext.h>
#include <unistd.h>

static const int kSignals[] = {SIGSEGV, SIGFPE, SIGBUS, SIGILL, SIGABRT};
static const char *const kNames[] = {"SIGSEGV", "SIGFPE", "SIGBUS", "SIGILL", "SIGABRT"};

static char g_path[512];
static char g_buf[32768];
static size_t g_len;

static void put(const char *s)
{
	size_t n = strlen(s);
	if (n > sizeof g_buf - g_len)
		n = sizeof g_buf - g_len;
	memcpy(g_buf + g_len, s, n);
	g_len += n;
}

static void put_num(uintptr_t v, unsigned base)
{
	char tmp[24];
	char *p = tmp + sizeof tmp;
	*--p = '\0';
	do {
		*--p = "0123456789abcdef"[v % base];
		v /= base;
	} while (v);
	if (base == 16)
		put("0x");
	put(p);
}

static void put_int(long v)
{
	if (v < 0) {
		put("-");
		v = -v;
	}
	put_num((uintptr_t)v, 10);
}

// "<module>+0x<offset> (<symbol>+0x<offset>)": the offset in the module is what addr2line takes.
static void put_where(uintptr_t addr)
{
	Dl_info info;
	put_num(addr, 16);
	if (!dladdr((void *)addr, &info) || !info.dli_fname) {
		put("  ?\n");
		return;
	}
	put("  ");
	put(info.dli_fname[0] ? info.dli_fname : "?");
	put("+");
	put_num(addr - (uintptr_t)info.dli_fbase, 16);
	if (info.dli_sname) {
		put(" (");
		put(info.dli_sname);
		put("+");
		put_num(addr - (uintptr_t)info.dli_saddr, 16);
		put(")");
	}
	put("\n");
}

static void on_signal(int sig, siginfo_t *si, void *uc_v)
{
	struct sigaction dfl;
	memset(&dfl, 0, sizeof dfl);
	dfl.sa_handler = SIG_DFL;
	for (size_t i = 0; i < sizeof kSignals / sizeof kSignals[0]; i++)
		sigaction(kSignals[i], &dfl, NULL);

	const char *name = "?";
	for (size_t i = 0; i < sizeof kSignals / sizeof kSignals[0]; i++)
		if (kSignals[i] == sig)
			name = kNames[i];
	char thread[17] = "";
	prctl(PR_GET_NAME, thread, 0, 0, 0);

	g_len = 0;
	put("==== crash: signal ");
	put_int(sig);
	put(" ");
	put(name);
	put(", si_code ");
	put_int(si->si_code);
	if (si->si_code <= 0) { // sent by a process (kill, tgkill, abort)
		put(", from pid ");
		put_int(si->si_pid);
	} else {
		put(", fault address ");
		put_num((uintptr_t)si->si_addr, 16);
	}
	put("; pid ");
	put_int(getpid());
	put(", thread ");
	put_int(gettid());
	put(" \"");
	put(thread);
	put("\"\npc ");
	put_where((uintptr_t)((ucontext_t *)uc_v)->uc_mcontext.gregs[REG_RIP]);

	void *frames[64];
	const int n = backtrace(frames, 64);
	for (int i = 0; i < n; i++) {
		put("#");
		put_int(i);
		put(" ");
		put_where((uintptr_t)frames[i]);
	}
	put("==== end of crash report\n");

	const int fd = open(g_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd >= 0) {
		(void)!write(fd, g_buf, g_len);
		close(fd);
	}
	(void)!write(STDERR_FILENO, g_buf, g_len);

	raise(sig); // blocked until this handler returns, then the default action
}

__attribute__((constructor)) static void crashstack_init(void)
{
	const char *path = getenv("BENCH_CRASH_FILE");
	if (!path || !path[0] || strlen(path) >= sizeof g_path)
		return;
	strcpy(g_path, path);
	// OBS's own child processes (browser, muxer) inherit the preload, but not the file
	unsetenv("BENCH_CRASH_FILE");

	void *warm[1];
	backtrace(warm, 1);

	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = on_signal;
	sa.sa_flags = SA_SIGINFO;
	sigemptyset(&sa.sa_mask);
	for (size_t i = 0; i < sizeof kSignals / sizeof kSignals[0]; i++)
		sigaction(kSignals[i], &sa, NULL);
}
