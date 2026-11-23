#ifndef HAKIOS_M2M_H
#define HAKIOS_M2M_H

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define M2M_RECORD_MAX 1024

static inline void m2m_client(const char *role) { (void)role; }
static inline void m2m_watch_crashes(void) {}

static inline void m2m_log(char sev, const char *cat, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static inline void
m2m_log(char sev, const char *cat, const char *fmt, ...)
{
	if (sev != 'E' && sev != 'F' && sev != 'W' && getenv("HAKIOS_M2M") == NULL) {
		return;
	}
	static int con_fd = -2;
	if (con_fd == -2) {
		con_fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_CLOEXEC);
		if (con_fd < 0) {
			con_fd = STDERR_FILENO;
		}
	}
	char buf[M2M_RECORD_MAX + 64];
	const char *prog = getprogname();
	int head = snprintf(buf, sizeof(buf), "hakios-metal[%s:%d]: %c %s ",
	    prog ? prog : "?", (int)getpid(), sev, cat);
	if (head < 0 || (size_t)head >= sizeof(buf)) {
		return;
	}
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf + head, sizeof(buf) - (size_t)head, fmt, ap);
	va_end(ap);
	if (n < 0) {
		return;
	}
	int total = head + n;
	if ((size_t)total >= sizeof(buf) - 1) {
		total = (int)sizeof(buf) - 2;
	}
	if (total == 0 || buf[total - 1] != '\n') {
		buf[total++] = '\n';
	}
	(void)write(con_fd, buf, (size_t)total);
}

#endif /* HAKIOS_M2M_H */
