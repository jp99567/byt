#include "DaliBridge.h"

#include "Log.h"
#include "pru/rpm_iface.h"
#include <boost/asio/posix/stream_descriptor.hpp>
#include <boost/asio/strand.hpp>
#include <fmt/format.h>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

using Buffer = PruRxMsg::Buf;
constexpr std::size_t recordSize = 12;
constexpr std::size_t maxQueuedRecords = 256;

uint32_t word(const uint8_t* data)
{
    return uint32_t(data[0]) | (uint32_t(data[1]) << 8) |
           (uint32_t(data[2]) << 16) | (uint32_t(data[3]) << 24);
}

bool validFrame(const uint8_t* data)
{
    const auto bits = word(data + 4);
    const auto frame = word(data + 8);
    return bits >= 1 && bits <= 32 && (bits == 32 || (frame >> bits) == 0);
}

bool isTxStatus(uint32_t code)
{
    return (code >= pru::eDaliTxOk && code <= pru::eDaliLineBusy) ||
           code == pru::eDaliTxNotMirrored;
}

bool validEvent(const Buffer& data)
{
    if(data.size() < 4)
        return false;
    const auto code = word(data.data());
    if(code == pru::eDaliReceived)
        return data.size() == recordSize && validFrame(data.data());
    return data.size() == 4 &&
           (isTxStatus(code) || code == pru::eDaliRxError);
}

std::string hexRecord(const uint8_t* data, std::size_t size)
{
    std::string result;
    for(std::size_t i = 0; i < size; ++i)
        fmt::format_to(std::back_inserter(result), "{:02x}", data[i]);
    return result;
}

void logRecord(const char* direction, const uint8_t* data, std::size_t size)
{
    auto hex = hexRecord(data, size);
    LogDBG("DALI {}: {}", direction, hex);
    (void)direction;
}

void throwSystemError(const char* operation)
{
    throw std::system_error(errno, std::generic_category(), operation);
}

}

struct DaliBridge::State : std::enable_shared_from_this<State> {
    State(boost::asio::io_service& io, std::shared_ptr<Pru> pru, std::string path)
        : strand(io)
        , listener(io)
        , client(io)
        , pru(std::move(pru))
        , path(std::move(path))
    {
    }

    ~State()
    {
        boost::system::error_code ec;
        client.close(ec);
        listener.close(ec);
        struct stat st {};
        if(ownsPath && ::lstat(path.c_str(), &st) == 0 && S_ISSOCK(st.st_mode) &&
           st.st_dev == socketDevice && st.st_ino == socketInode) {
            if(::unlink(path.c_str()) != 0)
                LogSYSERR("DALI socket unlink");
        }
    }

    void start()
    {
        sockaddr_un addr {};
        addr.sun_family = AF_UNIX;
        if(path.empty() || path.size() >= sizeof(addr.sun_path))
            throw std::invalid_argument("invalid DALI socket path");
        std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);

        const int fd = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if(fd < 0)
            throwSystemError("DALI socket");
        listener.assign(fd);
        if(::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0)
            throwSystemError("DALI socket bind");

