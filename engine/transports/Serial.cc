#include "Serial.h"

#include <asio/serial_port.hpp>
#include <cerrno>
#include <utility>

#include "Stream.h"

#ifndef _WIN32
#include <sys/file.h>
#include <sys/ioctl.h>
#endif
#ifdef __APPLE__
#include <IOKit/serial/ioss.h>
#endif

namespace dh {

struct Serial::Session final : Stream<asio::serial_port>
{
    using Stream::Stream;

    asio::error_code start(const std::string &device, unsigned baud)
    {
        using Port = asio::serial_port;
        asio::error_code error;
        (void) io.open(device, error);
        if (error) {
            return error;
        }
#ifndef _WIN32
        // Windows does this by itself. Two programs on one port would each get a part of the messages. The lock is for those
        // who ask for one (another DroneHub), TIOCEXCL for all, but not every driver minds it
        if ((::flock(io.native_handle(), LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK) || ::ioctl(io.native_handle(), TIOCEXCL) != 0) {
            return {errno, asio::error::get_system_category()};
        }
        // "Somebody is there": without it some flight controllers on USB send nothing. The system mostly does this when it
        // opens the port; a port without such a line (a pseudo terminal) refuses it, and that is no error. RTS is left as it is
        int dtr = TIOCM_DTR;
        (void) ::ioctl(io.native_handle(), TIOCMBIS, &dtr);
#endif
        (void) io.set_option(Port::character_size(8), error);
        if (!error) {
            (void) io.set_option(Port::parity(Port::parity::none), error);
        }
        if (!error) {
            (void) io.set_option(Port::stop_bits(Port::stop_bits::one), error);
        }
        if (!error) {
            // Must stay, also though there is no flow control: on Windows this is what switches DTR (as QGC does) and RTS on.
            // asio has switched both off when it opened the port, and no test would see it missing here. See #172
            (void) io.set_option(Port::flow_control(Port::flow_control::none), error);
        }
        if (!error) {
            (void) io.set_option(Port::baud_rate(baud), error);
#ifdef __APPLE__
            if (error) {                    // asio knows the rates of POSIX only, not 460800 or 921600
                error.clear();
                speed_t speed = baud;
                if (::ioctl(io.native_handle(), IOSSIOSPEED, &speed) != 0) {
                    error = {errno, asio::error::get_system_category()};
                }
            }
#endif
        }
        return error;
    }

    void _beforeClose() override
    {
#ifndef _WIN32
        // On Linux the mark stays as long as anybody else has the device, and then it could not be opened again
        if (io.is_open()) {
            (void) ::ioctl(io.native_handle(), TIOCNXCL);
        }
#endif
    }
};

Serial::Serial(asio::io_context &loop, std::string device, unsigned baud) : _loop(loop), _device(std::move(device)), _baud(baud) {}

Serial::~Serial()
{
    close();
}

void Serial::open(Handler &handler)
{
    close();
    _session = std::make_shared<Session>(_loop, handler);
    if (const asio::error_code error = _session->start(_device, _baud)) {
        _session->fail(_device + ": " + error.message());
        return;
    }
    _session->begin();
}

bool Serial::_send(std::span<const uint8_t> data, Peer to, int kind)
{
    if (to != kOnly || !_session || !_session->opened()) {
        return false;
    }
    using Kind = Session::Kind;
    _session->send(data, kind == 2 ? Kind::Vital : kind == 1 ? Kind::First : Kind::Other);
    return true;
}

void Serial::close()
{
    if (const auto session = std::exchange(_session, nullptr)) {
        session->close();
    }
}

} // namespace dh
