#pragma once

#include <asio/io_context.hpp>
#include <functional>
#include <string>

#include "Fake.h"

/// For the tests with real sockets and ports
namespace fake {

struct Heard final : dh::Transport::Handler
{
    int openings = 0;
    std::vector<std::string> closings;
    std::vector<std::pair<dh::Transport::Peer, Bytes>> data;
    std::function<void()> onData;
    void opened() override { ++openings; }
    void received(std::span<const uint8_t> piece, dh::Transport::Peer from) override
    {
        data.emplace_back(from, Bytes(piece.begin(), piece.end()));
        if (onData) {
            onData();
        }
    }
    void closed(const std::string &reason) override { closings.push_back(reason); }
};

/// Until it is so, at most 5 s
inline bool runs(asio::io_context &loop, const std::function<bool()> &so)
{
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (!so()) {
        if (std::chrono::steady_clock::now() > end) {
            return false;
        }
        loop.restart();
        loop.run_for(5ms);
    }
    return true;
}

inline void settles(asio::io_context &loop)
{
    loop.restart();
    loop.run_for(50ms);
}

} // namespace fake
