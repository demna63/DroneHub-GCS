#include "Paced.h"

#include <algorithm>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace dh {

Paced::Paced(std::unique_ptr<Transport> transport, uint32_t bytesPerSecond, std::function<Time()> now)
    : _transport(std::move(transport))
    , _bytesPerSecond(bytesPerSecond)
    , _now(std::move(now))
{
    if (bytesPerSecond == 0) {
        throw std::invalid_argument("a link without room for a single byte");
    }
}

void Paced::open(Transport::Handler &handler)
{
    _handler = &handler;
    _transport->open(*this);
}

void Paced::opened()
{
    _clear();
    _open = true;
    _handler->opened();
}

void Paced::closed(const std::string &reason)
{
    _open = false;
    _clear();
    _handler->closed(reason);
}

void Paced::close()
{
    _open = false;
    _clear();
    _transport->close();
}

void Paced::forget(Peer peer)
{
    for (Queue *const queue : {&_vital, &_orders, &_latest, &_others, &_bulk}) {
        std::erase_if(*queue, [peer](const Message &message) { return message.to == peer; });
    }
    _transport->forget(peer);
}

void Paced::tick()
{
    _transport->tick();
    _pump();
}

size_t Paced::_bytes(const Queue &queue)
{
    return std::accumulate(queue.begin(), queue.end(), size_t(0), [](size_t sum, const Message &message) { return sum + message.data.size(); });
}

bool Paced::_add(Kind kind, uint32_t what, std::span<const uint8_t> data, Peer to)
{
    if (!_open) {
        return false;
    }
    const Time now = _now();
    _dropOld(now);
    Message message{now, {data.begin(), data.end()}, to, what};
    // The newest takes the place of the one that it makes worthless
    const auto newest = [&](Queue &queue) {
        const auto old = std::find_if(queue.begin(), queue.end(), [&](const Message &one) { return one.to == to && one.what == what; });
        if (old != queue.end()) {
            *old = std::move(message);
        } else {
            queue.push_back(std::move(message));
        }
    };
    switch (kind) {
    case Kind::Vital:
        newest(_vital);
        break;
    case Kind::First:
        if (_bytes(_orders) + data.size() <= kMostOrders) {
            _orders.push_back(std::move(message));
        }
        break;
    case Kind::Latest:
        newest(_latest);
        break;
    case Kind::Other:
        // More than this of a kind would be old before its turn comes
        {
            size_t waiting = 0;
            for (const Message &one : _others) {
                waiting += one.what == what ? one.data.size() : 0;
            }
            if (waiting == 0 || double(waiting + data.size()) <= _bytesPerSecond * std::chrono::duration<double>(kLongest).count()) {
                _others.push_back(std::move(message));
            }
        }
        break;
    case Kind::Last:
        if (_bulk.size() == kMostBulk) {
            _bulk.pop_front();
        }
        _bulk.push_back(std::move(message));
        break;
    }
    _pump();
    return true;
}

void Paced::_dropOld(Time now)
{
    for (Queue *const queue : {&_orders, &_latest, &_others, &_bulk}) {
        const auto good = queue == &_orders ? kOrderGoodFor : kLongest;
        std::erase_if(*queue, [&](const Message &message) { return now - message.time > good; });
    }
}

Paced::Queue *Paced::_next()
{
    if (!_vital.empty()) {
        return &_vital;
    }
    if (!_orders.empty()) {
        return &_orders;
    }
    if (!_latest.empty() && (!_othersTurn || _others.empty())) {
        _othersTurn = true;
        return &_latest;
    }
    if (!_others.empty()) {
        _othersTurn = false;
        _nextInTurn();
        return &_others;
    }
    return _bulk.empty() ? nullptr : &_bulk;
}

/// Brings to the front the one whose kind has waited longest for a turn: of those with a greater number the smallest, else the smallest
void Paced::_nextInTurn()
{
    const auto before = [this](const Message &a, const Message &b) {
        return std::pair(a.what <= _last, a.what) < std::pair(b.what <= _last, b.what);
    };
    const auto next = std::min_element(_others.begin(), _others.end(), before);         // of equal ones the first, as they came
    _last = next->what;
    std::rotate(_others.begin(), next, next + 1);
}

void Paced::_pump()
{
    if (_pumping || !_open) {
        return;
    }
    _pumping = true;
    const Time now = _now();
    _dropOld(now);
    while (_open && _free <= now + kAhead) {
        Queue *const queue = _next();
        if (!queue) {
            break;
        }
        const Message message = std::move(queue->front());
        queue->pop_front();
        const auto takes = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(double(message.data.size()) / _bytesPerSecond));
        const bool sent = queue == &_vital ? _transport->sendVital(message.data, message.to)
            : queue == &_orders ? _transport->sendFirst(message.data, message.to) : _transport->send(message.data, message.to);
        if (sent) {             // a peer that is not there takes no room
            _free = std::max(_free, now) + takes;
        }
    }
    _pumping = false;
}

void Paced::_clear()
{
    for (Queue *const queue : {&_vital, &_orders, &_latest, &_others, &_bulk}) {
        queue->clear();
    }
    _othersTurn = false;
}

} // namespace dh
