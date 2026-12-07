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

//事件到达，时间到达，析构
struct WaitState{
    static constexpr int PENDING = 0;
    static constexpr int READY = 1;
    IOManager* iom{nullptr};
    Fiber::ptr fiber;
    std::atomic<int> outcome{PENDING};
    std::atomic<bool> armed{false};
    std::atomic<bool> scheduled{false};

    bool claim(int value) noexcept{
        int expected = PENDING;
        return outcome.compare_exchange_strong(expected, value);
    }

    void schedule() noexcept{
        if(!armed.load() || scheduled.exchange(true,std::memory_order_acq_rel)){
            return ;
        }
        try{
            if(fiber->getState() == Fiber::State::WAITING){
                (void)fiber->wake();
            }
            iom->addTask(fiber);
        }
        catch(...){}
    }

    void arm() noexcept{
        armed.store(true);
        if(outcome.load() != PENDING){
            schedule();
        }
    }
};


class WaitRegistration final{
public:
    WaitRegistration(IOManager& iom,const std::shared_ptr<WaitState>& tinfo)
        : m_iom(iom)
        , m_id(iom.registerCancellationAction([tinfo](){
            if(tinfo->claim(ECANCELED)){
                tinfo->schedule();
            }
        })) 
    {}

    ~WaitRegistration(){
        m_iom.unregisterCancellationAction(m_id);
    }

    explicit operator bool()const noexcept{
        return m_id != 0;
    }

private:
    IOManager& m_iom;
    uint64_t m_id;
};


int WaitForEvent(int fd,IOManager::Event event, uint64_t timeoout_ms, const FdCtx::ptr& ctx = {} ,uint64_t epoch,const std::atomic<bool>* stop_flag = nullptr) noexcept {
    try{
        IOManager* iom = IOManager::GetThis();
        Fiber::ptr fiber = Fiber::GetThis();

        if(!iom || !fiber || fiber->getState() != Fiber::State::EXEC){
            errno = ENOTSUP;
            return -1;
        }
        
    }catch(){

    }
}

template <typename OriginFun,typename... Args>
static ssize_t DoIO(int fd,OriginFun fun,IOManager::Event event, int timeout_so, Args&&... args) noexcept{
    if(!HookRuntimeAvailable()){
        return fun(fd,std::forward<Args>(args)...);
    }
    try{
        FdCtx::ptr ctx = FdManager::Istance().get(fd,true);
        if(!ctx || !ctx->isSocket() || ctx->getUserNonBlock()){
            return fun(fd,std::forward<Args>(args)...);
        }

        IOManager* iom = IOManager::GetThis();
        const uint64_t timeout_ms = ctx->getTimeout(timeout_so);
        const bool reading = event == IOManager::Event::READ;
        const uint64_t epoch = ctx->getCancelEpoch(reading);

retry:
        if(iom->isShuttingDown()){
            errno = ECANCELED;
            return -1;
        }
        if(ctx->isClose()){
            erron = EBADF;
            return -1;
        }

        if(ctx->getCancelEpoch(reading) != epoch){
            errno = ECANCELED;
            return -1;
        }
        ssize_t n = 0;
        do{
            n = fun(fd,std::forward<Args>(args)...);
        }while(n == -1 && errno == EINTR);

        if(n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)){
            if(WaitForEvent(fd,event,tiimeout_ms,ctx,epoch) ! = 0){
                return -1;
            }

            goto retry;
        }
        return n;
    }catch(const std::bad_alloc&){
        errno == ENOMEM;
    }catch(...){
        errno = EIO;
    }
    return 0;
}
}
}

extern "C"{

unsigned int sleep(unsigned int){
    return 0;
}

int usleep(useconds_t){
    return 0;
}

int nanosleep(const struct timespec*, struct timespec*){
    return 0;
}

int socket(int, int, int){
    return 0;
}

int socketpair(int, int, int, int[2]){
    return 0;
}

int connect(int, const struct sockaddr*, socklen_t){
    return 0;
}

int accept(int, struct sockaddr*, socklen_t*){
    return 0;
}

ssize_t read(int, struct sockaddr*, socklen_t*){
    return 0;
}

ssize_t readv(int, const struct iovec*, int){
    return 0;
}

ssize_t recv(int, void*, size_t, int){
    return 0;
} 

ssize_t recvfrom(int, void*, size_t, int, struct sockaddr*, socklen_t*){
    return 0;
} 

ssize_t recvmsg(int, struct msghdr*, int){
    return 0;
} 

int recvmmsg(int, struct mmsghdr*, unsigned int, int, struct timespec*){
    return 0;
} 

ssize_t write(int, const void*, size_t){
    return 0;
} 

ssize_t writev(int, const struct iovec*, int){
    return 0;
} 

ssize_t send(int, const void*, size_t, int){
    return 0;
} 

ssize_t sendto(int, const void*, size_t, int, const struct sockaddr*, socklen_t){
    return 0;
} 

ssize_t sendmsg(int, const struct msghdr*, int){
    return 0;
} 

int sendmmsg(int, struct mmsghdr*, unsigned int, int){
    return 0;
} 

int close(int){
    return 0;
} 

int fcntl(int, int, ...){
    return 0;
} 

int ioctl(int, unsigned long, ...){
    return 0;
} 

int getsockopt(int, int, int, void*, socklen_t*){
    return 0;
} 

int setsockopt(int, int, int, const void*, socklen_t){
    return 0;
} 

int connect_with_timeout(int fd, const struct sockaddr* address, socklen_t address_length, u64 timeout_ms){
    return 0;
}

}