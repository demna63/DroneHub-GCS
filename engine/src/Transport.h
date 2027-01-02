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
    /// Who is at the other end. A serial port and TCP have only one. Where many can speak (UDP), the transport gives each
    /// address a number, never one that it has given before. The address keeps it until forget(), also over a closing
    using Peer = uint32_t;
    static constexpr Peer kOnly = 0;

    /// What a message is to a queue: send(), sendFirst(), sendVital(), sendLatest(), sendLast()
    enum class Kind { Other, First, Vital, Latest, Last };

    class Handler
    {
    public:
        virtual void opened() = 0;
        virtual void received(std::span<const uint8_t> data, Peer from = kOnly) = 0;    ///< Any piece of the stream of this peer, not one message
        virtual void closed(const std::string &reason) = 0;             ///< Also when it could not be opened

    protected:
        ~Handler() = default;
    };

    virtual ~Transport() = default;

    /// Answers with opened() or closed(), at once or later. Called again after closed().
    virtual void open(Handler &handler) = 0;
    /// Never waits. What cannot go out now is dropped: an old command must not arrive later. False: there is no such peer.
    virtual bool send(std::span<const uint8_t> data, Peer to) = 0;
    /// The heartbeat. Where messages wait in a queue, it has a place in it however full that is, and stays until it goes
    /// out. One is enough: while it waits, another one is not added.
    virtual bool sendVital(std::span<const uint8_t> data, Peer to) { return send(data, to); }
    /// An order of the pilot: a flight mode, to come back, to land, to disarm. Where messages wait in a queue, it goes out before
    /// all that is neither vital nor another order, and a full queue makes room for it: what was to go out last of the others is
    /// dropped. It grows old like any other message: an old command must not arrive later (#306)
    virtual bool sendFirst(std::span<const uint8_t> data, Peer to) { return send(data, to); }
    /// Only the newest of `what` is worth anything: where the sticks are, a question for the time
    virtual bool sendLatest(std::span<const uint8_t> data, Peer to, uint32_t /*what*/) { return send(data, to); }
    /// Part of something that goes on for a while. On a narrow link those take turns, and each keeps its own order: the plan that is
    /// read before arming does not wait behind all the parameters
    virtual bool sendInTurn(std::span<const uint8_t> data, Peer to, uint32_t /*what*/) { return send(data, to); }
    /// Much, and the vehicle asks again for what it does not get: terrain
    virtual bool sendLast(std::span<const uint8_t> data, Peer to) { return send(data, to); }
    /// Some times a second, for what waits for its time
    virtual void tick() {}
    /// The engine will not send to it any more. When it speaks again, it is a new one.
    virtual void forget(Peer) {}
    /// No call to the handler comes after this.
    virtual void close() = 0;
};

} // namespace dh
