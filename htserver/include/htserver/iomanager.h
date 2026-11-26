#ifndef HTSERVER_INCLUDE_HTSERVER_IOMANAGER_H
#define HTSERVER_INCLUDE_HTSERVER_IOMANAGER_H   

#include<htserver/scheduler.h>
#include<htserver/timer.h>

namespace htserver{

class HTSERVER_API IOManager : public Scheduler, public TimerManager
{
public:
    using ptr = std::shared_ptr<IOManager>;

    enum class Event : uint32_t{
        NONE = 0x0,
        READ = 0x1,
        WRITE = 0x4,
    };


    explicit IOManager(std::size_t threads = 1 , bool use_caller = true , const std::string& name = "");
    ~IOManager() override;

    IOManager(const IOManager&) = delete;
    IOManager& operator=(const IOManager&) = delete;
    IOManager(IOManager&&) = delete;
    IOManager& operator=(IOManager&&) = delete;

    int addEvent(int fd, Event event, std::function<void()> callback = {});
    bool delEvent(int fd ,Event event);
    bool cancelEvent(int fd, Event event);
    bool cancelAll(int fd);

    static bool CancelFdAcrossManagers(int fd);
    [[nodiscard]] static bool CancelEventAcrossManagers(int fd , Event event);

    [[nodiscard]] static IOManager* GetThis()noexcept;

    [[nodiscard]] uint64_t registerCancellationAction(std::function<void()>action);
    void unregisterCancellationAction(uint64_t key) noexcept;
    [[nodiscard]] bool isShuttingDown() const noexcept;

protected:
    void tickle() override;
    [[nodiscard]] bool canStop() override;
    void idle() override;
    void onTimerInsertedAtFront() override;
    [[nodiscard]] bool canStop(uint64_t& timeout);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
}; 

} // namespace htserver

#endif //HTSERVER_INCLUDE_HTSERVER_IOMANAGER_H