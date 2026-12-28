#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace dh {

/// Carries bytes to a vehicle and back: UDP, TCP, a serial port, or what the platform has (USB serial of Android, in Java).
/// It knows nothing of MAVLink, and never opens again by itself: the engine does that, the same way for all.
///
/// Everything here is called on the one thread of the engine, in both directions. A transport that reads on another thread
/// has to hand its data over to that thread first.
class Transport
{
public:
    class Handler
    {
    public:
        virtual void opened() = 0;
        virtual void received(std::span<const uint8_t> data) = 0;       ///< Any piece of the stream, not one message
        virtual void closed(const std::string &reason) = 0;             ///< Also when it could not be opened

    protected:
        ~Handler() = default;
    };

    virtual ~Transport() = default;

    /// Answers with opened() or closed(), at once or later. Called again after closed().
    virtual void open(Handler &handler) = 0;
    /// Never waits. What cannot go out now is dropped: an old command must not arrive later.
    virtual void send(std::span<const uint8_t> data) = 0;
    /// No call to the handler comes after this.
    virtual void close() = 0;
};

} // namespace dh
