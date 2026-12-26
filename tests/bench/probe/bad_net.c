/* Preloaded into link_probe, for the bad networks that cannot be made from outside the process:
 *  - looking up a name under .slow.test takes a minute, as with a DNS server whose packets are lost;
 *  - with PROBE_SNDBUF=<bytes> every connection gets a send buffer of that size, so that a slow reader makes the sender
 *    block within a second and messages leave in pieces;
 *  - with PROBE_FULL=<path>, while that file exists the connection takes not one byte more, although input still
 *    arrives: a send buffer that is full to the last byte;
 *  - with PROBE_JAMMED=<path>, while that file exists it takes not one byte more either, but poll() goes on reporting
 *    room: the instant after a short write in which the peer has read something, drawn out. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int connection = -1; /* the descriptor of the last connect() */

static int flagged(const char *variable)
{
	const char *flag = getenv(variable);
	return flag && access(flag, F_OK) == 0;
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res)
{
	int (*real)(const char *, const char *, const struct addrinfo *, struct addrinfo **);
	const size_t n = node ? strlen(node) : 0;
	if (n > 10 && strcmp(node + n - 10, ".slow.test") == 0) {
		sleep(60);
		return EAI_AGAIN;
	}
	*(void **)&real = dlsym(RTLD_NEXT, "getaddrinfo");
	return real(node, service, hints, res);
}

int connect(int fd, const struct sockaddr *address, socklen_t length)
{
	int (*real)(int, const struct sockaddr *, socklen_t);
	const char *size = getenv("PROBE_SNDBUF");
	if (size) {
		const int bytes = atoi(size);
		setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes));
	}
	if (address->sa_family == AF_INET || address->sa_family == AF_INET6)
		connection = fd;
	*(void **)&real = dlsym(RTLD_NEXT, "connect");
	return real(fd, address, length);
}

ssize_t send(int fd, const void *buffer, size_t length, int flags)
{
	ssize_t (*real)(int, const void *, size_t, int);
	if (fd == connection && (flagged("PROBE_FULL") || flagged("PROBE_JAMMED"))) {
		errno = EAGAIN;
		return -1;
	}
	*(void **)&real = dlsym(RTLD_NEXT, "send");
	return real(fd, buffer, length, flags);
}

int poll(struct pollfd *fds, nfds_t count, int timeout)
{
	int (*real)(struct pollfd *, nfds_t, int);
	int ready;
	nfds_t i;
	*(void **)&real = dlsym(RTLD_NEXT, "poll");
	ready = real(fds, count, timeout);
	if (ready > 0 && flagged("PROBE_FULL")) {
		for (i = 0; i < count; i++) {
			if (fds[i].fd != connection || !(fds[i].revents & POLLOUT))
				continue;
			fds[i].revents &= ~POLLOUT;
			if (!fds[i].revents)
				ready--;
		}
	}
	return ready;
}
