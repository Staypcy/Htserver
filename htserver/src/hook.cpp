#include<dlfcn.h>
#include<mutex>
#include<poll.h>

#include<htserver/hook.h>
#include<htserver/fiber.h>
#include<htserver/iomanager.h>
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
    XX(sendmsg)    \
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
    return IsHookEnable() && IOManager::GetThis() != nullptr && Fiber::Current() != nullptr;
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


int WaitForEvent(int fd,IOManager::Event event, uint64_t timeout_ms, const FdCtx::ptr& ctx = {} ,uint64_t epoch = 0,const std::atomic<bool>* stop_flag = nullptr) noexcept {
    try{
        IOManager* iom = IOManager::GetThis();
        Fiber::ptr fiber = Fiber::GetThis();

        if(!iom || !fiber || fiber->getState() != Fiber::State::EXEC){
            errno = ENOTSUP;
            return -1;
        }
        auto tinfo = std::make_shared<WaitState>();
        tinfo->iom = iom;
        tinfo->fiber = std::move(fiber);
        WaitRegistration registration(*iom,tinfo);
        if(!registration){
            errno = ECANCELED;
            return -1;
        }
        int ret = iom->addEvent(fd,event,[tinfo](){
            if(tinfo->claim(tinfo->iom->isShuttingDown() ? ECANCELED : WaitState::READY)){
                tinfo->schedule();
            }
        });
        if(ret != 0){
            if(errno == 0){
                errno = EIO;
            }
            return -1;
        }
        Timer::ptr timer;
        if(timeout_ms != INVALID64){
            try{
                timer = iom->addTimer(timeout_ms,[tinfo,fd,event](){
                    if(!tinfo->claim(ETIMEDOUT)){
                        return ;
                    }
                    (void)tinfo->iom->cancelEvent(fd,event);
                    tinfo->schedule();
                });
            }catch(...)
            {
                (void)iom->delEvent(fd,event);
                if(iom->isShuttingDown()){
                    return -1;
                }
                throw;
            }
        }
        if(((ctx && ctx->getCancelEpoch(event == IOManager::Event::READ) != epoch)
            || (stop_flag && stop_flag->load(std::memory_order_acquire)))
            && tinfo->claim(ECANCELED)){
            (void)iom->cancelEvent(fd,event);
        }
        tinfo->arm();
        Fiber::YieldToHold(Fiber::WaitReason::IO);
        if(timer){
            (void)timer->cancel();
        }
        int retcode = tinfo->outcome.load(std::memory_order_acquire);
        if(retcode == WaitState::READY){
            return 0;
        }
        errno = retcode == WaitState::PENDING ? ECANCELED : retcode;
    }catch(const std::bad_alloc&){
        errno = ENOMEM;
    }catch(...){
        errno = EIO;
    }
    return -1;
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
            errno = EBADF;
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
            if(WaitForEvent(fd,event,timeout_ms,ctx,epoch) != 0){
                return -1;
            }

            goto retry;
        }
        return n;
    }catch(const std::bad_alloc&){
        errno = ENOMEM;
    }catch(...){
        errno = EIO;
    }
    return -1;
}

enum class SleepResult : int8_t {
    READY = 0,
    CANCELED = 1,
    FAILED = 2,
};

SleepResult WaitForTimer(Timer::Duration duration) noexcept{
    try{
        IOManager* iom = IOManager::GetThis();
        Fiber::ptr fiber = Fiber::GetThis();
        if(!iom || !fiber || fiber->getState() != Fiber::State::EXEC){
            return SleepResult::FAILED;
        }
        auto tinfo = std::make_shared<WaitState>();
        tinfo->iom = iom;
        tinfo->fiber = std::move(fiber);
        WaitRegistration registration(*iom,tinfo);
        if(!registration){
            errno = ECANCELED;
            return SleepResult::CANCELED;
        }
        Timer::ptr timer = iom->addTimer(duration,[tinfo](){
            if(tinfo->claim(tinfo->iom->isShuttingDown() ? ECANCELED : WaitState::READY)){
                tinfo->schedule();
            }
        });

        tinfo->arm();
        Fiber::YieldToHold(Fiber::WaitReason::Timer);
        (void)timer->cancel();
        int ret = tinfo->outcome.load(std::memory_order_acquire);
        if(ret == WaitState::READY){
            return SleepResult::READY;
        }
        errno = ret == WaitState::PENDING ? ECANCELED : ret;
    }catch(...){
        errno = IOManager::GetThis()->isShuttingDown() ? ECANCELED : EIO;
    }
    return SleepResult::CANCELED; 
}

} // namespace;

bool IsHookEnable() noexcept{
    return t_hook_enable;
}

void SetHookEnable(bool flag) noexcept
{
    t_hook_enable = flag;
}

} // namespace htserver

