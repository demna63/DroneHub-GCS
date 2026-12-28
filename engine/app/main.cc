/// The engine behind the commands of tools/sitl: one JSON object per line on stdin, one answer per line on stdout after
/// `DRIVER `. For the tests only (test/sitl/README.md); it can send nothing that moves a vehicle.
#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <nlohmann/json.hpp>
#include <thread>

#include "Engine.h"
#include "Serial.h"
#include "Tcp.h"
#include "Udp.h"

using json = nlohmann::json;
using namespace std::chrono_literals;

namespace {

constexpr auto kTick = 50ms;

class Driver
{
public:
    Driver() : _timer(_loop)
    {
        _engine.onEvent([this](const dh::Engine::Event &event) {
            _events.push_back({{"time", _time()}, {"kind", _name(event.kind)}, {"link", event.link},
                               {"system", event.systemId}, {"text", event.text}});
        });
        _tick();
    }

    void run()
    {
        std::thread input([this]() {
            std::string line;
            bool quits = false;
            while (!quits && std::getline(std::cin, line)) {
                if (line.empty()) {
                    continue;
                }
                const json command = json::parse(line, nullptr, false);
                quits = command.is_object() && command.contains("cmd") && command["cmd"] == "quit";
                asio::post(_loop, [this, command]() { _command(command); });
            }
            if (!quits) {               // the test program is gone
                asio::post(_loop, [this]() { _loop.stop(); });
            }
        });
        _answer({{"ready", "dh-engine"}});
        _loop.run();
        input.join();
    }

private:
    /// Asked at every tick until it has an answer
    using Wait = std::function<std::optional<json>()>;

    void _command(const json &command)
    {
        try {
            const std::string name = command.at("cmd");
            if (name == "quit") {
                _answer({{"ok", true}});
                _loop.stop();
            } else if (_wait) {
                _refuse("busy");
            } else if (name == "connect_link") {
                _connectLink(command);
            } else if (name == "state") {
                _state();
            } else if (name == "request_message") {
                _requestMessage(command);
            } else {
                _refuse("unknown command " + name);
            }
        } catch (const json::exception &error) {
            _refuse(error.what());
        }
    }

    void _connectLink(const json &command)
    {
        std::unique_ptr<dh::Transport> transport;
        if (command.contains("tcp_port")) {
            transport = std::make_unique<dh::Tcp>(_loop, command.value("host", "127.0.0.1"), command["tcp_port"].get<uint16_t>());
        } else if (command.contains("serial")) {
            transport = std::make_unique<dh::Serial>(_loop, command["serial"].get<std::string>(), command.value("baud", 57600u));
        } else {
            transport = std::make_unique<dh::Udp>(_loop, command.at("udp_port").get<uint16_t>());
        }
        const int id = _engine.addLink(std::move(transport));
        _wait = [this, id]() -> std::optional<json> {
            if (_engine.linkOpen(id)) {
                return json{{"ok", true}, {"link", id}};
            }
            for (const json &event : _events) {
                if (event["link"] == id && event["kind"] == "LinkClosed") {
                    _engine.removeLink(id);
                    return json{{"ok", false}, {"error", event["text"]}};
                }
            }
            return {};
        };
    }

    void _state()
    {
        json vehicles = json::array();
        for (const dh::Engine::Vehicle &vehicle : _engine.vehicles()) {
            vehicles.push_back({{"system", vehicle.systemId}, {"component", vehicle.componentId}, {"autopilot", vehicle.autopilot},
                                {"type", vehicle.type}, {"base_mode", vehicle.baseMode}, {"custom_mode", vehicle.customMode},
                                {"lost", vehicle.lost}, {"same_id", vehicle.sameId}, {"link", vehicle.link}, {"messages_received", vehicle.messagesReceived},
                                {"messages_lost", vehicle.messagesLost},
                                {"loss_percent", vehicle.lossPercent ? json(*vehicle.lossPercent) : json()}});
        }
        _answer({{"ok", true}, {"time", _time()}, {"vehicles", vehicles}, {"events", _events}});
    }

    /// Asks the vehicle for one message of a kind that it does not send by itself: the way there and back
    void _requestMessage(const json &command)
    {
        const auto system = command.at("system").get<uint8_t>();
        const auto id = command.at("message").get<uint32_t>();
        const auto came = std::make_shared<bool>(false);
        const int listener = _engine.listen({.systemId = system, .messageId = id}, [came](const mavlink_message_t &, int) { *came = true; });
        mavlink_message_t message{};
        mavlink_command_long_t values{};
        values.target_system = system;
        values.target_component = MAV_COMP_ID_AUTOPILOT1;
        values.command = MAV_CMD_REQUEST_MESSAGE;
        values.param1 = float(id);
        (void) mavlink_msg_command_long_encode(0, 0, &message, &values);
        if (const auto sent = _engine.send(message); !sent) {
            _engine.unlisten(listener);
            _refuse(sent.text());
            return;
        }
        const auto end = std::chrono::steady_clock::now() + 5s;
        _wait = [this, came, listener, end]() -> std::optional<json> {
            const bool late = std::chrono::steady_clock::now() > end;
            if (!*came && !late) {
                return {};
            }
            _engine.unlisten(listener);
            return *came ? json{{"ok", true}} : json{{"ok", false}, {"error", "no answer in 5 s"}};
        };
    }

    void _tick()
    {
        _engine.tick();
        if (_wait) {
            if (const auto answer = _wait()) {
                _wait = nullptr;
                _answer(*answer);
            }
        }
        _timer.expires_after(kTick);
        _timer.async_wait([this](const asio::error_code &error) {
            if (!error) {
                _tick();
            }
        });
    }

    double _time() const { return std::chrono::duration<double>(std::chrono::steady_clock::now() - _start).count(); }

    static const char *_name(dh::Engine::Event::Kind kind)
    {
        using Kind = dh::Engine::Event::Kind;
        switch (kind) {
        case Kind::LinkOpened: return "LinkOpened";
        case Kind::LinkClosed: return "LinkClosed";
        case Kind::VehicleFound: return "VehicleFound";
        case Kind::VehicleLost: return "VehicleLost";
        case Kind::VehicleBack: return "VehicleBack";
        case Kind::LinkChanged: return "LinkChanged";
        case Kind::SameIdOnLink: return "SameIdOnLink";
        case Kind::SameIdEnded: return "SameIdEnded";
        }
        return "";
    }

    static void _refuse(const std::string &error) { _answer({{"ok", false}, {"error", error}}); }
    static void _answer(const json &answer)
    {
        (void) std::printf("DRIVER %s\n", answer.dump(-1, ' ', false, json::error_handler_t::replace).c_str());
        (void) std::fflush(stdout);
    }

    const std::chrono::steady_clock::time_point _start = std::chrono::steady_clock::now();
    asio::io_context _loop;             // before the engine: its links live in it
    asio::steady_timer _timer;
    dh::Engine _engine;
    json _events = json::array();
    Wait _wait;
};

} // namespace

int main()
{
#ifdef SIGPIPE
    (void) std::signal(SIGPIPE, SIG_IGN);
#endif
    Driver().run();
    return 0;
}
