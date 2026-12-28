#ifndef BRO_NET_H
#define BRO_NET_H
#include <stddef.h>
#include <stdint.h>
struct net_pollfd { int fd; short events, revents; };
int net_is_socket(int fd);
void net_closed(int fd);
int net_socket(int, int, int);
int net_bind(int, const void *, unsigned);
int net_connect(int, const void *, unsigned);
int net_listen(int, int);
int net_accept(int, void *, void *);
int net_getsockname(int, void *, unsigned *);
int net_getpeername(int, void *, unsigned *);
int net_recv(int, void *, size_t, int);
int net_recvfrom(int, void *, size_t, int, void *, void *);
int net_recvmsg(int, void *, int);
int net_send(int, const void *, size_t, int);
int net_sendto(int, const void *, size_t, int, const void *, unsigned);
int net_sendmsg(int, const void *, int);
int net_shutdown(int, int);
int net_setsockopt(int, int, int, const void *, unsigned);
int net_getsockopt(int, int, int, void *, unsigned *);
int net_fcntl(int, int, int);
int net_ioctl(int, int, void *);
int net_poll(struct net_pollfd *, unsigned, int);
int net_select(int, uint32_t *, uint32_t *, uint32_t *, const int32_t *);
int net_getaddrinfo(const char *, const char *, const void *, void **);
void net_freeaddrinfo(void *);
void *net_gethostbyname(const char *);
void *net_gethostbyaddr(const void *, unsigned, int);
int net_gethostname(char *, size_t);
#endif
