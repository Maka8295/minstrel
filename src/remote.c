/* Control from outside: "minstrel next" in a terminal or bound to a key
 * talks to the running player through a socket. */
#include "app.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

uint32_t remote_event_type;
static int listen_fd = -1;
static pthread_t thread;
static char sock_path[108];

static const char *socket_path(void)
{
	const char *e;

	if (sock_path[0])
		return sock_path;
	if ((e = getenv("MINSTREL_SOCKET")) && *e)
		snprintf(sock_path, sizeof(sock_path), "%s", e);
	else if ((e = getenv("XDG_RUNTIME_DIR")) && *e)
		snprintf(sock_path, sizeof(sock_path), "%s/minstrel.sock", e);
	else
		snprintf(sock_path, sizeof(sock_path), "/tmp/minstrel-%d.sock", (int)getuid());
	return sock_path;
}

static void *listen_main(void *arg)
{
	(void)arg;
	for (;;) {
		int fd = accept(listen_fd, NULL, NULL);
		char buf[512];
		ssize_t n;
		struct pollfd p;
		SDL_Event e;

		if (fd < 0) {
			if (errno == EINTR)
				continue;
			return NULL;
		}
		p.fd = fd;
		p.events = POLLIN;
		if (poll(&p, 1, 1000) <= 0 || (n = read(fd, buf, sizeof(buf) - 1)) <= 0) {
			close(fd);
			continue;
		}
		buf[n] = 0;
		buf[strcspn(buf, "\r\n")] = 0;
		/* the main thread runs it and answers on the socket */
		SDL_zero(e);
		e.type = remote_event_type;
		e.user.data1 = xstrdup(buf);
		e.user.data2 = (void *)(intptr_t)fd;
		SDL_PushEvent(&e);
	}
}

void remote_start(void)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX };

	remote_event_type = SDL_RegisterEvents(1);
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_path());
	unlink(addr.sun_path);
	listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (listen_fd < 0)
		return;
	if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(listen_fd, 8) < 0) {
		close(listen_fd);
		listen_fd = -1;
		return;
	}
	pthread_create(&thread, NULL, listen_main, NULL);
}

void remote_stop(void)
{
	if (listen_fd < 0)
		return;
	shutdown(listen_fd, SHUT_RDWR);
	close(listen_fd);
	listen_fd = -1;
	pthread_join(thread, NULL);
	unlink(socket_path());
}

int remote_send(const char *cmd, char *reply, size_t n)
{
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	size_t got = 0;
	struct pollfd p;

	reply[0] = 0;
	if (fd < 0)
		return -1;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_path());
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		close(fd);
		return -1;
	}
	if (write(fd, cmd, strlen(cmd)) < 0 || write(fd, "\n", 1) < 0) {
		close(fd);
		return -1;
	}
	p.fd = fd;
	p.events = POLLIN;
	while (got + 1 < n && poll(&p, 1, 3000) > 0) {
		ssize_t r = read(fd, reply + got, n - 1 - got);

		if (r <= 0)
			break;
		got += r;
	}
	reply[got] = 0;
	close(fd);
	return 0;
}