        struct stat st {};
        if(::lstat(path.c_str(), &st) != 0) {
            const int error = errno;
            ::unlink(path.c_str());
            errno = error;
            throwSystemError("DALI socket stat");
        }
        ownsPath = true;
        socketDevice = st.st_dev;
        socketInode = st.st_ino;
        if(::chmod(path.c_str(), 0660) != 0)
            throwSystemError("DALI socket chmod");
        if(::listen(fd, 8) != 0)
            throwSystemError("DALI socket listen");
        accept();
    }

    void accept()
    {
        auto weak = weak_from_this();
        listener.async_wait(boost::asio::posix::stream_descriptor::wait_read,
            strand.wrap([weak](const boost::system::error_code& ec) {
                if(auto self = weak.lock())
                    self->acceptReady(ec);
            }));
    }

    void acceptReady(const boost::system::error_code& ec)
    {
        if(ec) {
            if(ec != boost::asio::error::operation_aborted)
                throw boost::system::system_error(ec, "DALI accept wait");
            return;
        }
        for(;;) {
            const int fd = ::accept4(listener.native_handle(), nullptr, nullptr,
                                     SOCK_NONBLOCK | SOCK_CLOEXEC);
            if(fd < 0) {
                if(errno == EINTR)
                    continue;
                if(errno == EAGAIN || errno == EWOULDBLOCK)
                    break;
                if(errno == ECONNABORTED)
                    continue;
                throwSystemError("DALI accept");
            }
            if(client.is_open() || pendingTx) {
                LogINFO("DALI client rejected: bridge busy");
                ::close(fd);
                continue;
            }
            client.assign(fd);
            {
                std::lock_guard<std::mutex> lock(eventLock);
                activeClient.store(++nextClient);
            }
            LogINFO("DALI client connected");
            read();
        }
        accept();
    }

    void read()
    {
        auto weak = weak_from_this();
        const auto generation = activeClient.load();
        client.async_wait(boost::asio::posix::stream_descriptor::wait_read,
            strand.wrap([weak, generation](const boost::system::error_code& ec) {
                if(auto self = weak.lock())
                    self->readReady(ec, generation);
            }));
    }

    void readReady(const boost::system::error_code& ec, uint64_t generation)
    {
        if(generation != activeClient.load())
            return;
        if(ec) {
            if(ec != boost::asio::error::operation_aborted) {
                LogERR("DALI read wait: {}", ec.message());
                disconnect();
            }
            return;
        }
        std::array<uint8_t, recordSize> data {};
        const auto size = ::recv(client.native_handle(), data.data(), data.size(),
                                 MSG_DONTWAIT | MSG_TRUNC);
        if(size < 0) {
            if(errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                read();
                return;
            }
            LogSYSERR("DALI receive");
            disconnect();
            return;
        }
        if(size == 0) {
            disconnect();
            return;
        }
        logRecord("client -> bridge", data.data(), std::min<std::size_t>(size, data.size()));
        if(size != recordSize || word(data.data()) != pru::eCmdDaliTransmit ||
           !validFrame(data.data()) || pendingTx) {
            LogERR("DALI invalid or overlapping client command (size {})", size);
            disconnect();
            return;
        }
        pendingTx = true;
        {
            std::lock_guard<std::mutex> lock(eventLock);
            txStartEvent = eventSequence;
        }
        if(!pru->send(data.data(), data.size())) {
            LogERR("DALI PRU write failed; transmit outcome unknown");
            disconnect();
            return;
        }
        read();
    }

    void onPru(Buffer data)
    {
        uint64_t generation;
        uint64_t sequence;
        {
            std::lock_guard<std::mutex> lock(eventLock);
            generation = activeClient.load();
            sequence = ++eventSequence;
        }
        logRecord("PRU -> bridge", data.data(), data.size());
        auto weak = weak_from_this();
        strand.post([weak, generation, sequence, data = std::move(data)]() mutable {
            if(auto self = weak.lock())
                self->deliver(std::move(data), generation, sequence);
        });
    }

    void deliver(Buffer data, uint64_t generation, uint64_t sequence)
    {
        if(!validEvent(data)) {
            LogERR("DALI invalid PRU event (size {})", data.size());
            if(generation && generation == activeClient.load())
                disconnect();
            return;
        }
        const auto code = word(data.data());
        if(pendingTx && sequence > txStartEvent && isTxStatus(code))
            pendingTx = false;
        if(!generation || generation != activeClient.load())
            return;
        if(outgoing.size() >= maxQueuedRecords) {
            LogERR("DALI client is not reading; disconnecting");
            disconnect();
            return;
        }
        outgoing.push_back(std::move(data));
        if(outgoing.size() == 1)
            write();
    }

    void write()
    {
        while(!outgoing.empty()) {
            const auto& data = outgoing.front();
            const auto size = ::send(client.native_handle(), data.data(), data.size(),
                                     MSG_DONTWAIT | MSG_NOSIGNAL);
            if(size < 0) {
                if(errno == EINTR)
                    continue;
                if(errno == EAGAIN || errno == EWOULDBLOCK) {
                    auto weak = weak_from_this();
                    const auto generation = activeClient.load();
                    client.async_wait(boost::asio::posix::stream_descriptor::wait_write,
                        strand.wrap([weak, generation](const boost::system::error_code& ec) {
                            if(auto self = weak.lock()) {
                                if(generation != self->activeClient.load())
                                    return;
                                if(ec) {
                                    if(ec != boost::asio::error::operation_aborted) {
                                        LogERR("DALI write wait: {}", ec.message());
                                        self->disconnect();
                                    }
                                } else {
                                    self->write();
                                }
                            }
                        }));
                    return;
                }
                LogSYSERR("DALI send");
                disconnect();
                return;
            }
            if(static_cast<std::size_t>(size) != data.size()) {
                LogERR("DALI short socket send: {}", size);
                disconnect();
                return;
            }
            outgoing.pop_front();
        }
    }

    void disconnect()
    {
        {
            std::lock_guard<std::mutex> lock(eventLock);
            activeClient.store(0);
        }
        boost::system::error_code ec;
        client.close(ec);
        if(ec)
            LogERR("DALI client close: {}", ec.message());
        outgoing.clear();
        LogDBG("DALI client disconnected");
    }

    boost::asio::io_service::strand strand;
    boost::asio::posix::stream_descriptor listener;
    boost::asio::posix::stream_descriptor client;
    std::shared_ptr<Pru> pru;
    std::string path;
    bool ownsPath = false;
    dev_t socketDevice = 0;
    ino_t socketInode = 0;
    // Atomically associate PRU events with the client and TX active on receipt.
    std::mutex eventLock;
    std::atomic<uint64_t> activeClient { 0 };
    uint64_t eventSequence = 0;
    uint64_t nextClient = 0;
    uint64_t txStartEvent = 0;
    bool pendingTx = false;
    std::deque<Buffer> outgoing;
};

DaliBridge::DaliBridge(boost::asio::io_service& io_service, std::shared_ptr<Pru> pru,
                       const std::string& socketPath)
    : state(std::make_shared<State>(io_service, pru, socketPath))
{
    state->start();
    pruSubscribtionHandler = pru->getDaliEvent()
                                 .subscribe(event::subscr(this, &DaliBridge::onDaliMsg))
                                 ->makeScopedDestructor();
}

void DaliBridge::onDaliMsg(PruRxMsg::Buf data)
{
    state->onPru(std::move(data));
}
