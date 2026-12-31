#pragma once

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <vector>

#include "Engine.h"

/// Time that passes only when the test says so, a transport without any device, and a vehicle that speaks through it.
namespace fake {

using namespace std::chrono_literals;
using Bytes = std::vector<uint8_t>;

struct Wire
{
    dh::Transport::Handler *handler = nullptr;      ///< null: closed
    bool opens = true;                              ///< false: there is no such device now
    bool takes = true;                              ///< false: refuses whatever is sent
    int tries = 0;
    bool many = false;                              ///< like UDP: only who has a number can be reached
    std::map<dh::Transport::Peer, Bytes> sent;
    Bytes first;                                    ///< what was sent as an order of the pilot (sendFirst), to anybody
    std::vector<dh::Transport::Peer> forgotten;

    std::vector<mavlink_message_t> takeSent(dh::Transport::Peer to = dh::Transport::kOnly)
    {
        std::vector<mavlink_message_t> messages;
        dh::Decoder().feed(sent[to], [&](const mavlink_message_t &message) { messages.push_back(message); });
        sent.erase(to);
        return messages;
    }
    void breaks(const char *reason = "unplugged")
    {
        dh::Transport::Handler *const was = std::exchange(handler, nullptr);
        was->closed(reason);
    }
};

class Transport : public dh::Transport
{
public:
    explicit Transport(std::shared_ptr<Wire> wire) : _wire(std::move(wire)) {}
    void open(Handler &handler) override
    {
        ++_wire->tries;
        if (_wire->opens) {
            _wire->handler = &handler;
            handler.opened();
        } else {
            handler.closed("no device");
        }
    }
    bool send(std::span<const uint8_t> data, Peer to) override
    {
        if (!_wire->takes || _wire->many == (to == kOnly)) {
            return false;
        }
        _wire->sent[to].insert(_wire->sent[to].end(), data.begin(), data.end());
        return true;
    }
    bool sendFirst(std::span<const uint8_t> data, Peer to) override
    {
        const bool sent = send(data, to);
        if (sent) {
            _wire->first.insert(_wire->first.end(), data.begin(), data.end());
        }
        return sent;
    }
    void forget(Peer peer) override { _wire->forgotten.push_back(peer); }
    void close() override { _wire->handler = nullptr; }

private:
    std::shared_ptr<Wire> _wire;
};

struct Vehicle
{
    uint8_t systemId = 1;
    uint8_t componentId = MAV_COMP_ID_AUTOPILOT1;
    uint8_t type = MAV_TYPE_QUADROTOR;
    uint8_t autopilot = MAV_AUTOPILOT_ARDUPILOTMEGA;
    uint32_t mode = 4;
    uint8_t state = MAV_STATE_STANDBY;
    bool armed = false;
    mavlink_status_t status{};

    Bytes heartbeat()
    {
        mavlink_message_t message{};
        mavlink_heartbeat_t values{};
        values.type = type;
        values.autopilot = autopilot;
        values.base_mode = uint8_t(MAV_MODE_FLAG_CUSTOM_MODE_ENABLED | (armed ? MAV_MODE_FLAG_SAFETY_ARMED : 0));
        values.custom_mode = mode;
        values.system_status = state;
        (void) mavlink_msg_heartbeat_encode_status(systemId, componentId, &status, &message, &values);
        return bytes(message);
    }
    Bytes text(const char *words)
    {
        mavlink_message_t message{};
        mavlink_statustext_t values{};
        std::copy_n(words, std::min<size_t>(std::char_traits<char>::length(words), sizeof(values.text)), values.text);
        (void) mavlink_msg_statustext_encode_status(systemId, componentId, &status, &message, &values);
        return bytes(message);
    }
    static Bytes bytes(const mavlink_message_t &message)
    {
        Bytes data(MAVLINK_MAX_PACKET_LEN);
        data.resize(mavlink_msg_to_send_buffer(data.data(), &message));
        return data;
    }
};

/// An engine with fake time and what it has reported
struct World
{
    dh::Engine::Time now{1000s};
    std::vector<dh::Engine::Event> events;
    dh::Engine engine;

    explicit World(dh::Engine::Config config = {}) : engine(config, [this]() { return now; })
    {
        engine.onEvent([this](const dh::Engine::Event &event) { events.push_back(event); });
    }

    std::pair<std::shared_ptr<Wire>, int> link()
    {
        auto wire = std::make_shared<Wire>();
        const int id = engine.addLink(std::make_unique<Transport>(wire));
        return {wire, id};
    }

    /// In steps of 100 ms; `each` runs at every full second, before the engine
    void pass(std::chrono::milliseconds time, const std::function<void()> &each = {})
    {
        for (auto passed = 0ms; passed < time; passed += 100ms) {
            now += 100ms;
            if (each && (passed + 100ms) % 1000ms == 0ms) {
                each();
            }
            engine.tick();
        }
    }

    int count(dh::Engine::Event::Kind kind) const
    {
        return int(std::count_if(events.begin(), events.end(), [kind](const auto &event) { return event.kind == kind; }));
    }
};

inline mavlink_message_t commandTo(uint8_t systemId)
{
    mavlink_message_t message{};
    mavlink_command_long_t values{};
    values.target_system = systemId;
    values.target_component = 1;
    values.command = MAV_CMD_REQUEST_MESSAGE;
    values.param1 = 148;
    (void) mavlink_msg_command_long_encode(99, 99, &message, &values);
    return message;
}

} // namespace fake
