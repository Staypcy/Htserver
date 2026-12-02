#ifndef HTSERVER_INCLUDE_HTSERVER_HOOK_H
#define HTSERVER_INCLUDE_HTSERVER_HOOK_H

#include<atomic>
#include<fcntl.h>
#include<sys/ioctl.h>
#include<sys/socket.h>
#include<sys/uio.h>
#include<unistd.h>

#include<htserver/export.h>
#include<htserver/types.h>

namespace htserver{

[[nodiscard]] HTSERVER_API bool IsHookEnable() noexcept;

HTSERVER_API void SetHookEnable(bool enabled) noexcept;

}

extern "C" {

using sleep_fun = unsigned int (*)(unsigned int);
extern HTSERVER_API sleep_fun sleep_f;

using usleep_fun = int (*)(useconds_t);
extern HTSERVER_API usleep_fun usleep_f;

using nanosleep_fun = int (*)(const struct timespec*, struct timespec*);
extern HTSERVER_API nanosleep_fun nanosleep_f;

using socket_fun = int (*)(int, int, int);
extern HTSERVER_API socket_fun socket_f;

using socketpair_fun = int (*)(int, int, int, int[2]);
extern HTSERVER_API socketpair_fun socketpair_f;

using connect_fun = int (*)(int, const struct sockaddr*, socklen_t);
extern HTSERVER_API connect_fun connect_f;

using accept_fun = int (*)(int, struct sockaddr*, socklen_t*);
extern HTSERVER_API accept_fun accept_f;

using read_fun = ssize_t (*)(int, void*, size_t);
extern HTSERVER_API read_fun read_f;

using readv_fun = ssize_t (*)(int, const struct iovec*, int);
extern HTSERVER_API readv_fun readv_f;

using recv_fun = ssize_t (*)(int, void*, size_t, int);
extern HTSERVER_API recv_fun recv_f;

using recvfrom_fun = ssize_t (*)(int, void*, size_t, int, struct sockaddr*, socklen_t*);
extern HTSERVER_API recvfrom_fun recvfrom_f;

using recvmsg_fun = ssize_t (*)(int, struct msghdr*, int);
extern HTSERVER_API recvmsg_fun recvmsg_f;

using recvmmsg_fun = int (*)(int, struct mmsghdr*, unsigned int, int, struct timespec*);
extern HTSERVER_API recvmmsg_fun recvmmsg_f;

using write_fun = ssize_t (*)(int, const void*, size_t);
extern HTSERVER_API write_fun write_f;

using writev_fun = ssize_t (*)(int, const struct iovec*, int);
extern HTSERVER_API writev_fun writev_f;

using send_fun = ssize_t (*)(int, const void*, size_t, int);
extern HTSERVER_API send_fun send_f;

using sendto_fun = ssize_t (*)(int, const void*, size_t, int, const struct sockaddr*, socklen_t);
extern HTSERVER_API sendto_fun sendto_f;

using sendmsg_fun = ssize_t (*)(int, const struct msghdr*, int);
extern HTSERVER_API sendmsg_fun sendmsg_f;

using sendmmsg_fun = int (*)(int, struct mmsghdr*, unsigned int, int);
extern HTSERVER_API sendmmsg_fun sendmmsg_f;

using close_fun = int (*)(int);
extern HTSERVER_API close_fun close_f;

using fcntl_fun = int (*)(int, int, ...);
extern HTSERVER_API fcntl_fun fcntl_f;

using ioctl_fun = int (*)(int, unsigned long, ...);
extern HTSERVER_API ioctl_fun ioctl_f;

using getsockopt_fun = int (*)(int, int, int, void*, socklen_t*);
extern HTSERVER_API getsockopt_fun getsockopt_f;

using setsockopt_fun = int (*)(int, int, int, const void*, socklen_t);
extern HTSERVER_API setsockopt_fun setsockopt_f;

HTSERVER_API int connect_with_timeout(int fd, const struct sockaddr* address, socklen_t address_length, u64 timeout_ms);

}

#endif // HTSERVER_INCLUDE_HTSERVER_HOOK_H

