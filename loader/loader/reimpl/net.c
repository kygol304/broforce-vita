/* Offline sockets, Android layout. Broforce opens a UDP socket even for a local game and stops if that fails.
 * Nothing leaves the console: datagrams are dropped, nothing is ever received, only local names resolve. */
#include "reimpl/net.h"
#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "reimpl/pthr.h"
#include "utils/logger.h"
#include "utils/paths.h"

int usleep_soloader(unsigned us);   /* lets the garbage collector run meanwhile */
void gc_safepoint(void);

#define MAX_FD 1024
#define NONBLOCK_ANDROID 0x800
#define LOCALHOST 0x0100007f   /* 127.0.0.1, network order */

typedef struct { uint16_t family, port; uint32_t addr; uint8_t zero[8]; } sin_android;
typedef struct { uint8_t used, dgram, nonblock; uint16_t port; uint32_t addr; int rcvbuf, sndbuf; } sock_t;
static sock_t g_s[MAX_FD];
static uint16_t swap16(uint16_t v) { return (uint16_t) (v << 8 | v >> 8); }
static sock_t *get(int fd) { return fd >= 0 && fd < MAX_FD && g_s[fd].used ? &g_s[fd] : NULL; }
#define SOCK(fd) sock_t *s = get(fd); if (!s) { errno = EBADF; return -1; }

int net_is_socket(int fd) { return get(fd) != NULL; }
void net_closed(int fd) { if (fd >= 0 && fd < MAX_FD) memset(&g_s[fd], 0, sizeof g_s[fd]); }

int net_socket(int family, int type, int proto) {
    (void) proto;
    if (family != 2) { errno = EAFNOSUPPORT; return -1; }
    int fd = open(game_file(DATA_PATH "libmono.so"), O_RDONLY);   /* a real descriptor, so the number is unique */
    if (fd < 0 || fd >= MAX_FD) { if (fd >= 0) close(fd); errno = EMFILE; return -1; }
    memset(&g_s[fd], 0, sizeof g_s[fd]);
    g_s[fd].dgram = (type & 0xf) == 2;
    g_s[fd].nonblock = (type & NONBLOCK_ANDROID) != 0;
    g_s[fd].rcvbuf = g_s[fd].sndbuf = 65536;
    g_s[fd].used = 1;
    l_info("offline socket %d (%s)", fd, g_s[fd].dgram ? "udp" : "tcp");
    return fd;
}

int net_bind(int fd, const void *addr, unsigned len) {
    SOCK(fd)
    if (len < 8) { errno = EINVAL; return -1; }
    const sin_android *a = addr;
    s->port = a->port ? a->port : swap16((uint16_t) (40000 + fd));
    s->addr = a->addr;
    return 0;
}

int net_connect(int fd, const void *addr, unsigned len) {
    (void) addr; (void) len;
    SOCK(fd)
    if (s->dgram) return 0;
    errno = ECONNREFUSED;
    return -1;
}

int net_listen(int fd, int n) { (void) n; SOCK(fd) (void) s; return 0; }

static int put_addr(void *addr, unsigned *len, uint32_t ip, uint16_t port) {
    sin_android a = { 2, port, ip, { 0 } };
    if (!addr || !len) return 0;
    memcpy(addr, &a, *len < sizeof a ? *len : sizeof a);
    *len = sizeof a;
    return 0;
}
int net_getsockname(int fd, void *addr, unsigned *len) { SOCK(fd) return put_addr(addr, len, s->addr, s->port); }
int net_getpeername(int fd, void *addr, unsigned *len) { (void) addr; (void) len; SOCK(fd) (void) s; errno = ENOTCONN; return -1; }

/* Nothing ever arrives: a blocking call sleeps until the socket is closed. */
static int wait_nothing(int fd, int flags) {
    gc_safepoint();
    SOCK(fd)
    if (!s->nonblock && !(flags & 0x40))
        while (get(fd) && !g_s[fd].nonblock) usleep_soloader(20 * 1000);
    errno = get(fd) ? EAGAIN : EBADF;
    return -1;
}
int net_accept(int fd, void *a, void *l) { (void) a; (void) l; return wait_nothing(fd, 0); }
int net_recv(int fd, void *b, size_t n, int f) { (void) b; (void) n; return wait_nothing(fd, f); }
int net_recvfrom(int fd, void *b, size_t n, int f, void *a, void *l) { (void) b; (void) n; (void) a; (void) l; return wait_nothing(fd, f); }
int net_recvmsg(int fd, void *m, int f) { (void) m; return wait_nothing(fd, f); }

static int sent(int fd, int n) {
    SOCK(fd)
    if (s->dgram) return n;
    errno = ENOTCONN;
    return -1;
}
int net_send(int fd, const void *b, size_t n, int f) { (void) b; (void) f; return sent(fd, (int) n); }
int net_sendto(int fd, const void *b, size_t n, int f, const void *a, unsigned l) { (void) b; (void) f; (void) a; (void) l; return sent(fd, (int) n); }
int net_sendmsg(int fd, const void *m, int f) {
    (void) f;
    const struct { void *name; unsigned namelen; struct { void *p; size_t n; } *iov; size_t iovlen; } *h = m;
    int n = 0;
    for (size_t i = 0; i < h->iovlen; i++) n += (int) h->iov[i].n;
    return sent(fd, n);
}
int net_shutdown(int fd, int how) { (void) how; SOCK(fd) (void) s; return 0; }

