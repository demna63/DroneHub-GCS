#pragma once

#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

#include "Transport.h"

namespace dh {

/// A radio with room for so many bytes a second (ExpressLRS) stands between any transport and the vehicle. It takes whatever it is
/// given and loses what does not fit, and then a heartbeat or "come back" is as likely to be lost as one of a hundred pieces of terrain.
/// So not more than that goes out here, and in the order of what it is for.
///
/// What is dropped here was for a transfer that asks again, or has something newer behind it. Nothing of it is an error: send() is
/// false only when there is no such peer, as everywhere.
///
/// The engine has numbered the messages before, so the vehicle sees gaps in the numbers where something was dropped or overtaken, as it
/// did when the radio lost it. Autopilots only count that.
class Paced final : public Transport, private Transport::Handler
{
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;

    /// Orders wait no longer: who gave it has long done something else (EngineHost::kOrderGoodFor is the same)
    static constexpr std::chrono::milliseconds kOrderGoodFor{3000};
    /// And a transfer so long: it then asks again, and the old question would be one too many
    static constexpr std::chrono::milliseconds kLongest{1500};
    /// The link gets its next message so long before it has sent the last one. As long as the pause between two ticks, or it stands still
    static constexpr std::chrono::milliseconds kAhead{60};
    static constexpr size_t kMostOrders = 1024;     ///< bytes
    static constexpr size_t kMostBulk = 3;          ///< messages

    Paced(std::unique_ptr<Transport> transport, uint32_t bytesPerSecond, std::function<Time()> now);

    void open(Transport::Handler &handler) override;
    bool send(std::span<const uint8_t> data, Peer to) override { return _add(Kind::Other, 0, data, to); }
    bool sendVital(std::span<const uint8_t> data, Peer to) override { return _add(Kind::Vital, 0, data, to); }
    bool sendFirst(std::span<const uint8_t> data, Peer to) override { return _add(Kind::First, 0, data, to); }
    bool sendLatest(std::span<const uint8_t> data, Peer to, uint32_t what) override { return _add(Kind::Latest, what, data, to); }
    bool sendInTurn(std::span<const uint8_t> data, Peer to, uint32_t what) override { return _add(Kind::Other, what, data, to); }
    bool sendLast(std::span<const uint8_t> data, Peer to) override { return _add(Kind::Last, 0, data, to); }
    void tick() override;
    void forget(Peer peer) override;
    void close() override;

private:
    struct Message
    {
        Time time;
        std::vector<uint8_t> data;
        Peer to;
        uint32_t what = 0;
    };
    using Queue = std::deque<Message>;

    void opened() override;
    void received(std::span<const uint8_t> data, Peer from) override { _handler->received(data, from); }
    void closed(const std::string &reason) override;

    bool _add(Kind kind, uint32_t what, std::span<const uint8_t> data, Peer to);
    void _pump();
    void _dropOld(Time now);
    Queue *_next();
    void _nextInTurn();
    void _clear();
    static size_t _bytes(const Queue &queue);

    const std::unique_ptr<Transport> _transport;
    const double _bytesPerSecond;
    const std::function<Time()> _now;
    Transport::Handler *_handler = nullptr;
    Queue _vital, _orders, _latest, _others, _bulk;
    uint32_t _last = 0;             ///< what of `_others` has had its turn
    bool _othersTurn = false;       ///< sticks come all the time: a transfer gets every second place beside them
    Time _free{};                   ///< when the link has sent all that it was given
    bool _open = false;
    bool _pumping = false;          ///< a link that closes while it sends calls back in here
};

} // namespace dh
