/// The engine behind the commands of tools/sitl: one JSON object per line on stdin, one answer per line on stdout after
/// `DRIVER `. For the tests only (test/sitl/README.md); what moves a vehicle it sends only with
/// --allow-commands.
#include <algorithm>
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
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <thread>

#include "Commands.h"
#include "Engine.h"
#include "MarkFiles.h"
#include "Missions.h"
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
    /// `marks`: none, then what is known about an upload ends with the program
    Driver(std::unique_ptr<dh::MarkFiles> marks, bool allowCommands) : _timer(_loop), _marks(std::move(marks))
    {
        _params.measureWith(_roundTrip);
        if (allowCommands) {
            _allowCommands();
        }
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
            } else if (name == "connect") {
                _connectParams(command, true);
            } else if (name == "connect_params") {
                _connectParams(command, false);
            } else if (name == "download_mission") {
                _downloadMission(command);
            } else if (name == "upload_mission") {
                _uploadMission(command);
            } else if (name == "check_before_arm") {
                _checkBeforeArm(command.at("system").get<uint8_t>());
            } else if (name == "arm" || name == "disarm" || name == "set_mode" || name == "takeoff") {
                _order(name, command);
            } else if (name == "modes") {
                _modes(command.at("system").get<uint8_t>());
            } else if (name == "confirm_gone") {
                _confirmGone(command);
            } else if (name == "mission_state") {
                _missionState(command.at("system").get<uint8_t>());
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
        } catch (const std::invalid_argument &error) {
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

    /// The link is open, the vehicle is there, and all its parameters are read. `connect` of the app promises
    /// the plan too. It has no units to choose here
    void _connectParams(const Command &command, bool withPlan)
    {
        const std::string folder = command.value("cache", "");
        _connectLink(command);
        const auto end = std::chrono::steady_clock::now() + 30s;
        _wait = [this, end, folder, withPlan, opened = _wait]() -> std::optional<json> {
            if (const auto link = opened(); link && !link->at("ok")) {
                return link;
            }
            const auto vehicles = _engine.vehicles();
            if (!vehicles.empty()) {
                _load(vehicles.front().systemId, folder, withPlan);
                return {};
            }
            if (std::chrono::steady_clock::now() > end) {
                return json{{"ok", false}, {"error", "no vehicle in 30 s"}};
            }
            return {};
        };
    }

    /// folder: where the parameters of a PX4 are kept, or empty
    void _load(uint8_t system, const std::string &folder, bool withPlan = false)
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
        _wait = [this, system, withPlan]() -> std::optional<json> {
            const auto status = _params.status(system);
            if (status.state == dh::Params::State::Loading) {
                return {};
            }
            if (status.state == dh::Params::State::Complete) {
                json answer{{"ok", true}, {"params", status.known}};
                if (!status.why.empty()) {
                    answer["warning"] = status.why;
                }
                if (!withPlan) {
                    return answer;
                }
                _readPlan(system, [this, system, answer]() mutable {
                    if (const std::string wrong = _wrongInPlan(system); !wrong.empty()) {
                        answer["ok"] = false;
                        answer["error"] = wrong;
                    }
                    return answer;
                });
                return {};
            }
            return json{{"ok", false}, {"error", status.why}, {"params", status.known}, {"missing", status.missing.size()}};
        };
    }

    /// Of a command: "parts" with their names. All three without it
    static std::vector<dh::MissionPart> _parts(const Command &command)
    {
        std::vector<dh::MissionPart> parts(dh::kMissionParts.begin(), dh::kMissionParts.end());
        if (command.contains("parts")) {
            parts.clear();
            for (const std::string name : command["parts"]) {
                const auto part = std::find_if(dh::kMissionParts.begin(), dh::kMissionParts.end(),
                                               [&name](dh::MissionPart one) { return name == dh::missionPartName(one); });
                if (part == dh::kMissionParts.end()) {
                    throw std::invalid_argument("there is no part " + name);
                }
                parts.push_back(*part);
            }
        }
        return parts;
    }

    void _readPlan(uint8_t system, std::function<json()> answer)
    {
        _missions.load(system);
        _planned.insert_or_assign(system, dh::Missions::State::Loading);
        _wait = [this, system, answer = std::move(answer)]() -> std::optional<json> {
            return _planState(system) == dh::Missions::State::Loading ? std::nullopt : std::optional(answer());
        };
    }

    /// Of all three parts. Complete: each of them is
    dh::Missions::State _planState(uint8_t system) const
    {
        using State = dh::Missions::State;
        State all = State::Complete;
        for (const dh::MissionPart part : dh::kMissionParts) {
            const State one = _missions.status(system, part).state;
            if (one == State::Loading || one == State::None) {
                return one;
            }
            all = one == State::Incomplete || all == State::Complete ? one : all;
        }
        return all;
    }

    /// Why it is not complete, for each part, or empty
    std::string _wrongInPlan(uint8_t system, const std::vector<dh::MissionPart> &parts = {dh::kMissionParts.begin(), dh::kMissionParts.end()}) const
    {
        std::string text;
        for (const dh::MissionPart part : parts) {
            if (const auto status = _missions.status(system, part); status.state != dh::Missions::State::Complete) {
                text += (text.empty() ? "" : "; ") + std::string(dh::missionPartName(part)) + ": " + (status.why.empty() ? _name(status.state) : status.why);
            }
        }
        return text;
    }

    /// From the vehicle now. With the numbers of the app: the home position of ArduPilot is item 0, and the target of DO_JUMP
    /// is as the user counts
    void _downloadMission(const Command &command)
    {
        const auto vehicles = _engine.vehicles();
        if (vehicles.empty() && !command.contains("system")) {
            _refuse("there is no vehicle");
            return;
        }
        const uint8_t system = command.contains("system") ? command["system"].get<uint8_t>() : vehicles.front().systemId;
        const std::vector<dh::MissionPart> parts = _parts(command);
        const auto result = [this, system, parts]() {
            const std::string wrong = _wrongInPlan(system, parts);
            json answer{{"ok", wrong.empty()}, {"message", wrong}};
            const dh::MissionPlan plan = _missions.plan(system);
            for (const dh::MissionPart part : parts) {
                json items = json::array();
                const auto add = [&items](const dh::MissionItem &item) {
                    const double scale = dh::missionPositionScale(item.frame);
                    json params = json::array();
                    for (const float param : item.params) {
                        params.push_back(param);        // NaN becomes null
                    }
                    params.insert(params.end(), {item.x / scale, item.y / scale, item.z});
                    items.push_back({{"seq", items.size()}, {"command", item.command}, {"frame", item.frame},
                                     {"autocontinue", item.autocontinue}, {"params", params}});
                };
                // An old plan is not an answer to what is in the vehicle now
                if (_missions.status(system, part).state == dh::Missions::State::Complete) {
                    if (const auto home = _missions.home(system); home && part == dh::MissionPart::Mission) {
                        add(*home);
                    }
                    std::for_each(plan[part].begin(), plan[part].end(), add);
                }
                answer[dh::missionPartName(part)] = items;
            }
            return answer;
        };
        if (!command.contains("parts")) {
            _readPlan(system, result);
            return;
        }
        const auto read = std::make_shared<bool>(false);
        _missions.load(system, parts, [read](const auto &) { *read = true; });
        _wait = [read, result]() { return *read ? std::optional(result()) : std::nullopt; };
    }

    /// Of a place: degrees become the units of MAVLink
    static dh::MissionItem _item(uint16_t command, uint8_t frame, double lat, double lon, float alt, std::array<float, 4> params = {})
    {
        // What does not fit stays out of the bounds, and is refused: cut off it would be another place
        const auto units = [](double degrees) { return int32_t(std::llround(std::clamp(degrees * 1e7, double(INT32_MIN), double(INT32_MAX)))); };
        return {command, frame, 1, params, units(lat), units(lon), alt};
    }

    /// `home`: [lat, lon, alt]. In `mission` only an item with `lat` has a place; null in `params` is NaN. What is wrong in it
    /// is up to the engine
    static dh::MissionPlan _planFrom(const Command &command)
    {
        dh::MissionPlan plan;
        for (const Command &from : command.at("mission")) {
            std::array<float, 4> params{};
            for (size_t i = 0; i < params.size(); ++i) {
                const Command &param = from.at("params").at(i);
                params[i] = param.is_null() ? std::numeric_limits<float>::quiet_NaN() : param.get<float>();
            }
            plan.mission.push_back(_item(from.at("command").get<uint16_t>(), from.at("frame").get<uint8_t>(), from.value("lat", 0.), from.value("lon", 0.),
                                         from.value("alt", 0.f), params));
        }
        for (const Command &polygon : command.at("fence").at("polygons")) {
            const uint16_t kind = polygon.at("inclusion").get<bool>() ? MAV_CMD_NAV_FENCE_POLYGON_VERTEX_INCLUSION : MAV_CMD_NAV_FENCE_POLYGON_VERTEX_EXCLUSION;
            for (const Command &point : polygon.at("points")) {
                plan.fence.push_back(_item(kind, MAV_FRAME_GLOBAL, point.at(0).get<double>(), point.at(1).get<double>(), 0, {float(polygon["points"].size())}));
            }
        }
        for (const Command &circle : command.at("fence").at("circles")) {
            const uint16_t kind = circle.at("inclusion").get<bool>() ? MAV_CMD_NAV_FENCE_CIRCLE_INCLUSION : MAV_CMD_NAV_FENCE_CIRCLE_EXCLUSION;
            plan.fence.push_back(_item(kind, MAV_FRAME_GLOBAL, circle.at("center").at(0).get<double>(), circle["center"].at(1).get<double>(), 0,
                                       {circle.at("radius").get<float>()}));
        }
        for (const Command &point : command.at("rally")) {
            plan.rally.push_back(_item(MAV_CMD_NAV_RALLY_POINT, MAV_FRAME_GLOBAL_RELATIVE_ALT, point.at(0).get<double>(), point.at(1).get<double>(),
                                       point.at(2).get<float>()));
        }
        return plan;
    }

    void _uploadMission(const Command &command)
    {
        const auto vehicles = _engine.vehicles();
        if (vehicles.empty() && !command.contains("system")) {
            _refuse("there is no vehicle");
            return;
        }
        const uint8_t system = command.contains("system") ? command["system"].get<uint8_t>() : vehicles.front().systemId;
        const Command &home = command.at("home");
        const auto result = std::make_shared<std::optional<json>>();
        _missions.upload(system, _planFrom(command),
                         _item(MAV_CMD_NAV_WAYPOINT, MAV_FRAME_GLOBAL, home.at(0).get<double>(), home.at(1).get<double>(), home.at(2).get<float>()),
                         _parts(command), [this, system, result](const std::vector<dh::Missions::Uploaded> &all) {
            json answer{{"uploaded", json::array()}, {"not_uploaded", json::array()}, {"has", json::object()}, {"causes", json::object()},
                        {"changed", json::array()}};
            std::string message;
            for (const dh::Missions::Uploaded &one : all) {
                const std::string part = dh::missionPartName(one.part);
                answer[one.uploaded() ? "uploaded" : "not_uploaded"].push_back(part);
                answer["has"][part] = _name(one.has);
                if (!one.uploaded()) {
                    answer["causes"][part] = _cause(one.cause);
                    message += (message.empty() ? "" : "; ") + part + ": " + one.why;
                }
                for (const dh::MissionDifference &change : one.changed) {
                    answer["changed"].push_back({{"part", part}, {"item", change.item}, {"field", change.field}, {"sent", change.sent}, {"has", change.has}});
                }
            }
            answer["ok"] = answer["not_uploaded"].empty();
            answer["message"] = message;
            answer["warning"] = message.empty() ? "" : "the plan in the vehicle is not the one that was sent: " + message;
            _events.push_back({{"time", _time()}, {"kind", "MissionUploaded"}, {"link", 0}, {"system", system}, {"text", message}});
            *result = answer;
        });
        _wait = [result]() { return *result; };
    }

    /// The parameters, then the plan
    void _check(uint8_t system, std::function<void(const dh::Params::ArmCheck &params, bool ok, const std::string &message)> done)
    {
        _params.checkBeforeArm(system, [this, system, done = std::move(done)](const dh::Params::ArmCheck &params) {
            _missions.checkBeforeArm(system, [done, params](const dh::Missions::Checked &plan) {
                std::string message = params.ok ? "" : "parameters: " + params.why;
                message += (message.empty() || plan.why.empty() ? "" : "; ") + plan.why;
                done(params, params.ok && plan.ok, message);
            });
        });
    }

    /// The plan and the parameters. The plan comes last: its answer counts only for a while (Missions::Config::checkedFor), and a
    /// PX4 may have to give the whole list of its parameters. Both are asked, whatever the first one says. Nothing is armed by it
    void _checkBeforeArm(uint8_t system)
    {
        const auto result = std::make_shared<std::optional<json>>();
        _check(system, [this, system, result](const dh::Params::ArmCheck &params, bool ok, const std::string &message) {
            *result = json{{"ok", ok}, {"message", message}, {"confirm", params.confirm},
                           {"params", _armCheck(params)}, {"warnings", _planWarnings(system)}};
        });
        _wait = [result]() { return *result; };
    }

    void _allowCommands()
    {
        _commands = std::make_unique<dh::Commands>(_engine, _roundTrip);
        _commands->explain();
        _commands->checkBy([this](uint8_t system, const dh::Commands::Answer &answer) {
            _check(system, [this, system, answer](const dh::Params::ArmCheck &params, bool ok, const std::string &message) {
                json changed = json::array();
                std::vector<std::string> toConfirm;
                for (const auto &one : params.changed) {
                    changed.push_back(one.name);
                    if (one.confirm) {
                        toConfirm.push_back(one.name + ": " + (one.before ? _number(*one.before).dump() : "new") + " -> " +
                                            (one.now ? _number(*one.now).dump() : "gone"));
                    }
                }
                _checked[system] = {{"confirm", params.confirm}, {"changed", changed}};
                answer(ok, message, toConfirm);
            });
        });
        _commands->readingBy([this](uint8_t system) -> std::optional<dh::Commands::Reading> {
            const auto status = _params.status(system);
            if (status.state != dh::Params::State::Loading) {
                return {};
            }
            return dh::Commands::Reading{.known = status.known, .count = status.count};
        });
        _commands->onEvent([this](const dh::Commands::Event &event) {
            _events.push_back({{"time", _time()}, {"kind", _name(event.kind)}, {"link", 0}, {"system", event.systemId}, {"text", ""},
                               {"by", event.byUs ? "us" : "other"}, {"armed", event.armed}, {"from", event.from}, {"to", event.to}});
        });
    }

    void _order(const std::string &name, const Command &command)
    {
        const auto system = command.at("system").get<uint8_t>();
        if (!_commands) {
            return _refuse(name + ": only with --allow-commands");
        }
        const auto result = std::make_shared<std::optional<json>>();
        const bool waits = command.value("wait", true);
        const int id = ++_orders;
        const bool arms = name == "arm" || name == "takeoff";
        if (arms) {
            _checked.erase(system);
        }
        const auto done = [this, system, result, waits, id, arms](const dh::Commands::Result &one) {
            std::string message = one.why;
            for (const std::string &reason : one.reasons) {
                message += (message.empty() ? "" : "; ") + reason;
            }
            *result = json{{"ok", one.how == dh::Commands::How::Done}, {"how", _name(one.how)}, {"sent", one.sent},
                           {"result", one.result ? json(_ackName(*one.result)) : json()}, {"reasons", one.reasons}, {"why", one.why},
                           {"message", message}, {"warnings", _planWarnings(system)}};
            if (arms) {
                (**result)["to_confirm"] = one.toConfirm;
            }
            if (const auto checked = _checked.find(system); arms && checked != _checked.end()) {
                (*result)->update(checked->second);
            }
            if (!waits) {
                json event = **result;
                event.update({{"time", _time()}, {"kind", "CommandEnded"}, {"link", 0}, {"system", system}, {"text", message}, {"id", id}});
                _events.push_back(event);
            }
        };
        const auto agreed = command.value("agreed", std::vector<std::string>());
        if (name == "arm") {
            _commands->arm(system, done, agreed);
        } else if (name == "disarm") {
            _commands->disarm(system, done);
        } else if (name == "takeoff") {
            _commands->takeoff(system, command.at("height").get<float>(), done, agreed);
        } else {
            _commands->setMode(system, command.at("mode").get<std::string>(), done);
        }
        if (!waits) {                   // its end is an event
            return _answer({{"ok", true}, {"id", id}});
        }
        _wait = [result]() { return *result; };
    }

    void _modes(uint8_t system)
    {
        if (!_commands) {
            return _refuse("modes: only with --allow-commands");
        }
        json names = json::array();
        for (const dh::Mode &mode : _commands->modes(system)) {
            names.push_back(mode.name);
        }
        _answer({{"ok", !names.empty()}, {"modes", names}});
    }

    void _confirmGone(const Command &command)
    {
        const std::string name = command.at("part").get<std::string>();
        for (const dh::MissionPart part : dh::kMissionParts) {
            if (name == dh::missionPartName(part)) {
                const std::string why = _missions.confirmGone(command.at("system").get<uint8_t>(), part);
                why.empty() ? _answer({{"ok", true}}) : _refuse(why);
                return;
            }
        }
        _refuse("there is no part " + name);
    }

    void _missionState(uint8_t system)
    {
        const auto warnings = _missions.warnings(system);
        json answer{{"ok", true}, {"warnings", _planWarnings(system)}, {"current", json()}};
        if (const auto current = _missions.current(system)) {
            answer["current"] = {{"item", current->item}, {"total", current->total ? json(*current->total) : json()}};
        }
        for (const dh::MissionPart part : dh::kMissionParts) {
            const auto status = _missions.status(system, part);
            const bool doubts = std::any_of(warnings.begin(), warnings.end(), [part](const dh::Missions::Warning &one) {
                return one.part == part && (one.kind == dh::Missions::Warning::Kind::Untrusted || one.kind == dh::Missions::Warning::Kind::Gone
                                            || one.kind == dh::Missions::Warning::Kind::Unverified);
            });
            answer[dh::missionPartName(part)] = {{"state", _name(status.state)}, {"count", status.count}, {"why", status.why},
                                                 {"cause", _cause(status.cause)}, {"progress", status.progress}, {"id", status.id ? json(*status.id) : json()},
                                                 {"trusted", status.state == dh::Missions::State::Complete && !doubts},
                                                 {"requests", {{"list", status.lists}, {"item", status.reads}}}};
        }
        _answer(answer);
    }

    json _planWarnings(uint8_t system) const
    {
        json all = json::array();
        for (const dh::Missions::Warning &warning : _missions.warnings(system)) {
            all.push_back({{"kind", _name(warning.kind)}, {"part", warning.part ? json(dh::missionPartName(*warning.part)) : json()},
                           {"text", warning.text}});
        }
        return all;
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
            answer["error"] = status.why.empty() ? _name(status.state) : status.why.c_str();
        } else if (!status.why.empty()) {
            answer["warning"] = status.why;
        }
        _answer(answer);
    }

    void _paramsState(uint8_t system)
    {
        const auto status = _params.status(system);
        _answer({{"ok", true}, {"state", _name(status.state)}, {"whole", status.whole}, {"known", status.known}, {"count", status.count}, {"missing", status.missing}, {"old", status.old},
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

    static json _armCheck(const dh::Params::ArmCheck &check)
    {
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
    }

    /// Nothing is armed by it
    void _checkParams(const Command &command)
    {
        const auto result = std::make_shared<std::optional<json>>();
        _params.checkBeforeArm(command.at("system").get<uint8_t>(), [result](const auto &check) { *result = _armCheck(check); });
        _wait = [result]() { return *result; };
    }

    /// The three lists mean what they do in tools/sitl/README.md. `why` says more: `not_written` is also what may be written
    void _setParams(const Command &command)
    {
        std::vector<dh::Params::Change> changes;
        const json shown = command.value("shown", json::object());
        for (const auto &[name, value] : command.at("values").items()) {
            changes.push_back({name, _value(value)});
            if (shown.contains(name)) {
                changes.back().shown = _value(shown.at(name));
            }
        }
        const auto result = std::make_shared<std::optional<dh::Params::WriteResult>>();
        _params.write(command.at("system").get<uint8_t>(), std::move(changes), [result](const auto &all) { *result = all; });
        _wait = [result]() -> std::optional<json> {
            if (!*result) {
                return {};
            }
            using How = dh::Params::Written::How;
            json written = json::array(), notWritten = json::array(), notSent = json::array(), why = json::object(), unlisted = json::array();
            std::string message;
            for (const dh::Params::Written &one : **result) {
                if (one.unlisted) {
                    unlisted.push_back(one.name);
                }
                (one.how == How::Written ? written : one.how == How::NotSent ? notSent : notWritten).push_back(one.name);
                if (!one.why.empty()) {
                    why[one.name] = _name(one.how);
                    message = one.name + ": " + one.why;
                }
            }
            return json{{"ok", notWritten.empty() && notSent.empty()}, {"written", written}, {"not_written", notWritten},
                        {"not_sent", notSent}, {"message", message}, {"why", why}, {"unlisted", unlisted}};
        };
    }

    void _state()
    {
        json vehicles = json::array();
        for (const dh::Engine::Vehicle &vehicle : _engine.vehicles()) {
            json ways = json::array();
            for (const dh::Engine::Way &way : vehicle.ways) {
                ways.push_back({{"link", way.link}, {"peer", way.peer}, {"current", way.current}, {"silent", way.silent},
                                {"messages_received", way.messagesReceived}, {"messages_lost", way.messagesLost},
                                {"loss_percent", way.lossPercent ? json(*way.lossPercent) : json()}});
            }
            vehicles.push_back({{"system", vehicle.systemId}, {"component", vehicle.componentId}, {"autopilot", vehicle.autopilot},
                                {"type", vehicle.type}, {"base_mode", vehicle.baseMode}, {"custom_mode", vehicle.customMode},
                                {"lost", vehicle.lost}, {"same_id", vehicle.sameId}, {"deaf", vehicle.deaf}, {"link", vehicle.link}, {"messages_received", vehicle.messagesReceived},
                                {"messages_lost", vehicle.messagesLost}, {"ways", ways},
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
        _roundTrip.tick();
        _missions.tick();
        if (_commands) {
            _commands->tick();
        }
        for (auto &[system, state] : _planned) {
            const auto now = _planState(system);
            if (std::exchange(state, now) != now && now != dh::Missions::State::Loading) {
                _events.push_back({{"time", _time()}, {"kind", now == dh::Missions::State::Complete ? "MissionComplete"
                                    : now == dh::Missions::State::Outdated ? "MissionOutdated" : "MissionIncomplete"},
                                   {"link", 0}, {"system", system}, {"text", _wrongInPlan(system)}});
            }
        }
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
        case Kind::VehicleDeaf: return "VehicleDeaf";
        case Kind::SameIdOnLink: return "SameIdOnLink";
        case Kind::SameIdEnded: return "SameIdEnded";
        }
        return "";
    }

    static const char *_name(dh::Commands::Event::Kind kind)
    {
        using Kind = dh::Commands::Event::Kind;
        switch (kind) {
        case Kind::ArmedChanged: return "ArmedChanged";
        case Kind::ModeChanged: return "ModeChanged";
        case Kind::ArmedAgain: return "ArmedAgain";
        case Kind::ModeReverted: return "ModeReverted";
        case Kind::StaysInTakeoff: return "StaysInTakeoff";
        }
        return "";
    }

    static const char *_name(dh::Commands::How how)
    {
        using How = dh::Commands::How;
        switch (how) {
        case How::Done: return "done";
        case How::Refused: return "refused";
        case How::NotDone: return "not_done";
        case How::Unknown: return "unknown";
        case How::Replaced: return "replaced";
        case How::NotSent: return "not_sent";
        }
        return "";
    }

    /// Of COMMAND_ACK; one that is not known as its number
    static std::string _ackName(uint8_t result)
    {
        constexpr const char *kNames[] = {"ACCEPTED", "TEMPORARILY_REJECTED", "DENIED", "UNSUPPORTED", "FAILED", "IN_PROGRESS", "CANCELLED"};
        return result < std::size(kNames) ? kNames[result] : std::to_string(result);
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

    static const char *_name(dh::Missions::State state)
    {
        switch (state) {
        case dh::Missions::State::None: return "none";
        case dh::Missions::State::Loading: return "loading";
        case dh::Missions::State::Complete: return "complete";
        case dh::Missions::State::Incomplete: return "incomplete";
        case dh::Missions::State::Outdated: return "outdated";
        }
        return "";
    }

    static const char *_name(dh::Missions::Cause::Reason reason)
    {
        switch (reason) {
        case dh::Missions::Cause::Reason::None: return "none";
        case dh::Missions::Cause::Reason::NeverHeard: return "never-heard";
        case dh::Missions::Cause::Reason::Lost: return "lost";
        case dh::Missions::Cause::Reason::TwoAddresses: return "two-addresses";
        case dh::Missions::Cause::Reason::AnotherVehicle: return "another-vehicle";
        case dh::Missions::Cause::Reason::NotIdentified: return "not-identified";
        case dh::Missions::Cause::Reason::NoAnswer: return "no-answer";
        case dh::Missions::Cause::Reason::LinkRefuses: return "link-refuses";
        case dh::Missions::Cause::Reason::StoppedAsking: return "stopped-asking";
        case dh::Missions::Cause::Reason::AsksAgain: return "asks-again";
        case dh::Missions::Cause::Reason::BeginsAgain: return "begins-again";
        case dh::Missions::Cause::Reason::Refused: return "refused";
        case dh::Missions::Cause::Reason::Cancelled: return "cancelled";
        case dh::Missions::Cause::Reason::BreaksOff: return "breaks-off";
        case dh::Missions::Cause::Reason::OnlyRounded: return "only-rounded";
        case dh::Missions::Cause::Reason::Armed: return "armed";
        case dh::Missions::Cause::Reason::MayBeArmed: return "may-be-armed";
        case dh::Missions::Cause::Reason::WrongPlan: return "wrong-plan";
        case dh::Missions::Cause::Reason::NotWrittenDown: return "not-written-down";
        case dh::Missions::Cause::Reason::AnotherUpload: return "another-upload";
        case dh::Missions::Cause::Reason::AnotherPlan: return "another-plan";
        case dh::Missions::Cause::Reason::Untrusted: return "untrusted";
        case dh::Missions::Cause::Reason::Gone: return "gone";
        case dh::Missions::Cause::Reason::Unverified: return "unverified";
        }
        return "";
    }

    /// null: nothing is wrong
    static json _cause(const dh::Missions::Cause &cause)
    {
        if (cause.reason == dh::Missions::Cause::Reason::None) {
            return nullptr;
        }
        return {{"reason", _name(cause.reason)}, {"item", cause.item ? json(*cause.item) : json()}, {"result", cause.result ? json(*cause.result) : json()}};
    }

    static const char *_name(dh::Missions::Uploaded::Has has)
    {
        switch (has) {
        case dh::Missions::Uploaded::Has::New: return "new";
        case dh::Missions::Uploaded::Has::Old: return "old";
        case dh::Missions::Uploaded::Has::Mixed: return "mixed";
        case dh::Missions::Uploaded::Has::Empty: return "empty";
        case dh::Missions::Uploaded::Has::Unknown: return "unknown";
        }
        return "";
    }

    static const char *_name(dh::Missions::Warning::Kind kind)
    {
        switch (kind) {
        case dh::Missions::Warning::Kind::ForeignItems: return "foreign-items";
        case dh::Missions::Warning::Kind::SlowLink: return "slow-link";
        case dh::Missions::Warning::Kind::Changed: return "changed";
        case dh::Missions::Warning::Kind::ChangesUnknown: return "changes-unknown";
        case dh::Missions::Warning::Kind::Untrusted: return "untrusted";
        case dh::Missions::Warning::Kind::Unverified: return "unverified";
        case dh::Missions::Warning::Kind::Gone: return "gone";
        case dh::Missions::Warning::Kind::RecheckFailed: return "recheck-failed";
        case dh::Missions::Warning::Kind::StartsInTheMiddle: return "starts-in-the-middle";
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
    dh::RoundTrip _roundTrip{_engine};
    dh::Params _params{_engine};
    std::unique_ptr<dh::MarkFiles> _marks;
    dh::Missions _missions{_engine, _roundTrip, &std::chrono::steady_clock::now, _marks.get()};
    int _orders = 0;
    std::map<uint8_t, json> _checked;                   ///< before the last arming: what has changed
    std::unique_ptr<dh::Commands> _commands;            ///< none: not allowed
    std::map<uint8_t, dh::Params::State> _loaded;       ///< what was last said of each in the events
    std::map<uint8_t, dh::Missions::State> _planned;
    json _events = json::array();
    Wait _wait;
};

} // namespace

/// --state DIR: what is known about uploads is kept there. --allow-commands: it may arm a vehicle and let it take off
int main(int argc, char **argv)
{
    std::unique_ptr<dh::MarkFiles> marks;
    bool allowCommands = false;
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--allow-commands") {
            allowCommands = true;
        } else if (option == "--state" && i + 1 < argc) {
            marks = std::make_unique<dh::MarkFiles>(argv[++i]);
        } else {
            std::cerr << "usage: dh-engine [--state DIR] [--allow-commands]\n";
            return 2;
        }
    }
#ifdef SIGPIPE
    (void) std::signal(SIGPIPE, SIG_IGN);
#endif
    Driver(std::move(marks), allowCommands).run();
    return 0;
}