int net_setsockopt(int fd, int level, int opt, const void *v, unsigned len) {
    SOCK(fd)
    if (level == 1 && len >= 4 && opt == 7) s->sndbuf = *(const int *) v;
    if (level == 1 && len >= 4 && opt == 8) s->rcvbuf = *(const int *) v;
    return 0;
}
int net_getsockopt(int fd, int level, int opt, void *v, unsigned *len) {
    SOCK(fd)
    if (!v || !len) { errno = EFAULT; return -1; }
    memset(v, 0, *len);
    if (level == 1 && *len >= 4) {
        if (opt == 3) *(int *) v = s->dgram ? 2 : 1;
        if (opt == 7) *(int *) v = s->sndbuf;
        if (opt == 8) *(int *) v = s->rcvbuf;
    }
    return 0;
}

int net_fcntl(int fd, int cmd, int arg) {
    SOCK(fd)
    if (cmd == 3) return 2 | (s->nonblock ? NONBLOCK_ANDROID : 0);
    if (cmd == 4) s->nonblock = (arg & NONBLOCK_ANDROID) != 0;
    return 0;
}
int net_ioctl(int fd, int req, void *arg) {
    SOCK(fd)
    if (req == 0x5421 && arg) { s->nonblock = *(int *) arg != 0; return 0; }
    if (req == 0x541B && arg) { *(int *) arg = 0; return 0; }
    errno = EINVAL;
    return -1;
}

static void nap(int ms) { usleep_soloader((ms < 0 ? 100 : ms > 0 ? ms : 0) * 1000 + 1); }

int net_poll(struct net_pollfd *p, unsigned n, int timeout_ms) {
    int ready = 0;
    gc_safepoint();
    for (unsigned i = 0; i < n; i++) {
        sock_t *s = get(p[i].fd);
        p[i].revents = s && s->dgram ? (short) (p[i].events & 4) : 0;
        ready += p[i].revents != 0;
    }
    /* The game's network thread asks every millisecond, for a network that is not there: ten are enough. */
    if (!ready && timeout_ms) nap(timeout_ms > 0 && timeout_ms < 10 ? 10 : timeout_ms);
    return ready;
}

int net_select(int n, uint32_t *r, uint32_t *w, uint32_t *e, const int32_t *tv) {
    int ready = 0;
    gc_safepoint();
    for (int fd = 0; fd < n && fd < MAX_FD; fd++) {
        uint32_t bit = 1u << (fd & 31);
        sock_t *s = get(fd);
        if (r) r[fd >> 5] &= ~bit;
        if (e) e[fd >> 5] &= ~bit;
        if (w && (w[fd >> 5] & bit)) { if (s && s->dgram) ready++; else w[fd >> 5] &= ~bit; }
    }
    if (!ready) nap(tv ? tv[0] * 1000 + tv[1] / 1000 : -1);
    return ready;
}

/* ---- names ---- */
typedef struct ai { int flags, family, socktype, protocol; unsigned addrlen; char *canonname; sin_android *addr; struct ai *next; } ai_android;
typedef struct { ai_android a; sin_android s; char name[64]; } ai_block;

static int local_ip(const char *n, uint32_t *ip) {
    unsigned a[4]; char x;
    if (!n || !*n || !strcmp(n, "localhost") || !strcmp(n, "vita")) { *ip = LOCALHOST; return 1; }
    if (sscanf(n, "%u.%u.%u.%u%c", &a[0], &a[1], &a[2], &a[3], &x) == 4 && a[0] < 256 && a[1] < 256 && a[2] < 256 && a[3] < 256) {
        *ip = a[0] | a[1] << 8 | a[2] << 16 | a[3] << 24;
        return 1;
    }
    return 0;
}

int net_getaddrinfo(const char *node, const char *service, const void *hints, void **res) {
    const ai_android *h = hints;
    uint32_t ip;
    *res = NULL;
    if (!local_ip(node, &ip) || (h && h->family != 0 && h->family != 2)) {
        l_info("getaddrinfo(%s): offline", node ? node : "(null)");
        return 8; /* EAI_NONAME */
    }
    ai_block *b = calloc(1, sizeof *b);
    if (!b) return 6; /* EAI_MEMORY */
    b->s.family = 2;
    b->s.addr = ip;
    b->s.port = service ? swap16((uint16_t) atoi(service)) : 0;
    strncpy(b->name, node && *node ? node : "localhost", sizeof b->name - 1);
    b->a.family = 2;
    b->a.socktype = h && h->socktype ? h->socktype : 1;
    b->a.protocol = h ? h->protocol : 0;
    b->a.addrlen = sizeof b->s;
    b->a.addr = &b->s;
    b->a.canonname = b->name;
    *res = &b->a;
    return 0;
}
void net_freeaddrinfo(void *p) { free(p); }

void *net_gethostbyname(const char *name) {
    static __thread struct { const char *name; char **aliases; int type, len; char **list; } h;
    static __thread uint32_t ip;
    static __thread char *list[2], *none[1], buf[64];
    if (!local_ip(name, &ip)) { l_info("gethostbyname(%s): offline", name); return NULL; }
    strncpy(buf, name && *name ? name : "localhost", sizeof buf - 1);
    list[0] = (char *) &ip;
    h.name = buf; h.aliases = none; h.type = 2; h.len = 4; h.list = list;
    return &h;
}
void *net_gethostbyaddr(const void *a, unsigned l, int t) { (void) a; (void) l; (void) t; return net_gethostbyname("localhost"); }
int net_gethostname(char *b, size_t n) { if (!n) { errno = EINVAL; return -1; } strncpy(b, "vita", n); b[n - 1] = 0; return 0; }
