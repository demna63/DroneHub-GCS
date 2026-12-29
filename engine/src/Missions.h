#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Engine.h"
#include "MissionItem.h"
#include "RoundTrip.h"

namespace dh {

/// The plans in the vehicles: mission, geofence and rally points, read over the link of an Engine. Like the engine it knows no
/// clock and no thread: tick() some times a second, after the ones of the engine and of the round trip.
///
/// The items are asked for one by one: PX4 answers only the number that is next, and the one before it again; at any other it
/// breaks the transfer off. For the same reason there is only one transfer at a time with a vehicle.
class Missions
{
public:
    using Time = Engine::Time;
    using Part = MissionPart;

    struct Config
    {
        int mostLists = 7;                                  ///< questions for the number of items. ArduPilot refuses for up to 8 s while somebody uploads
        int mostReads = 5;                                  ///< of one item
        std::chrono::milliseconds againAfter{300};          ///< the vehicle has broken it off
        int mostRestarts = 10;                              ///< of one part
        std::chrono::milliseconds firstTripAtMost{1500};    ///< a transfer waits so long for the first measured round trip
    };

    enum class State {
        None,           ///< never asked for
        Loading,
        Complete,
        Incomplete,     ///< it has ended without all items: Status::why. plan() still has the one from before
    };

    struct Status
    {
        State state = State::None;
        std::string why;                    ///< Incomplete
        int count = 0;                      ///< how many the vehicle says it has, without the home position
        std::optional<uint32_t> id;         ///< PX4: opaque_id
        int lists = 0;                      ///< requests sent since load()
        int reads = 0;
    };

    struct Warning
    {
        enum class Kind {
            ForeignItems,       ///< a part holds commands that do not belong there. PX4 takes them, and leaves them out without a word
            SlowLink,           ///< a round trip takes so long that transfers may fail
        };
        Kind kind;
        std::optional<Part> part;
        std::string text;
    };

    Missions(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now = Engine::Clock::now);
    Missions(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now);
    ~Missions();
    Missions(const Missions &) = delete;
    Missions &operator=(const Missions &) = delete;

    /// Reads all three parts, one after the other. One that fails does not stop the next
    void load(uint8_t systemId);
    Status status(uint8_t systemId, Part part) const;
    /// As it was read from the vehicle: each part from the last time that it was Complete
    MissionPlan plan(uint8_t systemId) const;
    /// Of ArduPilot, which has it as item 0 of the mission
    std::optional<MissionItem> home(uint8_t systemId) const;
    /// They stay as long as their reason
    std::vector<Warning> warnings(uint8_t systemId) const;

    void tick();

private:
    struct Table;

    void _received(const mavlink_message_t &message);
    void _tick(uint8_t systemId, Table &table);
    void _askList(uint8_t systemId, Table &table);
    void _askItem(uint8_t systemId, Table &table);
    void _complete(uint8_t systemId, Table &table);
    void _ends(uint8_t systemId, Table &table, State state, std::string why = {});

    Engine &_engine;
    RoundTrip &_roundTrip;
    const Config _config;
    const std::function<Time()> _now;
    std::vector<int> _listeners;
    std::map<uint8_t, std::unique_ptr<Table>> _tables;
};

} // namespace dh
