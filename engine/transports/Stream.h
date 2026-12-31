#pragma once

#include <algorithm>
#include <array>
#include <asio/buffer.hpp>
#include <asio/write.hpp>
#include <chrono>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "Transport.h"

namespace dh {

/// Reads and writes one opening of a TCP connection or a serial port (Io). The loop calls what waits in it even after it
/// is closed, so it lives as long as that.
template<typename Io>
class Stream : public std::enable_shared_from_this<Stream<Io>>
{
public:
    template<typename Loop>
    Stream(Loop &loop, Transport::Handler &handler) : io(loop), _handler(handler) {}
    virtual ~Stream() = default;

    bool closed() const { return _closed; }
    bool opened() const { return _opened && !_closed; }

    /// The handler hears nothing from here on
    void close()
    {
        if (!_closed) {
            _closed = true;
            _beforeClose();
            asio::error_code ignored;
            (void) io.close(ignored);
            _onClose();
        }
    }
    void fail(const std::string &reason)
    {
        if (!_closed) {
            close();
            _handler.closed(reason);
        }
    }
    void begin()
    {
        _opened = true;
        _read();
        _handler.opened();
    }
    /// What a message is to the queue (Transport::send, sendFirst, sendVital)
    enum class Kind { Other, First, Vital };

    void send(std::span<const uint8_t> data, Kind kind = Kind::Other)
    {
        const auto now = Clock::now();
        _dropOld(now);
        if (kind == Kind::Vital) {
            if (std::any_of(_waiting.begin(), _waiting.end(), [](const Message &message) { return message.kind == Kind::Vital; })) {
                return;
            }
            _waiting.push_back({now, {data.begin(), data.end()}, kind});
        } else if (false) {         // the next commit: Kind::First
            // Room is made by the others, from the end: they are a transfer that asks again, and the order is asked for once
            while (_waitingBytes + data.size() > kMostWaiting) {
                const auto last = std::find_if(_waiting.rbegin(), _waiting.rend(), [](const Message &message) { return message.kind == Kind::Other; });
                if (last == _waiting.rend()) {
                    return;                     // only orders wait, a whole queue of them
                }
                _waitingBytes -= last->data.size();
                (void) _waiting.erase(std::next(last).base());
            }
            // Before the others, and behind the orders that were given before it
            const auto place = std::find_if(_waiting.begin(), _waiting.end(), [](const Message &message) { return message.kind == Kind::Other; });
            (void) _waiting.insert(place, {now, {data.begin(), data.end()}, kind});
        } else {
            if (_waitingBytes + data.size() > kMostWaiting) {
                return;
            }
            _waiting.push_back({now, {data.begin(), data.end()}, kind});
        }
        _waitingBytes += data.size();
        _write();
    }

    Io io;

protected:
    virtual void _beforeClose() {}
    virtual void _onClose() {}

private:
    using Clock = std::chrono::steady_clock;
    struct Message { Clock::time_point time; std::vector<uint8_t> data; Kind kind; };

    // While one message is on its way a few more wait for it. What has waited longer is dropped as a whole,
    // but not what is vital
    static constexpr size_t kMostWaiting = 4096;
    static constexpr std::chrono::milliseconds kLongest{500};

    void _read()
    {
        io.async_read_some(asio::buffer(_data), [self = this->shared_from_this()](const asio::error_code &error, size_t size) {
            if (self->_closed) {
                return;
            }
            if (error) {
                self->fail(error == asio::error::eof ? "closed by the other side" : error.message());
                return;
            }
            self->_handler.received({self->_data.data(), size});
            if (!self->_closed) {               // the handler may have closed it
                self->_read();
            }
        });
    }

    void _write()
    {
        if (_writing || _waiting.empty()) {
            return;
        }
        _writing = true;
        _current = std::move(_waiting.front().data);
        _waitingBytes -= _current.size();
        _waiting.pop_front();
        asio::async_write(io, asio::buffer(_current), [self = this->shared_from_this()](const asio::error_code &error, size_t) {
            self->_writing = false;
            if (self->_closed) {
                return;
            }
            if (error) {
                self->fail(error.message());
                return;
            }
            self->_dropOld(Clock::now());
            self->_write();
        });
    }

    void _dropOld(Clock::time_point now)
    {
        std::erase_if(_waiting, [&](const Message &message) {
            const bool old = message.kind != Kind::Vital && now - message.time > kLongest;
            _waitingBytes -= old ? message.data.size() : 0;
            return old;
        });
    }

    Transport::Handler &_handler;
    std::array<uint8_t, 4096> _data;
    std::vector<uint8_t> _current;
    std::deque<Message> _waiting;
    size_t _waitingBytes = 0;
    bool _writing = false;
    bool _opened = false;
    bool _closed = false;
};

} // namespace dh
