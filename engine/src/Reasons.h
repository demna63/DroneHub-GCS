#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Engine.h"

namespace dh {

/// Why a vehicle has refused a command. COMMAND_ACK does not say it: the vehicle writes it in a STATUSTEXT, before the answer,
/// with it or up to a second later, and PX4 names the true reason only when it is asked for its checks (MAV_CMD_RUN_PREARM_CHECKS).
/// docs/B10_VEHICLE_PLAN_ka.md. Sends nothing itself: who owns it gives it `check`. No clock and no thread: tick() some times a
/// second, after the one of the engine.
///
/// A text does not name the command that it belongs to. With two refusals at the same time each gets the texts of both.
class Reasons
{
public:
    using Time = Engine::Time;
    using Duration = std::chrono::milliseconds;

    struct Config
    {
        Duration after{1500};           ///< the answer: so long a text still belongs to it
        Duration kept{10000};           ///< a text, to know its copies and its late pieces
        size_t mostTexts = 200;         ///< of one vehicle. What was said before the command makes room; of more only that they were
    };

    struct Reason
    {
        std::string text;               ///< as the vehicle wrote it, not translated or trimmed (PX4 often ends it with a tab). Bytes
                                        ///< of a stranger: perhaps not valid UTF-8. "[...]" stands where pieces are missing
        bool whole = true;              ///< false: something is missing, or perhaps the end is
    };
    /// In the order in which they came, each once. Empty: the vehicle has not said why. When it has said more than there was
    /// room for, the last one is only "[...]", not whole
    using Found = std::function<void(const std::vector<Reason> &)>;

    /// Asks the vehicle to say what its checks find, repeating it when that is needed, and calls `ended` once when that is over:
    /// true when the vehicle has accepted it. It may do so before it returns
    using Ended = std::function<void(bool accepted)>;
    using Check = std::function<void(uint8_t systemId, Ended ended)>;

    Reasons(Engine &engine, Check check, std::function<Time()> now = Engine::Clock::now);
    Reasons(Engine &engine, Check check, Config config, std::function<Time()> now);
    ~Reasons();
    Reasons(const Reasons &) = delete;
    Reasons &operator=(const Reasons &) = delete;

    /// Just before the command is sent for the first time: from now on its texts count. Ends with refused() or drop()
    int watch(uint8_t systemId);
    /// The answer has come. `found` is called once, from tick(), when all texts are there that may still come. It may watch, drop,
    /// and end this object
    void refused(int watch, Found found);
    /// It was not refused, or nobody wants to know why any more. `found` is not called
    void drop(int watch);

    void tick();

private:
    struct Text
    {
        uint8_t systemId = 0;
        uint16_t id = 0;
        bool numbered = false;          ///< false: has no other pieces
        Time first;                     ///< its first piece came
        std::map<uint8_t, std::string> pieces;
    };
    struct Watch
    {
        uint8_t systemId = 0;
        Time from;
        Time until;                     ///< with `found`
        bool checked = false;           ///< asked for
        bool checking = false;          ///< and not over
        bool missed = false;            ///< a text of its time found no room
        Found found;
    };

    void _received(const mavlink_message_t &message);
    bool _hasRoom(uint8_t systemId);
    bool _over(const Watch &watch, Time now) const { return watch.found && !watch.checking && now >= watch.until; }
    void _check(int watch);
    std::vector<Reason> _reasons(const Watch &watch) const;
    static Reason _joined(const Text &text);

    Engine &_engine;
    const Check _askForChecks;
    const Config _config;
    const std::function<Time()> _now;
    int _listener = 0;
    int _last = 0;
    std::vector<Text> _texts;           ///< of the last seconds, in the order in which they began
    std::map<int, Watch> _watches;
    std::shared_ptr<bool> _alive = std::make_shared<bool>(true);        ///< `ended` may be called when this is gone
};

} // namespace dh
