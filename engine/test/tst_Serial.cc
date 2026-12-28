#include <doctest.h>

#include <asio.hpp>
#ifndef _WIN32
#include <cstdlib>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#endif

#include "Loop.h"
#include "Serial.h"

using namespace fake;

#ifdef _WIN32

// There is no pseudo terminal, and a pair of virtual ports needs a driver: the cases with a cable run only on the others

TEST_CASE("serial: no such device is said, and only once")
{
    asio::io_context loop;
    Heard heard;
    dh::Serial missing(loop, "no-such-device", 57600);
    missing.open(heard);
    REQUIRE(runs(loop, [&]() { return heard.closings.size() == 1; }));
    settles(loop);
    CHECK(heard.closings.size() == 1);
    CHECK(heard.closings[0].find("no-such-device") != std::string::npos);
    CHECK(heard.openings == 0);
    CHECK_FALSE(missing.send(Bytes{1}, dh::Transport::kOnly));
}

// Only asio is checked here, without a port: Serial.cc relies on it, and a new version could do it in another way
TEST_CASE("serial: the options that Serial.cc sets switch DTR and RTS on, and the rate leaves them on")
{
    using Port = asio::serial_port;
    DCB settings{};
    settings.DCBlength = sizeof(settings);
    settings.fDtrControl = DTR_CONTROL_DISABLE;         // as asio opens it
    settings.fRtsControl = RTS_CONTROL_DISABLE;
    asio::error_code error;
    (void) Port::flow_control(Port::flow_control::none).store(settings, error);
    CHECK_FALSE(error);
    (void) Port::baud_rate(921600).store(settings, error);
    CHECK_FALSE(error);
    CHECK(settings.fDtrControl == DTR_CONTROL_ENABLE);
    CHECK(settings.fRtsControl == RTS_CONTROL_ENABLE);
    CHECK_FALSE(settings.fOutxCtsFlow);
    CHECK_FALSE(settings.fOutxDsrFlow);
    CHECK(settings.BaudRate == 921600);
}

#else

// With a pseudo terminal: what is written on one side comes out at the other, as with a cable

namespace {

struct Cable
{
    int fd = ::posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    std::string device;
    Cable()
    {
        REQUIRE_MESSAGE(fd >= 0, "no pseudo terminal can be opened here (a sandbox?)");
        REQUIRE(::grantpt(fd) == 0);
        REQUIRE(::unlockpt(fd) == 0);
        device = ::ptsname(fd);
    }
    ~Cable() { unplug(); }
    void unplug()
    {
        if (fd >= 0) {
            (void) ::close(std::exchange(fd, -1));
        }
    }
    void says(const Bytes &data) const { REQUIRE(::write(fd, data.data(), data.size()) == ssize_t(data.size())); }
    Bytes hears() const
    {
        Bytes all;
        uint8_t data[4096];
        for (ssize_t size; (size = ::read(fd, data, sizeof(data))) > 0;) {
            all.insert(all.end(), data, data + size);
        }
        return all;
    }
};

Bytes everyByte()
{
    Bytes all;
    for (int i = 0; i < 256; ++i) {
        all.push_back(uint8_t(i));
    }
    return all;
}

} // namespace

TEST_CASE("serial: every byte goes both ways as it is, and is not echoed")
{
    asio::io_context loop;
    const Cable cable;
    Heard heard;
    dh::Serial transport(loop, cable.device, 57600);
    CHECK_FALSE(transport.send(Bytes{1}, dh::Transport::kOnly));
    transport.open(heard);
    REQUIRE(runs(loop, [&]() { return heard.openings == 1; }));
    cable.says(everyByte());                    // a terminal would take some of them as line ends, ^C or ^S
    Bytes came;
    CHECK(runs(loop, [&]() {
        for (const auto &[peer, piece] : std::exchange(heard.data, {})) {
            CHECK(peer == dh::Transport::kOnly);
            came.insert(came.end(), piece.begin(), piece.end());
        }
        return came.size() >= 256;
    }));
    CHECK(came == everyByte());
    settles(loop);
    CHECK(cable.hears().empty());
    CHECK(transport.send(everyByte(), dh::Transport::kOnly));
    CHECK(transport.send(Bytes{1, 2}, dh::Transport::kOnly));
    Bytes expected = everyByte(), sent;
    expected.insert(expected.end(), {1, 2});
    CHECK(runs(loop, [&]() {
        const Bytes piece = cable.hears();
        sent.insert(sent.end(), piece.begin(), piece.end());
        return sent.size() >= expected.size();
    }));
    CHECK(sent == expected);

    termios settings{};
    REQUIRE(::tcgetattr(cable.fd, &settings) == 0);
    CHECK(::cfgetospeed(&settings) == B57600);
}

TEST_CASE("serial: no such device, one in use, and one that is unplugged are said")
{
    asio::io_context loop;
    Cable cable;
    Heard heard, second;
    dh::Serial missing(loop, "/dev/no-such-device", 57600);
    missing.open(heard);
    REQUIRE(runs(loop, [&]() { return heard.closings.size() == 1; }));
    CHECK(heard.closings[0].find("/dev/no-such-device") != std::string::npos);

    dh::Serial transport(loop, cable.device, 115200);
    transport.open(heard);
    REQUIRE(runs(loop, [&]() { return heard.openings == 1; }));
    dh::Serial other(loop, cable.device, 115200);
    if (::geteuid() != 0) {                     // root may open it all the same
        other.open(second);
        REQUIRE(runs(loop, [&]() { return second.closings.size() == 1; }));
        CHECK(second.openings == 0);
    }
    cable.unplug();
    REQUIRE(runs(loop, [&]() { return heard.closings.size() == 2; }));
    CHECK_FALSE(transport.send(Bytes{1}, dh::Transport::kOnly));
    settles(loop);
    CHECK(heard.closings.size() == 2);
}

TEST_CASE("serial: after close() comes nothing, and the device is free")
{
    asio::io_context loop;
    const Cable cable;
    Heard heard, second;
    auto transport = std::make_unique<dh::Serial>(loop, cable.device, 57600);
    transport->open(heard);
    REQUIRE(runs(loop, [&]() { return heard.openings == 1; }));
    SUBCASE("closed") { heard.onData = [&]() { transport->close(); }; }
    SUBCASE("gone") { heard.onData = [&]() { transport.reset(); }; }
    cable.says({1});
    REQUIRE(runs(loop, [&]() { return heard.data.size() == 1; }));
    settles(loop);
    CHECK(heard.closings.empty());
    dh::Serial other(loop, cable.device, 57600);
    other.open(second);
    REQUIRE(runs(loop, [&]() { return second.openings == 1; }));
    cable.says({2});
    REQUIRE(runs(loop, [&]() { return second.data.size() == 1; }));
    CHECK(heard.data.size() == 1);
}

TEST_CASE("serial: the heartbeat is not dropped when the queue is full")
{
    asio::io_context loop;
    const Cable cable;
    checkHeartbeatInFullQueue(loop, std::make_unique<dh::Serial>(loop, cable.device, 57600), 5000, 1, []() {}, [&]() { return cable.hears(); });
}

#endif
