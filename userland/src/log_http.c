/*
 * log_http: lightweight Wi-Fi HTTP server (port 8080) on iOS for live log & file inspection.
 */
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

static void send_str(int c, const char *status, const char *ctype, const char *body, size_t len) {
	char hdr[512];
	int hn = snprintf(hdr, sizeof(hdr),
	    "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\nCache-Control: no-store\r\n\r\n",
	    status, ctype, len);
	send(c, hdr, (size_t)hn, 0);
	size_t off = 0;
	while (off < len) {
		ssize_t w = send(c, body + off, len - off, 0);
		if (w <= 0) break;
		off += (size_t)w;
	}
}

static void unescape(char *s) {
	char *to = s;
	for (; *s; s++) {
		if (*s == '%' && s[1] && s[2]) {
			char h[3] = { s[1], s[2], 0 };
			*to++ = (char)strtol(h, NULL, 16);
			s += 2;
		} else {
			*to++ = *s;
		}
	}
	*to = 0;
}

static void send_file_path(int c, const char *path) {
	int fd = open(path, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		if (fd >= 0) close(fd);
		char msg[256];
		int n = snprintf(msg, sizeof(msg), "Not found: %s (%s)\n", path, strerror(errno));
		send_str(c, "404 Not Found", "text/plain", msg, (size_t)n);
		return;
	}
	char hdr[256];
	int hn = snprintf(hdr, sizeof(hdr),
	    "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: %lld\r\nConnection: close\r\nCache-Control: no-store\r\n\r\n",
	    (long long)st.st_size);
	send(c, hdr, (size_t)hn, 0);
	char *buf = malloc(65536);
	if (buf) {
		ssize_t n;
		while ((n = read(fd, buf, 65536)) > 0) {
			ssize_t off = 0;
			while (off < n) {
				ssize_t w = send(c, buf + off, (size_t)(n - off), 0);
				if (w <= 0) goto done;
				off += w;
			}
		}
	}
done:
	free(buf);
	close(fd);
}

static int run_cmd(const char *exe, char *const argv[], int *status_out) {
	extern char **environ;
	pid_t pid = -1;
	int st = -1;
	int rc = posix_spawn(&pid, exe, NULL, NULL, argv, environ);
	if (rc == 0 && pid > 0) {
		waitpid(pid, &st, 0);
	}
	if (status_out) {
		*status_out = WIFEXITED(st) ? WEXITSTATUS(st) : st;
	}
	return rc;
}

static int rm_rf(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) {
		return -1;
	}
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(path);
		if (!d) {
			return -1;
		}
		int rc = 0, saved_errno = 0;
		struct dirent *de;
		while ((de = readdir(d)) != NULL) {
			if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
				continue;
			}
			size_t len = strlen(path) + 1 + strlen(de->d_name) + 1;
			char *sub = malloc(len);
			if (!sub) {
				saved_errno = ENOMEM;
				rc = -1;
				break;
			}
			snprintf(sub, len, "%s/%s", path, de->d_name);
			if (rm_rf(sub) != 0) {
				saved_errno = errno;
				rc = -1;
			}
			free(sub);
			if (rc != 0) {
				break;
			}
		}
		closedir(d);
		if (rc != 0) {
			errno = saved_errno;
			return -1;
		}
		return rmdir(path);
	}
	return unlink(path);
}

static int valid_var_subpath(const char *path) {
	static const char prefix[] = "/private/var/";
	const size_t plen = sizeof(prefix) - 1;
	if (!path || strncmp(path, prefix, plen) != 0) {
		return 0;
	}
	const char *rest = path + plen;
	if (*rest == '\0' || *rest == '/') {
		return 0;
	}
	const char *slash = strchr(rest, '/');
	if (!slash || slash[1] == '\0' || strstr(path, "//") != NULL) {
		return 0;
	}
	for (const char *p = rest; *p; ) {
		const char *next = strchr(p, '/');
		size_t clen = next ? (size_t)(next - p) : strlen(p);
		if ((clen == 1 && p[0] == '.') || (clen == 2 && p[0] == '.' && p[1] == '.')) {
			return 0;
		}
		if (!next) {
			break;
		}
		p = next + 1;
	}
	return 1;
}

