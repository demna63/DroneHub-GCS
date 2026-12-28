#pragma once

#include <asio/io_context.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

#include "Transport.h"

namespace dh {

/// A telemetry radio or a flight controller on USB. 8N1, without flow control. No other program can have the port too
class Serial final : public Transport
{
public:
    Serial(asio::io_context &loop, std::string device, unsigned baud);
    ~Serial() override;

    void open(Handler &handler) override;
    bool send(std::span<const uint8_t> data, Peer to) override { return _send(data, to, false); }
    bool sendVital(std::span<const uint8_t> data, Peer to) override { return _send(data, to, true); }
    void close() override;

private:
    bool _send(std::span<const uint8_t> data, Peer to, bool vital);

    struct Session;

    asio::io_context &_loop;
    const std::string _device;
    const unsigned _baud;
    std::shared_ptr<Session> _session;      ///< null: closed
};

} // namespace dh
