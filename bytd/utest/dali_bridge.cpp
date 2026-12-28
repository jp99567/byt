#include <catch2/catch_test_macros.hpp>

#include "DaliBridge.h"
#include "pru/rpm_iface.h"
#include <array>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

namespace {

std::vector<PruRxMsg::Buf> sentToPru;
bool pruWriteSucceeds = true;

struct TestDirectory {
    std::array<char, 28> name {};
    TestDirectory()
    {
        std::strcpy(name.data(), "/tmp/bytd-dali-XXXXXX");
        if(!::mkdtemp(name.data()))
            throw std::runtime_error("mkdtemp failed");
    }
    ~TestDirectory() { ::rmdir(name.data()); }
    std::string socketPath() const { return std::string(name.data()) + "/socket"; }
};

struct Client {
    int fd;
    explicit Client(const std::string& path)
        : fd(::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0))
    {
        REQUIRE(fd >= 0);
        sockaddr_un addr {};
        addr.sun_family = AF_UNIX;
        REQUIRE(path.size() < sizeof(addr.sun_path));
        std::strcpy(addr.sun_path, path.c_str());
        REQUIRE(::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    }
    ~Client() { if(fd >= 0) ::close(fd); }
    void close() { ::close(fd); fd = -1; }
    void send(const PruRxMsg::Buf& data)
    {
        REQUIRE(::send(fd, data.data(), data.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(data.size()));
    }
    PruRxMsg::Buf receive()
    {
        std::array<uint8_t, 64> data {};
        const auto size = ::recv(fd, data.data(), data.size(), MSG_DONTWAIT);
        REQUIRE(size > 0);
        return { data.begin(), data.begin() + size };
    }
};

void pump(boost::asio::io_service& io)
{
    io.restart();
    while(io.poll() != 0) { }
}

PruRxMsg::Buf frame(uint32_t code, uint32_t bits, uint32_t value)
{
    PruRxMsg::Buf data;
    for(auto word : {code, bits, value}) {
        for(unsigned shift = 0; shift < 32; shift += 8)
            data.push_back(static_cast<uint8_t>(word >> shift));
    }
    return data;
}

PruRxMsg::Buf status(uint32_t code)
{
    auto data = frame(code, 0, 0);
    data.resize(4);
    return data;
}

event::Event<PruRxMsg::Buf>& daliEvent(Pru& pru)
{
    return static_cast<event::Event<PruRxMsg::Buf>&>(pru.getDaliEvent());
}

}

Pru::Pru() = default;
Pru::~Pru() = default;
bool Pru::send(const uint8_t* data, std::size_t len)
{
    sentToPru.emplace_back(data, data + len);
    return pruWriteSucceeds;
}

TEST_CASE("DaliBridge exchanges DALI records and unsubscribes")
{
    TestDirectory dir;
    boost::asio::io_service io;
    auto pru = std::make_shared<Pru>();
    auto& events = daliEvent(*pru);
    sentToPru.clear();

    {
        DaliBridge bridge(io, pru, dir.socketPath());
        CHECK(events.subsribersCount() == 1);
        struct stat st {};
        REQUIRE(::stat(dir.socketPath().c_str(), &st) == 0);
        CHECK((st.st_mode & 0777) == 0660);

        events.notify(status(pru::eDaliRxError));
        pump(io);
        Client client(dir.socketPath());
        pump(io);

        const auto command = frame(pru::eCmdDaliTransmit, 16, 0x1234);
        client.send(command);
        pump(io);
        REQUIRE(sentToPru.size() == 1);
        CHECK(sentToPru[0] == command);

        const auto tx = status(pru::eDaliTxOk);
        const auto rx = frame(pru::eDaliReceived, 8, 0xa5);
        std::thread pruThread([&] {
            events.notify(tx);
            events.notify(rx);
        });
        pruThread.join();
        pump(io);
        CHECK(client.receive() == tx);
        CHECK(client.receive() == rx);
        uint8_t byte;
        CHECK(::recv(client.fd, &byte, 1, MSG_DONTWAIT) == -1);
        CHECK((errno == EAGAIN || errno == EWOULDBLOCK));
    }
    CHECK(events.subsribersCount() == 0);
    CHECK(::access(dir.socketPath().c_str(), F_OK) == -1);
}

TEST_CASE("DaliBridge accepts a new client after disconnect")
{
    TestDirectory dir;
    boost::asio::io_service io;
    auto pru = std::make_shared<Pru>();
    DaliBridge bridge(io, pru, dir.socketPath());
    sentToPru.clear();

    Client first(dir.socketPath());
    pump(io);
    Client busy(dir.socketPath());
    pump(io);
    uint8_t byte;
    CHECK(::recv(busy.fd, &byte, 1, MSG_DONTWAIT) == 0);

    first.send(frame(pru::eCmdDaliTransmit, 24, 0x123456));
    pump(io);
    REQUIRE(sentToPru.size() == 1);
    first.close();
    pump(io);

    Client next(dir.socketPath());
    pump(io);
    CHECK(::recv(next.fd, &byte, 1, MSG_DONTWAIT) == -1);
    CHECK((errno == EAGAIN || errno == EWOULDBLOCK));
    const auto command = frame(pru::eCmdDaliTransmit, 16, 0x1234);
    next.send(command);
    pump(io);
    REQUIRE(sentToPru.size() == 2);
    CHECK(sentToPru.back() == command);

    const auto tx = status(pru::eDaliTxOk);
    daliEvent(*pru).notify(tx);
    pump(io);
    CHECK(next.receive() == tx);
}

TEST_CASE("DaliBridge rejects invalid commands and forwards consecutive commands")
{
    TestDirectory dir;
    boost::asio::io_service io;
    auto pru = std::make_shared<Pru>();
    DaliBridge bridge(io, pru, dir.socketPath());
    sentToPru.clear();

    for(const auto& bad : {
            frame(pru::eCmdDaliTransmit, 0, 0),
            frame(pru::eCmdDaliTransmit, 8, 0x100),
            frame(pru::eCmdOtTransmit, 8, 1),
            PruRxMsg::Buf(13, 0) }) {
        Client client(dir.socketPath());
        pump(io);
        client.send(bad);
        pump(io);
        uint8_t byte;
        CHECK(::recv(client.fd, &byte, 1, MSG_DONTWAIT) == 0);
    }

    CHECK(sentToPru.empty());

    Client client(dir.socketPath());
    pump(io);
    const auto command = frame(pru::eCmdDaliTransmit, 32, 0xffffffff);
    client.send(command);
    pump(io);
    client.send(command);
    pump(io);
    REQUIRE(sentToPru.size() == 2);
    CHECK(sentToPru[0] == command);
    CHECK(sentToPru[1] == command);
    const auto tx = status(pru::eDaliTxOk);
    daliEvent(*pru).notify(tx);
    pump(io);
    CHECK(client.receive() == tx);
}

TEST_CASE("DaliBridge disconnects on invalid PRU events")
{
    TestDirectory dir;
    boost::asio::io_service io;
    auto pru = std::make_shared<Pru>();
    DaliBridge bridge(io, pru, dir.socketPath());
    Client client(dir.socketPath());
    pump(io);

    daliEvent(*pru).notify(frame(pru::eDaliReceived, 8, 0x100));
    pump(io);
    uint8_t byte;
    CHECK(::recv(client.fd, &byte, 1, MSG_DONTWAIT) == 0);

    Client next(dir.socketPath());
    pump(io);
    const auto rx = frame(pru::eDaliReceived, 8, 0xab);
    daliEvent(*pru).notify(rx);
    pump(io);
    CHECK(next.receive() == rx);
}

TEST_CASE("DaliBridge does not replace or remove other filesystem entries")
{
    TestDirectory dir;
    boost::asio::io_service io;
    auto pru = std::make_shared<Pru>();
    const auto path = dir.socketPath();

    int fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    REQUIRE(fd >= 0);
    ::close(fd);
    CHECK_THROWS(DaliBridge(io, pru, path));
    CHECK(::access(path.c_str(), F_OK) == 0);
    REQUIRE(::unlink(path.c_str()) == 0);

    {
        DaliBridge bridge(io, pru, path);
        REQUIRE(::unlink(path.c_str()) == 0);
        fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        REQUIRE(fd >= 0);
        ::close(fd);
    }
    CHECK(::access(path.c_str(), F_OK) == 0);
    REQUIRE(::unlink(path.c_str()) == 0);
}

TEST_CASE("DaliBridge disconnects after a PRU write failure")
{
    TestDirectory dir;
    boost::asio::io_service io;
    auto pru = std::make_shared<Pru>();
    DaliBridge bridge(io, pru, dir.socketPath());
    sentToPru.clear();
    Client client(dir.socketPath());
    pump(io);

    pruWriteSucceeds = false;
    client.send(frame(pru::eCmdDaliTransmit, 16, 0x1234));
    pump(io);
    pruWriteSucceeds = true;
    uint8_t byte;
    CHECK(::recv(client.fd, &byte, 1, MSG_DONTWAIT) == 0);

    Client next(dir.socketPath());
    pump(io);
    const auto command = frame(pru::eCmdDaliTransmit, 16, 0x5678);
    next.send(command);
    pump(io);
    REQUIRE(sentToPru.size() == 2);
    CHECK(sentToPru.back() == command);
}
