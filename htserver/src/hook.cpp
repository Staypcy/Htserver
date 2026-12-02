#include<dlfcn.h>
#include<mutex>
#include<poll.h>

#include<htserver/hook.h>
#include<htserver/fiber.h>
#include<iomanager.h>
#include<htserver/config/config.h>
#include<htserver/fd_manager.h>

#define HOOK_FUN(XX) \
    XX(sleep)       \
    XX(usleep)      \
    XX(nanosleep)   \
    XX(socket)      \
    XX(socketpair)  \
    XX(connect)     \
    XX(accept)      \
    XX(read)        \
    XX(readv)       \
    XX(recv)        \
    XX(recvfrom)    \
    XX(recvmsg)     \
    XX(recvmmsg)    \
    XX(write)       \
    XX(writev)      \
    XX(send)        \
    XX(sendto)      \
    XX(sendmmsg)    \
    XX(close)       \
    XX(fcntl)       \
    XX(ioctl)       \
    XX(getsockopt)  \
    XX(setsockopt)

namespace htserver{

namespace {

thread_local bool t_hook_enable = false;
std::atomic<uint64_t> s_connect_timeout{5000};

__attribute__((constructor(101))) void hook_init() noexcept{
    static std::once_flag once;
    try{
        std::call_once(once,[](){
#define XX(name) \
            name ## _f = reinterpret_cast<name ## _fun>(dlsym(RTLD_NEXT,#name)) ;\
            if(name ## _f == nullptr) std::abort();
            HOOK_FUN(XX);   
#undef XX        
        });
    }catch(...){
        std::abort();
    }
}

bool HookRuntimeAvailable() noexcept{
    return IsHookEnable() && IOManager::GetThis() != nullptr && Fiber::GetThis() != nullptr;
}

FdCtx::ptr GetFdContext(int fd,bool auto_create = false) noexcept{
    try{
        return FdManager::Istance().get(fd,auto_create);
    }catch(...){
        return nullptr;
    }
}

}
}