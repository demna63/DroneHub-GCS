/// The engine behind the commands of tools/sitl: one JSON object per line on stdin, one answer per line on stdout after
/// `DRIVER `. For the tests only (test/sitl/README.md); it can send nothing that moves a vehicle.
#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <thread>

#include "Engine.h"
#include "Params.h"
#include "Serial.h"
#include "Tcp.h"
#include "Udp.h"

using json = nlohmann::json;
using Command = nlohmann::ordered_json;       // in what order parameters are written is up to who asks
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
        _params.onChanged([this](const dh::Params::Changed &change) {
            _events.push_back({{"time", _time()}, {"kind", "ParamChanged"}, {"link", 0}, {"system", change.systemId}, {"text", change.name},
                               {"before", _number(change.before)}, {"value", _number(change.now)}});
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
                const Command command = Command::parse(line, nullptr, false);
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

    void _command(const Command &command)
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
            } else if (name == "connect_params") {
                _connectParams(command);
            } else if (name == "refresh_params") {
                _load(command.at("system").get<uint8_t>(), command.value("cache", ""));
            } else if (name == "params") {
                _allParams(command.value("system", uint8_t(1)));
            } else if (name == "params_state") {
                _paramsState(command.at("system").get<uint8_t>());
            } else if (name == "read_param") {
                _readParam(command);
            } else if (name == "check_params_before_arm") {
                _checkParams(command);
            } else if (name == "set_params") {
                _setParams(command);
            } else if (name == "close_messages") {
                _answer({{"ok", true}});            // there is no window with messages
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

    void _connectLink(const Command &command)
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

    /// The link is open, the vehicle is there, and all its parameters are read. Not `connect` of the app: that promises the
    /// plan too
    void _connectParams(const Command &command)
    {
        const std::string folder = command.value("cache", "");
        _connectLink(command);
        const auto end = std::chrono::steady_clock::now() + 30s;
        _wait = [this, end, folder, opened = _wait]() -> std::optional<json> {
            if (const auto link = opened(); link && !link->at("ok")) {
                return link;
            }
            const auto vehicles = _engine.vehicles();
            if (!vehicles.empty()) {
                _load(vehicles.front().systemId, folder);
                return {};
            }
            if (std::chrono::steady_clock::now() > end) {
                return json{{"ok", false}, {"error", "no vehicle in 30 s"}};
            }
            return {};
        };
    }

    /// folder: where the parameters of a PX4 are kept, or empty
    void _load(uint8_t system, const std::string &folder)
    {
        if (!folder.empty()) {
            _params.useStore({[folder](const std::string &key) -> std::optional<std::string> {
                                  std::ifstream file(std::filesystem::path(folder) / key, std::ios::binary);
                                  return file ? std::optional(std::string(std::istreambuf_iterator<char>(file), {})) : std::nullopt;
                              },
                              [folder](const std::string &key, const std::string &text) {
                                  // Under its name only when it is whole
                                  const auto path = std::filesystem::path(folder) / key;
                                  auto unfinished = path;
                                  unfinished += ".new";
                                  std::ofstream file(unfinished, std::ios::binary);
                                  file << text;
                                  file.close();
                                  std::error_code error;
                                  if (file) {
                                      std::filesystem::rename(unfinished, path, error);
                                  }
                              }});
        }
        _params.load(system, folder.empty() ? dh::Params::From::Vehicle : dh::Params::From::Cache);
        _loaded.insert_or_assign(system, dh::Params::State::Loading);
        _wait = [this, system]() -> std::optional<json> {
            const auto status = _params.status(system);
            if (status.state == dh::Params::State::Loading) {
                return {};
            }
            if (status.state == dh::Params::State::Complete) {
                json answer{{"ok", true}, {"params", status.known}};
                if (!status.why.empty()) {
                    answer["warning"] = status.why;
                }
                return answer;
            }
            return json{{"ok", false}, {"error", status.why}, {"params", status.known}, {"missing", status.missing.size()}};
        };
    }

    void _allParams(uint8_t system)
    {
        json values = json::object();
        for (const auto &[name, param] : _params.list(system)) {
            values[name] = _number(param);
        }
        const auto status = _params.status(system);
        json answer{{"ok", status.state == dh::Params::State::Complete}, {"values", values}};
        if (status.state != dh::Params::State::Complete) {
            answer["error"] = status.why.empty() ? _name(status.state) : status.why;
        }
        _answer(answer);
    }

    void _paramsState(uint8_t system)
    {
        const auto status = _params.status(system);
        _answer({{"ok", true}, {"state", _name(status.state)}, {"known", status.known}, {"count", status.count}, {"missing", status.missing},
                 {"why", status.why}, {"from_cache", status.fromCache}, {"hash", status.hash ? json(*status.hash) : json()},
                 {"requests", {{"list", status.lists}, {"read", status.reads}}}});
    }

    void _readParam(const Command &command)
    {
        const auto result = std::make_shared<std::optional<dh::Params::ReadResult>>();
        _params.read(command.at("system").get<uint8_t>(), command.at("name").get<std::string>(),
                     [result](const dh::Params::ReadResult &one) { *result = one; });
        _wait = [result]() -> std::optional<json> {
            if (!*result) {
                return {};
            }
            const auto &param = (*result)->param;
            return param ? json{{"ok", true}, {"value", _number(*param)}, {"type", param->type}, {"exact", param->value.exact}}
                         : json{{"ok", false}, {"error", (*result)->why}};
        };
    }

    /// Nothing is armed by it
    void _checkParams(const Command &command)
    {
        const auto result = std::make_shared<std::optional<dh::Params::ArmCheck>>();
        _params.checkBeforeArm(command.at("system").get<uint8_t>(), [result](const auto &one) { *result = one; });
        _wait = [result]() -> std::optional<json> {
            if (!*result) {
                return {};
            }
            const dh::Params::ArmCheck &check = **result;
            json changed = json::array();
            for (const auto &one : check.changed) {
                changed.push_back({{"name", one.name}, {"before", one.before ? _number(*one.before) : json()},
                                   {"value", one.now ? _number(*one.now) : json()}});
            }
            json answer{{"ok", check.ok}, {"confirm", check.confirm}, {"changed", changed}, {"not_checked", check.notChecked},
                        {"absent", check.absent}};
            if (!check.ok) {
                answer["error"] = check.why;
            }
            return answer;
        };
    }

    /// The three lists mean what they do in tools/sitl/README.md. `why` says more: `not_written` is also what may be written
    void _setParams(const Command &command)
    {
        std::vector<dh::Params::Change> changes;
        for (const auto &[name, value] : command.at("values").items()) {
            changes.push_back({name, _value(value)});
        }
        const auto result = std::make_shared<std::optional<dh::Params::WriteResult>>();
        _params.write(command.at("system").get<uint8_t>(), std::move(changes), [result](const auto &all) { *result = all; });
        _wait = [result]() -> std::optional<json> {
            if (!*result) {
                return {};
            }
            using How = dh::Params::Written::How;
            json written = json::array(), notWritten = json::array(), notSent = json::array(), why = json::object();
            std::string message;
            for (const dh::Params::Written &one : **result) {
                (one.how == How::Written ? written : one.how == How::NotSent ? notSent : notWritten).push_back(one.name);
                if (!one.why.empty()) {
                    why[one.name] = _name(one.how);
                    message = one.name + ": " + one.why;
                }
            }
            return json{{"ok", notWritten.empty() && notSent.empty()}, {"written", written}, {"not_written", notWritten},
                        {"not_sent", notSent}, {"message", message}, {"why", why}};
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
    void _requestMessage(const Command &command)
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
        _params.tick();
        for (auto &[system, state] : _loaded) {
            const auto now = _params.status(system).state;
            if (std::exchange(state, now) != now && now != dh::Params::State::Loading) {
                const std::string kind = now == dh::Params::State::Complete ? "ParamsComplete"
                    : now == dh::Params::State::Incomplete ? "ParamsIncomplete" : "ParamsOutdated";
                _events.push_back({{"time", _time()}, {"kind", kind}, {"link", 0}, {"system", system}, {"text", _params.status(system).why}});
            }
        }
        if (const Wait wait = _wait) {          // a copy: it may set the next one
            if (const auto answer = wait()) {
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

    static const char *_name(dh::Params::State state)
    {
        switch (state) {
        case dh::Params::State::None: return "none";
        case dh::Params::State::Loading: return "loading";
        case dh::Params::State::Complete: return "complete";
        case dh::Params::State::Incomplete: return "incomplete";
        case dh::Params::State::Outdated: return "outdated";
        }
        return "";
    }

    static const char *_name(dh::Params::Written::How how)
    {
        switch (how) {
        case dh::Params::Written::How::Written: return "written";
        case dh::Params::Written::How::OldValue: return "old_value";
        case dh::Params::Written::How::OtherValue: return "other_value";
        case dh::Params::Written::How::Refused: return "refused";
        case dh::Params::Written::How::Unknown: return "unknown";
        case dh::Params::Written::How::NotSent: return "not_sent";
        }
        return "";
    }

    /// A whole number stays one also when it is written as 5.0: as a float it could be rounded to another one, unnoticed
    static std::variant<int64_t, float> _value(const Command &value)
    {
        const double number = value.get<double>();
        if (value.is_number_integer() && !(value.is_number_unsigned() && value.get<uint64_t>() > uint64_t(INT64_MAX))) {
            return value.get<int64_t>();
        }
        if (number == std::trunc(number) && std::abs(number) < 1e15) {
            return int64_t(number);
        }
        return float(number);
    }

    static json _number(const dh::Params::Param &param)
    {
        return std::visit([](auto value) { return json(value); }, param.value.value);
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
    dh::Params _params{_engine};
    std::map<uint8_t, dh::Params::State> _loaded;       ///< what was last said of each in the events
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