static void handle_install_ipa(int c, const char *ipa) {
	struct stat st;
	if (!valid_var_subpath(ipa)) {
		send_str(c, "400 Bad Request", "text/plain", "invalid ipa path\n", 17);
		return;
	}
	if (stat(ipa, &st) != 0 || !S_ISREG(st.st_mode)) {
		send_str(c, "404 Not Found", "text/plain", "ipa not found\n", 14);
		return;
	}
	char stage[] = "/private/var/tmp/ipa_stage.XXXXXX";
	if (!mkdtemp(stage)) {
		char msg[256];
		int ml = snprintf(msg, sizeof(msg), "mkdtemp failed: %s\n", strerror(errno));
		send_str(c, "500 Error", "text/plain", msg, (size_t)ml);
		return;
	}
	char *uz_argv[] = { "/var/jb/usr/bin/unzip", "-oq", (char *)(uintptr_t)ipa, "-d", stage, NULL };
	int uz_st = -1;
	int uz_rc = run_cmd("/var/jb/usr/bin/unzip", uz_argv, &uz_st);
	if (uz_rc != 0 || uz_st != 0) {
		char msg[256];
		int ml = snprintf(msg, sizeof(msg), "unzip failed: spawn=%d status=%d\n", uz_rc, uz_st);
		rm_rf(stage);
		send_str(c, "500 Error", "text/plain", msg, (size_t)ml);
		return;
	}
	char payload_dir[128];
	snprintf(payload_dir, sizeof(payload_dir), "%s/Payload", stage);
	DIR *pd = opendir(payload_dir);
	char app_name[512] = "";
	if (pd) {
		struct dirent *de;
		while ((de = readdir(pd)) != NULL) {
			size_t dl = strlen(de->d_name);
			if (dl > 4 && de->d_name[0] != '.' && strcmp(de->d_name + dl - 4, ".app") == 0) {
				snprintf(app_name, sizeof(app_name), "%s", de->d_name);
				break;
			}
		}
		closedir(pd);
	}
	if (!app_name[0]) {
		rm_rf(stage);
		send_str(c, "500 Error", "text/plain", "no Payload/*.app in ipa\n", 24);
		return;
	}
	char src[1024], dst[1024];
	snprintf(src, sizeof(src), "%s/%s", payload_dir, app_name);
	snprintf(dst, sizeof(dst), "/private/var/Applications/%s", app_name);
	mkdir("/private/var/Applications", 0755);
	if (lstat(dst, &st) == 0) {
		char *uargv[] = { "/redwood/bin/reg_app", "-u", dst, NULL };
		int ust = -1;
		run_cmd("/redwood/bin/reg_app", uargv, &ust);
		rm_rf(dst);
	}
	if (rename(src, dst) != 0) {
		char msg[2300];
		int ml = snprintf(msg, sizeof(msg), "rename(%s -> %s): %s\n", src, dst, strerror(errno));
		rm_rf(stage);
		send_str(c, "500 Error", "text/plain", msg, (size_t)ml);
		return;
	}
	char *rargv[] = { "/redwood/bin/reg_app", dst, NULL };
	int reg_st = -1;
	int reg_rc = run_cmd("/redwood/bin/reg_app", rargv, &reg_st);
	rm_rf(stage);
	char msg[1280];
	int ml = snprintf(msg, sizeof(msg), "installed %s (reg_app=%d)\n", dst, reg_rc == 0 ? reg_st : -1);
	send_str(c, (reg_rc == 0 && reg_st == 0) ? "200 OK" : "500 Error", "text/plain", msg, (size_t)ml);
}

