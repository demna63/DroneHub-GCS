#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Decoder.h"
#include "Sequence.h"
#include "Transport.h"

namespace dh {

/// Links, vehicles and the way of the messages between them. Bytes and time come in, bytes and events go out: it has no
/// thread, no timer and no socket. Everything is called on one thread.
class Engine
{
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    using LinkId = int;

    struct Config
    {
        uint8_t systemId = 255;         ///< ArduPilot takes only this one for its ground station (MAV_GCS_SYSID)
        uint8_t componentId = MAV_COMP_ID_MISSIONPLANNER;
        std::chrono::milliseconds heartbeatEvery{1000};
        std::chrono::milliseconds lostAfter{3500};      ///< without any message of the autopilot
        std::chrono::milliseconds mostWithoutHeartbeat{10000};  ///< though others come: on a bad link three of them in a row get lost
                                                                ///< in any minute, and all that is being read begins anew
        std::chrono::milliseconds silentAfter{5000};    ///< an address without a heartbeat of the autopilot: the vehicle has moved,
                                                        ///< or the second one with its id is gone. Longer where it is known to be rarer
        std::chrono::milliseconds reopenAfter{1000};
        std::chrono::milliseconds forgetPeerAfter{10000};       ///< without a byte from it, where many can speak (UDP).
                                                                ///< Never the last address of a vehicle: it may still hear us
        size_t mostPeers = 16;          ///< on one link
        bool askOnlyWay = false;        ///< TIMESYNC once a second also to a vehicle with one way: else nobody sees that it does not hear us there
        std::chrono::milliseconds pilotSilentAfter{0};  ///< without pilotIsThere() no heartbeat goes out. 0: nobody has to say it
    };

    /// One address of one link where a vehicle is heard
    struct Way
    {
        LinkId link = 0;
        Transport::Peer peer = Transport::kOnly;
        bool current = false;           ///< messages to it go here, and none at all while `twoAddresses` or `sameId` is set
        bool silent = false;            ///< nothing of the autopilot for `lostAfter`, or no heartbeat on the whole link for `mostWithoutHeartbeat`
        uint64_t messagesReceived = 0;  ///< of the autopilot. Each way has numbers of its own, or a copy of the same ones
        uint64_t messagesLost = 0;
        std::optional<double> lossPercent;      ///< of the last seconds; empty: too little to judge
        /// When the vehicle has last answered a question of ours here: it hears us. Empty: not since it is heard here, or nobody has
        /// asked (Config::askOnlyWay)
        std::optional<Clock::time_point> lastAnswer;
    };

    struct Vehicle
    {
        uint8_t systemId = 0;
        uint8_t componentId = 0;
        uint8_t autopilot = 0;          ///< MAV_AUTOPILOT
        uint8_t type = 0;               ///< MAV_TYPE
        uint8_t baseMode = 0;
        uint32_t customMode = 0;
        uint8_t status = 0;             ///< MAV_STATE
        bool lost = false;
        bool sameId = false;            ///< two vehicles have this id (SameIdOnLink, and no SameIdEnded yet)
        bool twoAddresses = false;      ///< heard at two of one link lately: it has moved, or there are two. Nothing is sent to it.
                                        ///< Also whenever sameId is
        bool deaf = false;              ///< see VehicleDeaf: what is sent to it gets lost
        LinkId link = 0;                ///< on which messages go to it. Changes only when it is silent, does not hear us
                                        ///< there or hears us much better on another one; and while its heartbeat comes
                                        ///< there, not within 6 s after the last change
        uint64_t messagesReceived = 0;  ///< these three: of the way that messages go to it, as in `ways`
        uint64_t messagesLost = 0;
        std::optional<double> lossPercent;
        std::vector<Way> ways;          ///< all where it was heard lately
    };

    struct Event
    {
        /// SameIdOnLink, with the id of a vehicle: its heartbeat keeps coming from two addresses of a link, so there are most
        /// likely two vehicles; or it comes on two links, and the numbers of the hardware or the clocks there are not the same.
        /// Until SameIdEnded nothing is sent to that id. On two links that comes only when one of them is removed, or when both
        /// are seen to lead to the same vehicle, and not when one is silent: the other vehicle must not get its commands. With our own id: there is another ground station with
        /// it. That is said once for a link, changes nothing, and no SameIdEnded follows. Not for our own heartbeat that a
        /// vehicle with two ways passes on from one to the other
        /// VehicleDeaf: the heartbeat comes on the link that is used, but the vehicle does not hear us there. Somebody answers on
        /// another one, but may be another vehicle, so that one is not used. With Config::askOnlyWay also when nobody answers
        /// anywhere. `Vehicle::deaf` says when it is over: that it is false does not say that the vehicle hears us, `Way::lastAnswer` does
        enum class Kind { LinkOpened, LinkClosed, VehicleFound, VehicleLost, VehicleBack, LinkChanged, SameIdOnLink, SameIdEnded, VehicleDeaf };
        Kind kind;
        LinkId link = 0;
        uint8_t systemId = 0;           ///< of the vehicle; 0 for a link
        std::string text;               ///< why a link has closed, or why another one is used now (LinkChanged) or not (VehicleDeaf)
    };

    /// Whether a message went out, and if not, why
    struct Sent
    {
        enum class Why {
            Sent,
            UnknownMessage,
            NoVehicle,          ///< the target was never heard; or to all, and nobody is there
            TwoAddresses,       ///< the target is heard at two: it has just moved, or there are two of them
            SameId,             ///< there are two of them
            LinkClosed,         ///< the one of the target, or all of them
            Refused,            ///< by the transport, though it is open
        };
        Why why = Why::Sent;
        explicit operator bool() const { return why == Why::Sent; }
        const char *text() const;
    };