extern "C"{

#define XX(name) name ## _fun name ## _f = nullptr;
    HOOK_FUN(XX)
#undef XX

unsigned int sleep(unsigned int seconds){
    if(!htserver::HookRuntimeAvailable()){
        return sleep_f(seconds);
    }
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

ssize_t read(int fd, void* buf, size_t count){
    return htserver::DoIO(fd,read_f,htserver::IOManager::Event::READ,SO_RCVTIMEO,buf,count);
}

ssize_t readv(int fd, const struct iovec* iov, int iovcnt){
    return htserver::DoIO(fd,readv_f,htserver::IOManager::Event::READ,SO_RCVTIMEO,iov,iovcnt);
}

ssize_t recv(int sockfd, void* buf, size_t len, int flags){
    return htserver::DoIO(sockfd,recv_f,htserver::IOManager::Event::READ,SO_RCVTIMEO,buf,len,flags);
} 

ssize_t recvfrom(int sockfd, void* buf, size_t len, int flags, struct sockaddr* src_addr, socklen_t* addrlen){
    return htserver::DoIO(sockfd,recvfrom_f,htserver::IOManager::Event::READ,SO_RCVTIMEO,buf,len,flags,src_addr, addrlen);
} 

ssize_t recvmsg(int sockfd, struct msghdr* msg, int flags){
    return htserver::DoIO(sockfd,recvmsg_f,htserver::IOManager::Event::READ,SO_RCVTIMEO,msg,flags);
} 

int recvmmsg(int sockfd, struct mmsghdr* msgvec, unsigned int vlen, int flags, struct timespec* timeout){
    return htserver::DoIO(sockfd, recvmmsg_f, htserver::IOManager::Event::READ, SO_RCVTIMEO, msgvec, vlen, flags, timeout);
} 

ssize_t write(int fd, const void* buf, size_t count){
    return htserver::DoIO(fd, write_f, htserver::IOManager::Event::WRITE, SO_SNDTIMEO, buf, count);
} 

ssize_t writev(int fd, const struct iovec* iov, int iovcnt){
    return htserver::DoIO(fd, writev_f, htserver::IOManager::Event::WRITE, SO_SNDTIMEO, iov, iovcnt);
} 

ssize_t send(int s, const void* msg, size_t len, int flags){
    return htserver::DoIO(s, send_f, htserver::IOManager::Event::WRITE, SO_SNDTIMEO, msg, len, flags);
} 

ssize_t sendto(int s, const void* msg, size_t len, int flags, const struct sockaddr* to, socklen_t tolen){
    return htserver::DoIO(s, sendto_f, htserver::IOManager::Event::WRITE, SO_SNDTIMEO, msg, len, flags, to, tolen);
} 

ssize_t sendmsg(int s, const struct msghdr* msg, int flags){
    return htserver::DoIO(s, sendmsg_f, htserver::IOManager::Event::WRITE, SO_SNDTIMEO, msg, flags);
} 

int close(int fd) {
    try{
        htserver::FdCtx::ptr ctx = htserver::FdManager::Istance().get(fd);
        if(ctx){
            ctx->markClosed();
            (void)htserver::IOManager::CancelFdAcrossManagers(fd);
        }
    }
    catch(...){ }

    return close_f(fd);
} 

int fcntl(int fd, int cmd, ...){
    va_list va;
    va_start(va,cmd);
    switch (cmd)
    {
    case F_SETFL:{
        int arg = va_arg(va,int);
        va_end(va);
        htserver::FdCtx::ptr ctx = htserver::GetFdContext(fd,htserver::HookRuntimeAvailable());
        if(!ctx || ctx->isClose() || !ctx->isSocket()){
            return fcntl_f(fd,cmd,arg);
        }

        const bool user_nonblock = (arg & O_NONBLOCK) != 0;
        arg |= O_NONBLOCK;
        int ret = fcntl_f(fd,cmd,arg);
        if(ret == 0){
            ctx->setUserNonBlock(user_nonblock);
        }
        return ret;
    }

    case F_GETFL:{
        va_end(va);
        int arg = fcntl_f(fd, cmd);
        htserver::FdCtx::ptr ctx = htserver::GetFdContext(fd,htserver::HookRuntimeAvailable());
        if(arg < 0 || !ctx || ctx->isClose() || !ctx->isSocket()){
            return arg;
        }

        if(ctx->getUserNonBlock())
        {
            return arg | O_NONBLOCK;
        }

        return arg & ~O_NONBLOCK;
    }
    
    case F_DUPFD: 
#ifdef F_DUPFD_CLOEXEC
    case F_DUPFD_CLOEXEC:
#endif
    case F_SETFD:
    case F_SETOWN:
    case F_SETSIG:
    case F_SETLEASE:
    case F_NOTIFY:

#ifdef F_SETPIPE_SZ
    case F_SETPIPE_SZ:
#endif

#ifdef F_ADD_SEALS
    case F_ADD_SEALS:
#endif
    {
        int arg = va_arg(va, int);
        va_end(va);
        return fcntl_f(fd, cmd, arg);
    }


    case F_GETFD:
    case F_GETOWN:
    case F_GETSIG:
    case F_GETLEASE: 
    
#ifdef F_GETPIPE_SZ
    case F_GETPIPE_SZ:
#endif
#ifdef F_GET_SEALS
    case F_GET_SEALS:
#endif
    {
        va_end(va);
        return fcntl_f(fd, cmd);
    }

    case F_SETLK:
    case F_SETLKW:
    case F_GETLK:
#ifdef F_OFD_SETLK
    case F_OFD_SETLK:
    case F_OFD_SETLKW:
    case F_OFD_GETLK:
#endif
    {
        struct flock* arg = va_arg(va, struct flock*);
        va_end(va);
        return fcntl_f(fd, cmd, arg);
    }


#ifdef F_GETOWN_EX
    case F_GETOWN_EX:
    case F_SETOWN_EX:
    {
        struct f_owner_ex* arg = va_arg(va, struct f_owner_ex*);
        va_end(va);
        return fcntl_f(fd, cmd, arg);
    }
#endif


    default:
    va_end(va);
        return fcntl_f(fd, cmd);
    }
} 

int ioctl(int fd, unsigned long request, ...){
    va_list va;
    va_start(va, request);
    void* arg = va_arg(va, void*);
    va_end(va);
    if(request == FIONBIO){
        int* requested = static_cast<int*>(arg);
        htserver::FdCtx::ptr ctx = htserver::GetFdContext(fd,htserver::HookRuntimeAvailable());
        if(requested != nullptr && ctx && !ctx->isClose() && ctx->isSocket()){
            const int nonblock = 1;
            int ret = ioctl_f(fd, request, &nonblock);
            if(ret == 0)
            {
                ctx->setUserNonBlock(*requested != 0);
            }
            return ret;
        }
    }
    return ioctl_f(fd, request, arg);

} 

int getsockopt(int sockfd, int level, int optname, void* optval, socklen_t* optlen){
    return getsockopt_f(sockfd, level, optname, optval, optlen);
} 

int setsockopt(int sockfd, int level, int optname, const void* optval, socklen_t optlen){
    int ret = setsockopt_f(sockfd,level,optname,optval,optlen);
    if(ret != 0 || level != SOL_SOCKET || (optname != SO_RCVTIMEO && optname != SO_SNDTIMEO)
        || optval == nullptr || optlen < sizeof(timeval))
    {
        return ret;
    }

    htserver::FdCtx::ptr ctx = htserver::GetFdContext(sockfd,htserver::HookRuntimeAvailable());
    if(ctx){
        const timeval* v = static_cast<const timeval*>(optval);
        const uint64_t seconds = static_cast<uint64_t>(v->tv_sec);
        const uint64_t micros = static_cast<uint64_t>(v->tv_usec);
        uint64_t timeout_ms = INVALID64;
        if(seconds != 0 || micros != 0){
            timeout_ms = (seconds > (std::numeric_limits<uint64_t>::max()) - 999U) / 1000U
                ? std::numeric_limits<uint64_t>::max() - 1U
                : seconds * 1000U + (micros + 999U) / 1000U;
        }
        ctx->setTimeout(optname, timeout_ms);
    }
    return ret;
} 

int connect_with_timeout(int fd, const struct sockaddr* addr, socklen_t addrlen, u64 timeout_ms){
    if(!htserver::HookRuntimeAvailable()){
        return connect_f(fd,addr,addrlen);
    }

    try{
        htserver::FdCtx::ptr ctx = htserver::GetFdContext(fd,htserver::HookRuntimeAvailable());
        if(!ctx || !ctx->isClose()){
            errno = EBADF;
            return -1;
        }
        if(!ctx->isSocket() || !ctx->getUserNonBlock()){
            return connect_f(fd,addr,addrlen);
        }
        
        const auto epoch = ctx->getCancelEpoch(false);
        int n = connect_f(fd,addr,addrlen);
        if(n == 0){
            return 0;
        } else if (n != -1 || errno != EINPROGRESS) {
            return -1;
        }  

        int ret = htserver::WaitForEvent(fd,htserver::IOManager::Event::WRITE,timeout_ms,ctx,epoch);
        if(ret != 0){
            return -1;
        }
        if(ctx->getCancelEpoch(false) != epoch){
            errno = ECANCELED;
            return -1;
        }

        int error = 0;
        socklen_t len = sizeof(error);
        if(getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&len)){
            return -1;
        }
        if(error != 0){
            errno = error;
            return -1;
        }
        return 0;
    }catch(const std::bad_alloc&){
        errno = ENOMEM;
    }catch(...) {
        errno = EIO;
    }
    return -1;
}

} // extern "C"

#undef HOOK_FUN