static void *serve(void *arg) {
	int c = (int)(intptr_t)arg;
	char req[8192];
	ssize_t n = 0;
	while (n < (ssize_t)sizeof(req) - 1) {
		ssize_t r = recv(c, req + n, sizeof(req) - 1 - (size_t)n, 0);
		if (r <= 0) break;
		n += r;
		req[n] = 0;
		if (strstr(req, "\r\n\r\n") != NULL) break;
	}
	if (n <= 0) { close(c); return NULL; }
	char method[16] = "", target[2048] = "";
	if (sscanf(req, "%15s %2047s", method, target) != 2) { close(c); return NULL; }
	char *hdr_end = strstr(req, "\r\n\r\n");
	size_t body_in_hdr = hdr_end ? (size_t)(n - (hdr_end + 4 - req)) : 0;

	if (strcmp(target, "/") == 0) {
		static const char idx[] =
		    "HakiOS Note8 Log Server\n"
		    "  /bt.log\n"
		    "  /media.log\n"
		    "  /diag\n"
		    "  /bt_hci\n"
		    "  /bt_hci_clear\n"
		    "  /lockdown.log\n"
		    "  /wifi.log\n"
		    "  /net_stat\n"
		    "  /mdns.log\n"
		    "  /airplay.log\n"
		    "  /mdns\n"
		    "  /ls?dir=/private/var/tmp\n"
		    "  /file?path=/private/var/preferences/SystemConfiguration/preferences.plist\n"
		    "  /ps\n"
		    "  /reg_app?path=/private/var/Applications/App.app\n"
		    "  /unreg_app?path=/private/var/Applications/App.app\n"
		    "  /rm?path=/private/var/Applications/App.app\n"
		    "  /install_ipa?ipa=/private/var/tmp/app.ipa\n"
		    "  /twrp\n";
		send_str(c, "200 OK", "text/plain", idx, sizeof(idx) - 1);
	} else if (strcmp(target, "/bt.log") == 0) {
		send_file_path(c, "/private/var/tmp/bt.log");
	} else if (strcmp(target, "/media.log") == 0) {
		send_file_path(c, "/private/var/tmp/media.log");
	} else if (strncmp(target, "/file?path=", 11) == 0) {
		unescape(target + 11);
		send_file_path(c, target + 11);
	} else if (strncmp(target, "/ls?dir=", 8) == 0) {
		unescape(target + 8);
		DIR *d = opendir(target + 8);
		if (!d) {
			char msg[256];
			int ml = snprintf(msg, sizeof(msg), "opendir(%s): %s\n", target + 8, strerror(errno));
			send_str(c, "404 Not Found", "text/plain", msg, (size_t)ml);
		} else {
			char *out = malloc(65536);
			size_t off = 0;
			struct dirent *de;
			while (out && (de = readdir(d)) != NULL && off + 512 < 65536) {
				char full[1024];
				struct stat st;
				snprintf(full, sizeof(full), "%s/%s", target + 8, de->d_name);
				if (lstat(full, &st) == 0) {
					off += (size_t)snprintf(out + off, 65536 - off, "%06o %10lld %s\n",
					    (unsigned)(st.st_mode & 07777), (long long)st.st_size, de->d_name);
				} else {
					off += (size_t)snprintf(out + off, 65536 - off, "? %s\n", de->d_name);
				}
			}
			closedir(d);
			send_str(c, "200 OK", "text/plain", out ? out : "", out ? off : 0);
			free(out);
		}
	} else if (strcmp(target, "/bt_hci") == 0) {
		char *buf = malloc(33000);
		size_t sz = 32999;
		if (buf && sysctlbyname("kern.hakios.bt_log", buf, &sz, NULL, 0) == 0) {
			buf[sz] = 0;
			send_str(c, "200 OK", "text/plain", buf, strlen(buf));
		} else {
			char msg[64];
			int ml = snprintf(msg, sizeof(msg), "bt_log err=%d\n", errno);
			send_str(c, "500 Error", "text/plain", msg, (size_t)ml);
		}
		free(buf);
	} else if (strcmp(target, "/bt_hci_clear") == 0) {
		const char z = '0';
		sysctlbyname("kern.hakios.bt_log", NULL, NULL, (void *)&z, 1);
		send_str(c, "200 OK", "text/plain", "cleared\n", 8);
	} else if (strcmp(target, "/wifi.log") == 0) {
		char *buf = malloc(33000);
		size_t sz = 32999;
		if (buf && sysctlbyname("kern.hakios.wifi_log", buf, &sz, NULL, 0) == 0) {
			buf[sz] = 0;
			send_str(c, "200 OK", "text/plain", buf, strlen(buf));
		} else {
			send_str(c, "500 Error", "text/plain", "wifi_log failed\n", 16);
		}
		free(buf);
	} else if (strcmp(target, "/net_stat") == 0) {
		char buf[1024] = "";
		size_t sz = sizeof(buf) - 1;
		if (sysctlbyname("kern.hakios.net_stat", buf, &sz, NULL, 0) == 0) {
			send_str(c, "200 OK", "text/plain", buf, strlen(buf));
		} else {
			send_str(c, "500 Error", "text/plain", "net_stat failed\n", 16);
		}
	} else if (strcmp(target, "/mdns.log") == 0) {
		send_file_path(c, "/private/var/tmp/mdns.log");
	} else if (strcmp(target, "/airplay.log") == 0) {
		send_file_path(c, "/private/var/tmp/airplay.log");
	} else if (strcmp(target, "/mdns") == 0) {
		char *out = malloc(16384);
		size_t off = 0;
		int u = socket(AF_INET, SOCK_DGRAM, 0);
		if (u >= 0 && out) {
			int on = 1;
			setsockopt(u, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
			setsockopt(u, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on));
			struct sockaddr_in b = {0};
			b.sin_family = AF_INET;
			b.sin_port = htons(5353);
			b.sin_addr.s_addr = htonl(INADDR_ANY);
			int brc = bind(u, (struct sockaddr *)&b, sizeof(b));
			struct in_addr ifa_ip = { .s_addr = htonl(INADDR_ANY) };
			struct ifaddrs *ifap = NULL;
			if (getifaddrs(&ifap) == 0) {
				for (struct ifaddrs *p = ifap; p; p = p->ifa_next) {
					if (p->ifa_name && strcmp(p->ifa_name, "en0") == 0 && p->ifa_addr && p->ifa_addr->sa_family == AF_INET) {
						ifa_ip = ((struct sockaddr_in *)p->ifa_addr)->sin_addr;
						break;
					}
				}
				freeifaddrs(ifap);
			}
			setsockopt(u, IPPROTO_IP, IP_MULTICAST_IF, &ifa_ip, sizeof(ifa_ip));
			struct ip_mreq m = {{0}};
			m.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
			m.imr_interface = ifa_ip;
			int mrc = setsockopt(u, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof(m));
			struct timeval tv = {1, 500000};
			setsockopt(u, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
			static const uint8_t q_services[] = {0,0,0,0,0,1,0,0,0,0,0,0,9,'_','s','e','r','v','i','c','e','s',7,'_','d','n','s','-','s','d',4,'_','u','d','p',5,'l','o','c','a','l',0,0,12,0,1};
			static const uint8_t q_airplay[]  = {0,0,0,0,0,1,0,0,0,0,0,0,8,'_','a','i','r','p','l','a','y',4,'_','t','c','p',5,'l','o','c','a','l',0,0,12,0,1};
			static const uint8_t q_raop[]     = {0,0,0,0,0,1,0,0,0,0,0,0,5,'_','r','a','o','p',4,'_','t','c','p',5,'l','o','c','a','l',0,0,12,0,1};
			struct sockaddr_in dst = {0};
			dst.sin_family = AF_INET;
			dst.sin_port = htons(5353);
			dst.sin_addr.s_addr = inet_addr("224.0.0.251");
			ssize_t s1 = sendto(u, q_services, sizeof(q_services), 0, (struct sockaddr *)&dst, sizeof(dst));
			ssize_t s2 = sendto(u, q_airplay, sizeof(q_airplay), 0, (struct sockaddr *)&dst, sizeof(dst));
			ssize_t s3 = sendto(u, q_raop, sizeof(q_raop), 0, (struct sockaddr *)&dst, sizeof(dst));
			off += (size_t)snprintf(out + off, 16384 - off, "bind=%d mcast_join=%d(%d) sent=%zd,%zd,%zd\n", brc, mrc, errno, s1, s2, s3);
			uint8_t pkt[1500];
			struct sockaddr_in from;
			socklen_t fl = sizeof(from);
			int cnt = 0;
			while (cnt < 20 && off + 256 < 16384) {
				ssize_t r = recvfrom(u, pkt, sizeof(pkt), 0, (struct sockaddr *)&from, &fl);
				if (r <= 0) break;
				cnt++;
				off += (size_t)snprintf(out + off, 16384 - off, "pkt %d from %s:%u len=%zd: ", cnt, inet_ntoa(from.sin_addr), ntohs(from.sin_port), r);
				for (ssize_t i = 12; i < r && off + 4 < 16384; i++) {
					char ch = (pkt[i] >= 32 && pkt[i] < 127) ? (char)pkt[i] : '.';
					out[off++] = ch;
				}
				out[off++] = '\n';
			}
			close(u);
			send_str(c, "200 OK", "text/plain", out, off);
		} else {
			send_str(c, "500 Error", "text/plain", "socket failed\n", 14);
		}
		free(out);
	} else if (strcmp(target, "/lockdown.log") == 0) {
		send_file_path(c, "/private/var/tmp/lockdown.log");
	} else if (strcmp(target, "/media.log") == 0) {
		send_file_path(c, "/private/var/tmp/media.log");
	} else if (strcmp(target, "/diag") == 0) {
		char buf[4096] = "";
		size_t sz = sizeof(buf) - 1;
		if (sysctlbyname("kern.hakios.audio_diag", buf, &sz, NULL, 0) != 0) {
			snprintf(buf, sizeof(buf), "audio_diag err=%d\n", errno);
		}
		send_str(c, "200 OK", "text/plain", buf, strlen(buf));
	} else if (strcmp(target, "/ml3") == 0) {
		dlopen("/System/Library/PrivateFrameworks/MusicLibrary.framework/MusicLibrary", RTLD_NOW);
		void *objc = dlopen("/usr/lib/libobjc.A.dylib", RTLD_NOW);
		void *(*p_getClass)(const char *) = objc ? dlsym(objc, "objc_getClass") : NULL;
		void **(*p_copyMethods)(void *, unsigned int *) = objc ? dlsym(objc, "class_copyMethodList") : NULL;
		void *(*p_getName)(void *) = objc ? dlsym(objc, "method_getName") : NULL;
		const char *(*p_getEnc)(void *) = objc ? dlsym(objc, "method_getTypeEncoding") : NULL;
		const char *(*p_selName)(void *) = objc ? dlsym(objc, "sel_getName") : NULL;
		char *out = malloc(65536);
		size_t off = 0;
		if (out && p_getClass && p_copyMethods && p_getName && p_selName) {
			const char *names[] = {"ML3ClientImportSession", "ML3ClientImportItem", "ML3ClientImportSessionConfiguration", "MIPMediaItem", "MIPSong", "MIPMultiverseIdentifier", "ML3MusicLibrary"};
			for (int i = 0; i < 7; i++) {
				void *cls = p_getClass(names[i]);
				off += (size_t)snprintf(out + off, 65536 - off, "=== %s (%p) ===\n", names[i], cls);
				if (!cls) continue;
				unsigned int cnt = 0;
				void **ms = p_copyMethods(cls, &cnt);
				for (unsigned int j = 0; j < cnt && off + 256 < 65536; j++) {
					const char *sn = p_selName(p_getName(ms[j]));
					const char *enc = p_getEnc ? p_getEnc(ms[j]) : "";
					off += (size_t)snprintf(out + off, 65536 - off, "  - %s [%s]\n", sn ? sn : "?", enc ? enc : "");
				}
				free(ms);
			}
			send_str(c, "200 OK", "text/plain", out, off);
		} else {
			send_str(c, "500 Error", "text/plain", "objc dlopen failed\n", 19);
		}
		free(out);
	} else if (strcmp(target, "/usb") == 0) {
		char out[8192], st[128] = "", diag[4096] = "";
		uint64_t resets = 0, restarts = 0, bin = 0, bout = 0;
		size_t l1 = sizeof(st) - 1, l2 = sizeof(diag) - 1, lq = sizeof(uint64_t);
		sysctlbyname("kern.hakios.usb.state", st, &l1, NULL, 0);
		sysctlbyname("kern.hakios.usb.resets", &resets, &lq, NULL, 0); lq = sizeof(uint64_t);
		sysctlbyname("kern.hakios.usb.restarts", &restarts, &lq, NULL, 0); lq = sizeof(uint64_t);
		sysctlbyname("kern.hakios.usb.bytes_in", &bin, &lq, NULL, 0); lq = sizeof(uint64_t);
		sysctlbyname("kern.hakios.usb.bytes_out", &bout, &lq, NULL, 0);
		sysctlbyname("kern.hakios.usb.diag", diag, &l2, NULL, 0);
		int ol = snprintf(out, sizeof(out), "state=%s resets=%llu restarts=%llu in=%llu out=%llu\n%s\n",
		    st, resets, restarts, bin, bout, diag);
		send_str(c, "200 OK", "text/plain", out, (size_t)ol);
	} else if (strcmp(target, "/xpc") == 0) {
		extern kern_return_t bootstrap_look_up(mach_port_t bp, const char *name, mach_port_t *sp);
		const char *svcs[] = {
			"com.apple.coremedia.routediscoverer.xpc",
			"com.apple.coremedia.routingcontext.xpc",
			"com.apple.coremedia.routingsessionmanager.xpc",
			"com.apple.airplay.sender.xpc",
			"com.apple.mediaremoted.xpc",
		};
		char out[2048];
		size_t off = 0;
		for (int i = 0; i < 5; i++) {
			mach_port_t sp = MACH_PORT_NULL;
			kern_return_t kr = bootstrap_look_up(bootstrap_port, svcs[i], &sp);
			off += (size_t)snprintf(out + off, sizeof(out) - off, "%s: kr=%d port=0x%x\n", svcs[i], kr, sp);
		}
		send_str(c, "200 OK", "text/plain", out, off);
	} else if (strcmp(target, "/ps") == 0) {
		int mib[3] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL };
		size_t sz = 0;
		sysctl(mib, 3, NULL, &sz, NULL, 0);
		struct kinfo_proc *kp = sz ? malloc(sz) : NULL;
		if (kp && sysctl(mib, 3, kp, &sz, NULL, 0) == 0) {
			int cnt = (int)(sz / sizeof(struct kinfo_proc));
			char *out = malloc(65536);
			size_t off = 0;
			for (int i = 0; i < cnt && out && off + 128 < 65536; i++) {
				off += (size_t)snprintf(out + off, 65536 - off, "%5d %5d %s\n",
				    kp[i].kp_proc.p_pid, kp[i].kp_eproc.e_ppid, kp[i].kp_proc.p_comm);
			}
			send_str(c, "200 OK", "text/plain", out ? out : "", out ? off : 0);
			free(out);
		} else {
			send_str(c, "500 Error", "text/plain", "sysctl proc failed\n", 19);
		}
		free(kp);
	} else if (strncmp(target, "/reg_app?path=", 14) == 0 || strncmp(target, "/unreg_app?path=", 16) == 0) {
		int unreg = (target[1] == 'u');
		const char *path = target + (unreg ? 16 : 14);
		unescape((char *)(uintptr_t)path);
		char *argv_reg[] = { "/redwood/bin/reg_app", (char *)(uintptr_t)path, NULL };
		char *argv_unreg[] = { "/redwood/bin/reg_app", "-u", (char *)(uintptr_t)path, NULL };
		int st = -1;
		int rc = run_cmd("/redwood/bin/reg_app", unreg ? argv_unreg : argv_reg, &st);
		char msg[2300];
		int ml = snprintf(msg, sizeof(msg), "%s(%s): spawn=%d status=%d\n",
		    unreg ? "unreg_app" : "reg_app", path, rc, st);
		send_str(c, (rc == 0 && st == 0) ? "200 OK" : "500 Error", "text/plain", msg, (size_t)ml);
	} else if (strncmp(target, "/rm?path=", 9) == 0) {
		unescape(target + 9);
		char clean[2048];
		snprintf(clean, sizeof(clean), "%s", target + 9);
		size_t clen = strlen(clean);
		while (clen > 1 && clean[clen - 1] == '/') {
			clean[--clen] = '\0';
		}
		if (!valid_var_subpath(clean)) {
			send_str(c, "400 Bad Request", "text/plain", "invalid /private/var subpath\n", 29);
		} else if (rm_rf(clean) == 0) {
			char msg[2300];
			int ml = snprintf(msg, sizeof(msg), "removed %s\n", clean);
			send_str(c, "200 OK", "text/plain", msg, (size_t)ml);
		} else {
			char msg[2300];
			int ml = snprintf(msg, sizeof(msg), "rm(%s): %s\n", clean, strerror(errno));
			send_str(c, "500 Error", "text/plain", msg, (size_t)ml);
		}
	} else if (strncmp(target, "/install_ipa?ipa=", 17) == 0) {
		unescape(target + 17);
		handle_install_ipa(c, target + 17);
	} else if (strcmp(target, "/twrp") == 0) {
		send_str(c, "200 OK", "text/plain", "Rebooting to TWRP...\n", 21);
		close(c);
		usleep(100000);
		sysctlbyname("kern.hakios.say", NULL, NULL, "twrp", 4);
		return NULL;
	} else if (strcmp(method, "POST") == 0 && strncmp(target, "/put?path=", 10) == 0 && hdr_end) {
		unescape(target + 10);
		const char *path = target + 10;
		long long clen = -1;
		for (char *p = req; p < hdr_end; p++) {
			if (strncasecmp(p, "Content-Length:", 15) == 0) {
				clen = strtoll(p + 15, NULL, 10);
				break;
			}
		}
		if (clen < 0) {
			send_str(c, "400 Bad Request", "text/plain", "need Content-Length\n", 20);
		} else {
			char tmp[2048];
			snprintf(tmp, sizeof(tmp), "%s", path);
			for (char *q = tmp + 1; *q; q++) {
				if (*q == '/') { *q = 0; mkdir(tmp, 0755); if (strncmp(tmp, "/private/var/mobile/", 20) == 0) chown(tmp, 501, 501); *q = '/'; }
			}
			int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
			if (fd < 0) {
				char msg[256];
				int ml = snprintf(msg, sizeof(msg), "open(%s): %s\n", path, strerror(errno));
				send_str(c, "500 Error", "text/plain", msg, (size_t)ml);
			} else {
				long long left = clen;
				if (body_in_hdr > 0) {
					size_t w = (long long)body_in_hdr > left ? (size_t)left : body_in_hdr;
					write(fd, hdr_end + 4, w);
					left -= (long long)w;
				}
				char *buf = malloc(65536);
				while (buf && left > 0) {
					size_t ask = left > 65536 ? 65536 : (size_t)left;
					ssize_t r = recv(c, buf, ask, 0);
					if (r <= 0) break;
					write(fd, buf, (size_t)r);
					left -= r;
				}
				free(buf);
				close(fd);
				if (strncmp(path, "/private/var/mobile/", 20) == 0) chown(path, 501, 501);
				char msg[128];
				int ml = snprintf(msg, sizeof(msg), "wrote %lld bytes (left %lld)\n", clen - left, left);
				send_str(c, left == 0 ? "200 OK" : "500 Partial", "text/plain", msg, (size_t)ml);
			}
		}
	} else {
		send_str(c, "404 Not Found", "text/plain", "unknown route\n", 14);
	}
	close(c);
	return NULL;
}

int main(void) {
	signal(SIGPIPE, SIG_IGN);
	int s = socket(AF_INET, SOCK_STREAM, 0), on = 1;
	if (s < 0) return 1;
	setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	struct sockaddr_in a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons(8080);
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(s, 16) != 0) {
		printf("log_http: bind/listen failed: %d\n", errno);
		return 1;
	}
	printf("log_http: listening on 0.0.0.0:8080\n");
	fflush(stdout);
	for (;;) {
		int c = accept(s, NULL, NULL);
		if (c >= 0) {
			pthread_t t;
			if (pthread_create(&t, NULL, serve, (void *)(intptr_t)c) == 0) pthread_detach(t);
			else close(c);
		}
	}
}