    /// Which messages a listener gets. Empty: all
    struct Filter
    {
        std::optional<uint8_t> systemId{};
        std::optional<uint8_t> componentId{};
        std::optional<uint32_t> messageId{};
        /// Only from the address that messages to this vehicle go to, and nothing while it is heard at two: for what must
        /// not be mixed up with the same of another vehicle that has its id
        bool certain = false;
    };
    using Listener = std::function<void(const mavlink_message_t &, LinkId)>;

    explicit Engine(std::function<Time()> now = Clock::now) : Engine(Config(), std::move(now)) {}
    explicit Engine(Config config, std::function<Time()> now = Clock::now);
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    /// Opens it, and again whenever it closes
    LinkId addLink(std::unique_ptr<Transport> transport);
    void removeLink(LinkId id);
    bool linkOpen(LinkId id) const;

    /// To be called some times a second. The heartbeat comes from here: when the engine hangs it ends, and the vehicle
    /// knows that nobody is flying it
    void tick();
    /// Says that the thread of the screen, where the pilot is, does not hang. Wanted about once a second when
    /// Config::pilotSilentAfter is set: else the heartbeat of the engine would say for a screen that hangs that somebody is
    /// flying. As everything here only on the thread of the engine: the screen has it called there (EngineHost::post)
    void pilotIsThere() { _pilotSeen = _now(); }

    /// To the target_system in the message, only to its address. A new address counts when the old one is silent, and until
    /// then nothing is sent to that id on any link: it may be another vehicle (SameIdOnLink), and nobody knows which one
    /// would do it. Without a target or with 0 to everybody on every open link, like the heartbeat.
    /// The sender and the sequence number are set here
    /// What tells the vehicle to do something now (every command but a question for a message, a flight mode, a place to go to)
    /// goes out before a transfer that waits on the link (Transport::sendFirst), whoever sends it: it is known by what it is.
    /// Among themselves these go out as they were given
    Sent send(const mavlink_message_t &message);
    /// The same, but what is for everybody goes out on this link only: for one who sends it on each link himself
    Sent sendOn(LinkId link, const mavlink_message_t &message);

    const Config &config() const { return _config; }
    std::vector<Vehicle> vehicles() const;
    std::optional<Vehicle> vehicle(uint8_t systemId) const;

    /// The pilot chooses the link on which messages go to this vehicle. False, and nothing changes: it is not heard there, or two
    /// vehicles have its id. The choice ends as that of the engine does: when the vehicle falls silent there, does not hear us there or
    /// hears us much better on another one
    bool useLink(uint8_t systemId, LinkId link);

    void onEvent(std::function<void(const Event &)> handler) { _onEvent = std::move(handler); }
    int listen(Filter filter, Listener listener);
    void unlisten(int id);

private:
    struct Link;
    struct Station;
    struct Count;
    struct Path;
    struct Known;
    struct Scope;
    struct OwnHeartbeat { Time time; LinkId link; Transport::Peer peer; mavlink_message_t message; };
    using Entry = std::pair<Filter, Listener>;

    std::shared_ptr<Station> _stationOf(Link &link, Transport::Peer peer);      ///< Null: no room for another one
    bool _isVehicle(LinkId link, Transport::Peer peer) const;                   ///< An address of one
    void _received(Link &link, const mavlink_message_t &message, Transport::Peer from);
    void _heartbeatOf(Link &link, const mavlink_message_t &message, Transport::Peer from);
    /// onlyCertain: the others have heard it already, from another address of the same vehicle
    void _deliver(const mavlink_message_t &message, LinkId link, bool certain, bool onlyCertain = false);
    Sent _send(const mavlink_message_t &message, std::optional<LinkId> only);
    void _breakPaths(LinkId link);
    void _judge(Known &known);              ///< Lost, or on another link?
    /// With two links: is it one vehicle? `again`: only where answers are missing
    void _askWho(uint8_t systemId, Known &known, bool again);
    bool _saysWho(Known &known, const mavlink_message_t &message, LinkId link);     ///< True: an answer that nobody else has asked for
    void _sameId(Known &known, bool before, LinkId link);   ///< Says when it has changed
    bool _sendTo(Link &link, Transport::Peer peer, mavlink_message_t message);
    /// Sent from here just before on another way, and passed on by the vehicle (PX4 with forwarding) from its own address
    bool _isOwnHeartbeat(const Link &link, const mavlink_message_t &message, Transport::Peer from) const;
    bool _sendToAll(Link &link, const mavlink_message_t &message);
    void _report();                         ///< Hands out the events, when nothing is being changed

    std::function<Time()> _now;
    Config _config;
    std::function<void(const Event &)> _onEvent;
    std::map<LinkId, std::unique_ptr<Link>> _links;
    std::map<uint8_t, std::unique_ptr<Known>> _vehicles;
    std::map<int, std::shared_ptr<const Entry>> _listeners;
    std::vector<std::unique_ptr<Link>> _removed;        ///< until the next tick: one of them may be calling right now
    std::deque<Event> _events;
    std::deque<OwnHeartbeat> _ownHeartbeats;            ///< of the last seconds, on every way
    int _changing = 0;
    bool _reporting = false;
    int _lastId = 0;
    Time _nextHeartbeat;
    std::optional<Time> _pilotSeen;
};

} // namespace dh
