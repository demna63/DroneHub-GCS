#include "Engine.h"

#include <algorithm>
#include <tuple>

#include "Identity.h"
#include "Ways.h"

namespace dh {

namespace {
constexpr std::chrono::seconds kSampleEvery{1};
constexpr std::chrono::seconds kLossOver{5};
constexpr uint64_t kEnoughToJudge = 10;         ///< messages
constexpr int kAgainOfTwo = 2;                  ///< One heartbeat may come late from the old address of a vehicle that has moved
constexpr std::chrono::seconds kOwnComesBack{5};        ///< The own heartbeat from another way, at the latest. Longer would take more numbers for our own
constexpr std::chrono::seconds kRemember{30};   ///< an address without a heartbeat, to know how rare the next one is
constexpr std::chrono::seconds kHeardLately{2};         ///< a vehicle that is deaf still sends its heartbeat once a second
/// A way that was just taken is not left while its heartbeat comes. A PX4 refuses a new upload for 5.4 s when the way has changed in
/// the middle of one: a second change within that time would leave it no chance to begin again (#224)
constexpr std::chrono::seconds kStaysAfterChange{6};
/// One vehicle that is heard at two addresses of a link, as over Wi-Fi and LTE to one port: every message comes twice, with the same
/// number and the same bytes. Two vehicles with one id do not do that: they count for themselves, and what they say has their own
/// times in it. Heartbeats are no proof, two vehicles that stand still say the same in them (#155)
constexpr size_t kCopiesAsked = 16;                     ///< so many of the last messages of an address are looked for at the other one
constexpr size_t kCopiesEnough = 8;                     ///< of them: both ways may lose some
constexpr std::chrono::seconds kCopyWithin{3};          ///< the slower way brings it later, but not later than that
constexpr std::chrono::seconds kCopiesFor{10};          ///< as old at most: what was the same vehicle then may be another one now
constexpr size_t kPrintsKept = 1024;
constexpr size_t kHalfARound = 128;                     ///< of the 256 numbers that a vehicle gives its messages
/// Two that send the same number at the same moment, and it is not the same message, are two vehicles, however much of what
/// they say is the same (SYS_STATUS and BATTERY_STATUS of two that stand still are, byte for byte). "The same moment" is as
/// far behind as the last message that was the same at both addresses. A message that one way has lost is not seen at all, so
/// it says nothing: only one whose number has gone round (256) since could be taken for it, and that is 250 ms only at more
/// than 1000 messages in a second
constexpr std::chrono::milliseconds kSameMoment{250};
constexpr std::chrono::seconds kDiffersFor{30};         ///< so long after that nobody calls them one vehicle


/// The order to stop the motors at once, also in the air. It does not wait for kStaysAfterChange: see Engine::_send
bool stopsMotors(const mavlink_message_t &message)
{
    if (message.msgid != MAVLINK_MSG_ID_COMMAND_LONG) {
        return false;
    }
    mavlink_command_long_t command;
    mavlink_msg_command_long_decode(&message, &command);
    return command.command == MAV_CMD_COMPONENT_ARM_DISARM && command.param1 == 0.f && command.param2 == 21196.f;
}

/// What tells the vehicle to do something now: a command, a flight mode, a place to go to. On a link where messages wait it must not
/// stand behind a transfer of parameters or of the plan, and a full queue must not drop it (#306). It is known by what it is, so it
/// does not matter who sends it: the engine itself, or the app through one of its links (the emergency stop, "go here", an orbit).
///
/// Every command is one, and not a list of those that are known to change the mode: among themselves orders go out as they were
/// given, so no command can come behind one that was given after it. With a list, a command that is not on it (an orbit) would
/// arrive after the "come back" that the pilot gave later, and the vehicle would end in the orbit. Only what asks the vehicle for a
/// message is none: the engine asks all the time, and nothing depends on when that arrives
bool isOrder(const mavlink_message_t &message)
{
    uint16_t command = 0;
    switch (message.msgid) {
    case MAVLINK_MSG_ID_COMMAND_LONG:
        command = mavlink_msg_command_long_get_command(&message);
        break;
    case MAVLINK_MSG_ID_COMMAND_INT:
        command = mavlink_msg_command_int_get_command(&message);
        break;
    case MAVLINK_MSG_ID_SET_MODE:
    case MAVLINK_MSG_ID_SET_POSITION_TARGET_LOCAL_NED:      // another height, of ArduPilot
    case MAVLINK_MSG_ID_SET_POSITION_TARGET_GLOBAL_INT:
    case MAVLINK_MSG_ID_MISSION_SET_CURRENT:
        return true;
    case MAVLINK_MSG_ID_PARAM_SET:
        // Not an order, but it must not change places with one: "only while it is disarmed" is looked at when the write is sent,
        // and an arming that was given after it would else arrive first. They are few: the engine writes one and waits for the
        // answer. What reads parameters stays behind, there is much of it
        return true;
    case MAVLINK_MSG_ID_MISSION_ITEM:                       // "go there" of an old ArduPilot: current 2, and 3 for the height
        return mavlink_msg_mission_item_get_current(&message) >= 2;
    case MAVLINK_MSG_ID_MISSION_ITEM_INT:
        return mavlink_msg_mission_item_int_get_current(&message) >= 2;
    default:
        return false;
    }
    return command != MAV_CMD_REQUEST_MESSAGE && command != MAV_CMD_SET_MESSAGE_INTERVAL;
}
} // namespace

/// Who speaks on a link. Each has its own stream of bytes, and numbers of its own in what it gets: a vehicle counts lost
/// messages by them
struct Engine::Station
{
    Time lastHeard;
    Decoder decoder;
    mavlink_status_t sending{};
    bool others = false;            ///< Somebody with another id than ours has spoken there: a vehicle, or what passes it on
};

struct Engine::Link final : Transport::Handler
{
    Link(Engine &owner, LinkId number, std::unique_ptr<Transport> carrier) : engine(owner), id(number), transport(std::move(carrier))
    {
        // The transport knows whether there is an only one. It is there before it has said anything
        stations.emplace(Transport::kOnly, std::make_shared<Station>());
    }

    void opened() override;
    void received(std::span<const uint8_t> data, Transport::Peer from) override;
    void closed(const std::string &reason) override;

    /// Also ends the reading of a piece that is just going on
    void resetDecoders()
    {
        for (const auto &[peer, station] : stations) {
            station->decoder.reset();
        }
    }
    void forgetIf(const std::function<bool(Transport::Peer, const Station &)> &unwanted)
    {
        std::erase_if(stations, [&](const auto &entry) {
            if (entry.first == Transport::kOnly || engine._isVehicle(id, entry.first) || !unwanted(entry.first, *entry.second)) {
                return false;
            }
            transport->forget(entry.first);
            return true;
        });
    }

    Engine &engine;
    const LinkId id;
    std::unique_ptr<Transport> transport;
    std::map<Transport::Peer, std::shared_ptr<Station>> stations;
    std::optional<Time> reopenAt;
    bool open = false;
    bool closedReported = false;
    bool sameIdReported = false;
};

/// What has come from the autopilot at one address, and what is missing. Each address has its own: a vehicle can have other
/// numbers on each of its channels, and where the same ones come twice, the copy would hide a loss
struct Engine::Count
{
    struct Sample { Time time; uint64_t received; uint64_t lost; };

    /// What tells a message from every other one of its vehicle
    struct Print
    {
        Time time;
        uint32_t id;
        uint8_t number;
        uint16_t sum;
        bool certain = false;                   ///< it was given to those who want to be sure whose message it is
        int64_t place = 0;                      ///< its number, counted on over the rounds, with those that never came (nextPlace)
        bool same(const Print &other) const
        {
            const auto apart = time < other.time ? other.time - time : time - other.time;
            return id == other.id && number == other.number && sum == other.sum && apart <= kCopyWithin;
        }
    };

    Time lastHeard;                             ///< anything of the autopilot
    bool alive = false;                         ///< only then it counts. Begins with a heartbeat
    Sequence sequence;
    std::deque<Sample> samples;
    std::deque<Print> prints;                   ///< of its last messages, without the heartbeats: see kCopiesAsked
    std::optional<Clock::duration> behind;      ///< the last message that had come at another address before, came here so much later

    void breaks()
    {
        alive = false;
        sequence.restart();
        samples.clear();
        // Not the prints: an address that is silent for a moment is still the other way of the same vehicle, and they get old
        // by themselves (kCopiesFor)
    }
    void heard(const mavlink_message_t &message, Time now, bool certain)
    {
        if (message.msgid == MAVLINK_MSG_ID_HEARTBEAT) {
            return;
        }
        prints.push_back({now, message.msgid, message.seq, message.checksum, certain, nextPlace(message.seq, now)});
        if (prints.size() > kPrintsKept) {
            prints.pop_front();
        }
    }
    /// A number that is a few back was overtaken, when it comes right after the last one. After a silence it is one of the next round:
    /// 240 to 255 were lost. How many whole rounds went by cannot be known: then the place is too low by those
    int64_t nextPlace(uint8_t number, Time now) const
    {
        if (prints.empty()) {
            return 0;
        }
        const int on = uint8_t(number - prints.back().number);
        const bool overtaken = on >= 240 && now - prints.back().time <= kSameMoment;
        return prints.back().place + (overtaken ? on - 256 : on);
    }
    /// Those not more than half a round of the numbers (256) away from `place`: [first, last). Searched from the newest
    auto near(int64_t place) const
    {
        const auto half = int64_t(kHalfARound);
        const auto newest = std::find_if(prints.rbegin(), prints.rend(), [&](const Print &own) { return own.place <= place + half; });
        const auto before = std::find_if(newest, prints.rend(), [&](const Print &own) { return own.place < place - half; });
        return std::pair(before.base(), newest.base());
    }
    /// When half a round before and after this place was. What is the same further away is of another round: ArduCopter sends about
    /// 100 messages a second, so its numbers go round in less than kCopyWithin, and its SYS_STATUS of the round before, unchanged,
    /// was taken for the copy (found by sitl). Counted by the numbers, not by what came: what both ways lose goes on counting
    std::pair<Time, Time> round(int64_t place) const
    {
        if (prints.empty()) {
            return {Time::min(), Time::max()};
        }
        const auto [first, last] = near(place);
        if (first == last) {            // none came so near: all here are older, or newer
            return last == prints.end() ? std::pair(prints.back().time, Time::max()) : std::pair(Time::min(), last->time);
        }
        // The time of those within, and not of the next one: between them there may be a long silence
        return {first == prints.begin() ? Time::min() : first->time, last == prints.end() ? Time::max() : std::prev(last)->time};
    }
    /// The same message here. `round`: of the print at its own address. Counted here too, from when the print came: one of both
    /// addresses may have been silent since, and then only the other one knows how much has been said.
    /// The limit of that: a way that is more than half a round behind, 1.28 s at 100 messages a second, is not seen as the same
    /// vehicle. Then nothing is sent, as before #155
    const Print *find(const Print &print, const std::pair<Time, Time> &round) const
    {
        if (prints.empty()) {
            return nullptr;
        }
        const auto at = std::lower_bound(prints.begin(), prints.end(), print.time, [](const Print &own, Time time) { return own.time < time; });
        const auto [first, last] = near(at == prints.end() ? prints.back().place : at->place);
        const auto found = std::find_if(first, last, [&](const Print &own) {
            return own.time >= round.first && own.time <= round.second && own.same(print);
        });
        return found == last ? nullptr : &*found;
    }
    bool has(const Print &print, const std::pair<Time, Time> &round) const { return find(print, round) != nullptr; }
    /// Another message with the number of this one has come here at that time: see kSameMoment
    bool hasAnotherAt(const Print &print, Time at) const
    {
        return std::any_of(prints.rbegin(), prints.rend(), [&](const Print &own) {
            const auto apart = own.time < at ? at - own.time : own.time - at;
            return own.number == print.number && apart <= kSameMoment && (own.id != print.id || own.sum != print.sum);
        });
    }
    /// Its last messages have come here too, or were on their way here when they were looked for
    bool copiedBy(const Count &other, Time now) const
    {
        if (prints.size() < kCopiesAsked || now - prints[prints.size() - kCopiesAsked].time > kCopiesFor) {
            return false;
        }
        size_t found = 0;
        for (size_t i = prints.size() - kCopiesAsked; i < prints.size(); ++i) {
            found += other.has(prints[i], round(prints[i].place));
        }
        return found >= kCopiesEnough;
    }
    void sample(Time now)
    {
        if (samples.empty() || now - samples.back().time >= kSampleEvery) {
            samples.push_back({now, sequence.received(), sequence.lost()});
        }
        while (now - samples.front().time > kLossOver) {
            samples.pop_front();
        }
    }
    std::optional<double> lossPercent() const
    {
        if (samples.empty()) {
            return {};
        }
        const uint64_t received = sequence.received() - samples.front().received;
        // What was missing at the start of the time may have come late since
        const uint64_t lost = sequence.lost() - std::min(sequence.lost(), samples.front().lost);
        if (received + lost < kEnoughToJudge) {
            return {};
        }
        return 100. * double(lost) / double(received + lost);
    }
};

/// A vehicle on one link
struct Engine::Path
{
    struct Address
    {
        Time last;
        Clock::duration gap{};                  ///< between its last two heartbeats
        Time since;                             ///< heard from then on without a silence

        /// Silent only after `silence`, or, where the heartbeat is rarer than that, when it has not come twice
        bool inUse(Time now, Clock::duration silence) const { return now - last < (gap < silence ? silence : gap * 5 / 2); }
    };

    Time lastHeartbeat;
    bool alive = false;
    bool closed = false;                        ///< the link was, and no heartbeat has come since
    Transport::Peer peer = Transport::kOnly;    ///< of the vehicle: stays as long as its heartbeat still comes from there
    std::map<Transport::Peer, Address> addresses;   ///< all where the heartbeat of its autopilot came from lately
    int again = 0;                              ///< heartbeats from `peer` since another address is there
    bool sameId = false;                        ///< two vehicles have this id: reported, and not over yet
    std::map<Transport::Peer, Count> counts;    ///< of `peer`, also when it is silent for long, of `addresses`, and where only the heartbeat is missing
    std::optional<Time> differed;               ///< two addresses have said something else under one number: see kSameMoment

    int inUse(Time now, Clock::duration silence) const
    {
        return int(std::count_if(addresses.begin(), addresses.end(), [&](const auto &entry) { return entry.second.inUse(now, silence); }));
    }
    /// Heard at more than one address, and everything that comes from the others is what comes from `peer`: one vehicle on
    /// several ways (kCopiesAsked). The newest messages of the faster way are not on the slower one yet, so either of both
    /// may be the one whose last messages are found at the other
    bool oneStream(Time now, Clock::duration silence) const
    {
        const auto own = counts.find(peer);
        if (own == counts.end() || inUse(now, silence) < 2 || (differed && now - *differed < kDiffersFor)) {
            return false;
        }
        return std::all_of(addresses.begin(), addresses.end(), [&](const auto &entry) {
            if (entry.first == peer || !entry.second.inUse(now, silence)) {
                return true;
            }
            const auto other = counts.find(entry.first);
            return other != counts.end() && (other->second.copiedBy(own->second, now) || own->second.copiedBy(other->second, now));
        });
    }
    /// Heard at two addresses, and nobody knows whether it is one vehicle: it has moved, or there are two
    bool inDoubt(Time now, Clock::duration silence) const { return inUse(now, silence) > 1 && !oneStream(now, silence); }
    /// Heard at an address here for `silence` without a break, and that after `after` and after the last word of those that are silent now.
    /// Two that fall silent one shortly after the other are not one that is left
    bool hearsLong(Time after, Time now, Clock::duration silence) const
    {
        for (const auto &[from, address] : addresses) {
            if (!address.inUse(now, silence)) {
                after = std::max(after, address.last);
            }
        }
        return std::any_of(addresses.begin(), addresses.end(), [&](const auto &entry) {
            const Address &address = entry.second;
            // Until its next heartbeat is due it is there. One that came after a silence says nothing of the next
            const Time until = address.last > address.since && now - address.last <= address.gap ? now : address.last;
            return address.inUse(now, silence) && until - std::max(after, address.since) >= silence;
        });
    }
    /// One vehicle is
    bool hearsOne(Time after, Time now, Clock::duration silence) const
    {
        return !sameId && !inDoubt(now, silence) && hearsLong(after, now, silence);
    }
    /// What the time that has passed changes. True: there were two vehicles, and now there is only one. That nobody is heard any more
    /// does not end it: both may be there, and nobody knows which one a command would get to (#304). Only when one was heard for
    /// `silence` and the other one not, here or on another link (`elsewhere`)
    bool settle(Time now, Clock::duration silence, bool elsewhere)
    {
        std::erase_if(addresses, [&](const auto &entry) { return !entry.second.inUse(now, std::max<Clock::duration>(silence, kRemember)); });
        const auto current = addresses.find(peer);
        if (current == addresses.end() || !current->second.inUse(now, silence)) {
            const auto latest = std::max_element(addresses.begin(), addresses.end(), [](const auto &a, const auto &b) { return a.second.last < b.second.last; });
            if (latest != addresses.end() && latest->second.inUse(now, silence)) {
                peer = latest->first;
            }
        }
        if (inDoubt(now, silence)) {
            return false;
        }
        again = 0;
        if (sameId && !elsewhere && !hearsLong(Time::min(), now, silence) && !oneStream(now, silence)) {
            return false;
        }
        return std::exchange(sameId, false);
    }
    /// After settle(). True: two vehicles have this id, and it was not said yet. One that has moved is not heard at its old
    /// address any more, but for a heartbeat that was still on its way
    bool heartbeatFrom(Transport::Peer from, Time now, Clock::duration silence)
    {
        const auto [entry, isNew] = addresses.try_emplace(from);
        if (isNew || !entry->second.inUse(now, silence)) {
            entry->second.since = now;
        }
        entry->second.gap = isNew ? Clock::duration::zero() : now - entry->second.last;
        entry->second.last = lastHeartbeat = now;
        Count &count = counts[from];
        count.lastHeard = now;
        count.alive = true;
        const auto current = addresses.find(peer);
        if (current == addresses.end() || !current->second.inUse(now, silence)) {
            peer = from;
        }
        if (from == peer && inDoubt(now, silence)) {
            ++again;
        }
        return again >= kAgainOfTwo && !std::exchange(sameId, true);
    }
    void breaks()
    {
        alive = false;
        for (auto &[from, count] : counts) {
            count.breaks();
        }
    }
    void sample(Time now, Clock::duration lostAfter)
    {
        for (auto &[from, count] : counts) {
            if (count.alive && now - count.lastHeard >= lostAfter) {
                count.breaks();
            }
            if (count.alive) {
                count.sample(now);
            }
        }
        std::erase_if(counts, [&](const auto &entry) {
            return entry.first != peer && !addresses.contains(entry.first) && now - entry.second.lastHeard >= kRemember;
        });
    }
};

struct Engine::Known
{
    explicit Known(bool askOnlyWay) : ways(askOnlyWay) {}

    Vehicle vehicle;
    std::map<LinkId, Path> paths;
    Ways ways;                                  ///< the same links
    std::optional<Time> changed;                ///< when another way was taken last
    std::optional<LinkId> held;                 ///< a better way that is not taken yet only because of kStaysAfterChange
    /// The number of the hardware of the vehicle that messages went to. Stays when the engine does not know any more who is on
    /// that link, until somebody there hears us and does not say a number
    std::string number;

    bool sameId() const
    {
        return ways.two() || std::any_of(paths.begin(), paths.end(), [](const auto &entry) { return entry.second.sameId; });
    }
    /// On another link than this one, after the last word on this one
    bool hearsOneBut(LinkId link, Time now, Clock::duration silence) const
    {
        const Time after = paths.at(link).lastHeartbeat;
        return std::any_of(paths.begin(), paths.end(), [&](const auto &entry) { return entry.first != link && entry.second.hearsOne(after, now, silence); });
    }
    bool twoAddresses(Time now, Clock::duration silence) const
    {
        return std::any_of(paths.begin(), paths.end(), [&](const auto &entry) { return entry.second.inDoubt(now, silence); });
    }
};

/// While something is being changed nobody outside is called; the events go out at the end
struct Engine::Scope
{
    explicit Scope(Engine &owner) : engine(owner) { ++engine._changing; }
    ~Scope()
    {
        --engine._changing;
        engine._report();
    }
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;
    Engine &engine;
};

void Engine::Link::opened()
{
    const Scope scope(engine);
    open = true;
    closedReported = false;
    engine._events.push_back({Event::Kind::LinkOpened, id, 0, {}});
}

void Engine::Link::received(std::span<const uint8_t> data, Transport::Peer from)
{
    // Held here: a listener may close the link
    const std::shared_ptr<Station> station = engine._stationOf(*this, from);
    if (station) {
        station->decoder.feed(data, [&](const mavlink_message_t &message) {
            station->others = station->others || message.sysid != engine._config.systemId;
            engine._received(*this, message, from);
        });
    }
}

void Engine::Link::closed(const std::string &reason)
{
    const Scope scope(engine);
    open = false;
    resetDecoders();
    forgetIf([](Transport::Peer, const Station &) { return true; });
    reopenAt = engine._now() + engine._config.reopenAfter;
    if (!closedReported) {
        closedReported = true;
        engine._events.push_back({Event::Kind::LinkClosed, id, 0, reason});
    }
    engine._breakPaths(id);
}

Engine::Engine(Config config, std::function<Time()> now) : _now(std::move(now)), _config(config) {}

Engine::~Engine()
{
    for (const auto &[id, link] : _links) {
        link->transport->close();
    }
}

Engine::LinkId Engine::addLink(std::unique_ptr<Transport> transport)
{
    const Scope scope(*this);
    const LinkId id = ++_lastId;
    Link &link = *_links.emplace(id, std::make_unique<Link>(*this, id, std::move(transport))).first->second;
    link.transport->open(link);
    return id;
}

void Engine::removeLink(LinkId id)
{
    const auto found = _links.find(id);
    if (found == _links.end()) {
        return;
    }
    const Scope scope(*this);
    Link &link = *found->second;
    link.transport->close();
    link.open = false;
    link.resetDecoders();
    _removed.push_back(std::move(found->second));
    _links.erase(found);
    _breakPaths(id);
    for (const auto &[systemId, known] : _vehicles) {
        const auto path = known->paths.find(id);
        if (path != known->paths.end()) {
            const bool before = known->sameId();
            known->paths.erase(path);
            known->ways.remove(id);
            _sameId(*known, before, id);
        }
    }
}

bool Engine::linkOpen(LinkId id) const
{
    const auto found = _links.find(id);
    return found != _links.end() && found->second->open;
}

void Engine::tick()
{
    const Scope scope(*this);
    _removed.clear();
    const Time now = _now();
    for (const auto &[id, link] : _links) {
        link->forgetIf([&](Transport::Peer, const Station &station) { return now - station.lastHeard >= _config.forgetPeerAfter; });
        if (link->reopenAt && now >= *link->reopenAt) {
            link->reopenAt.reset();
            link->transport->open(*link);
        }
        link->transport->tick();
    }
    if (now >= _nextHeartbeat) {
        _nextHeartbeat += _config.heartbeatEvery;
        if (_nextHeartbeat <= now) {            // the first one, or after a pause
            _nextHeartbeat = now + _config.heartbeatEvery;
        }
        mavlink_message_t message{};
        mavlink_heartbeat_t values{};
        values.type = MAV_TYPE_GCS;
        values.autopilot = MAV_AUTOPILOT_INVALID;
        values.system_status = MAV_STATE_ACTIVE;
        mavlink_status_t status{};
        (void) mavlink_msg_heartbeat_encode_status(_config.systemId, _config.componentId, &status, &message, &values);
        for (const auto &[systemId, known] : _vehicles) {
            _askWho(systemId, *known, false);
        }
        const bool pilot = _config.pilotSilentAfter == Clock::duration::zero() || (_pilotSeen && now - *_pilotSeen < _config.pilotSilentAfter);
        for (const auto &[id, link] : _links) {
            if (pilot) {
                (void) _sendToAll(*link, message);
            }
        }
    }
    for (const auto &[systemId, known] : _vehicles) {
        for (auto &[id, path] : known->paths) {
            const bool before = known->sameId();
            const Transport::Peer peer = path.peer;
            (void) path.settle(now, _config.silentAfter, known->hearsOneBut(id, now, _config.silentAfter));
            if (path.peer != peer) {
                known->ways.forget(id);
            }
            _sameId(*known, before, id);
            if (path.alive && now - path.lastHeartbeat >= _config.lostAfter) {
                path.breaks();
            }
            path.sample(now, _config.lostAfter);
        }
        _judge(*known);
        _askWho(systemId, *known, true);
    }
}

const char *Engine::Sent::text() const
{
    switch (why) {
    case Why::Sent: return "sent";
    case Why::UnknownMessage: return "no such message is known";
    case Why::NoVehicle: return "there is no such vehicle";
    case Why::TwoAddresses: return "the vehicle is heard at two addresses";
    case Why::SameId: return "two vehicles have this id";
    case Why::LinkClosed: return "the link is closed";
    case Why::Refused: return "the link has refused it";
    }
    return "";
}

Engine::Sent Engine::send(const mavlink_message_t &message)
{
    return _send(message, {});
}

Engine::Sent Engine::sendOn(LinkId link, const mavlink_message_t &message)
{
    return _send(message, link);
}

Engine::Sent Engine::_send(const mavlink_message_t &message, std::optional<LinkId> only)
{
    using Why = Sent::Why;
    const mavlink_msg_entry_t *const entry = mavlink_get_msg_entry(message.msgid);
    if (!entry) {
        return {Why::UnknownMessage};
    }
    const Scope scope(*this);
    uint8_t target = 0;
    // Zeros at the end of a message are cut off
    if ((entry->flags & MAV_MSG_ENTRY_FLAG_HAVE_TARGET_SYSTEM) && entry->target_system_ofs < message.len) {
        target = uint8_t(_MAV_PAYLOAD(&message)[entry->target_system_ofs]);
    }
    if (target != 0) {
        const auto known = _vehicles.find(target);
        const auto link = known == _vehicles.end() ? _links.end() : _links.find(known->second->vehicle.link);
        if (known == _vehicles.end()) {
            return {Why::NoVehicle};
        }
        if (known->second->sameId()) {
            return {Why::SameId};
        }
        const auto &paths = known->second->paths;
        if (known->second->twoAddresses(_now(), _config.silentAfter)) {
            return {Why::TwoAddresses};
        }
        if (link == _links.end()) {
            return {Why::LinkClosed};
        }
        if (!link->second->open) {
            return {Why::LinkClosed};
        }
        bool sent = _sendTo(*link->second, paths.at(link->first).peer, message);
        // The way in use does not answer, and the one that _judge would take is only not taken yet (kStaysAfterChange). That wait
        // is for an upload; the order to stop the motors goes there too, now. It is the same vehicle there: _judge has seen to
        // that, as for the change itself. Twice does no harm: the motors are stopped once
        if (const auto held = known->second->held; held && stopsMotors(message)) {
            const auto other = _links.find(*held);
            const auto path = paths.find(*held);
            if (other != _links.end() && other->second->open && path != paths.end() && path->second.alive) {
                sent = _sendTo(*other->second, path->second.peer, message) || sent;
            }
        }
        return {sent ? Why::Sent : Why::Refused};
    }
    bool sent = false, open = false, anybody = false;
    for (const auto &[id, link] : _links) {
        if (only && id != *only) {
            continue;
        }
        open = open || link->open;
        // The only one of a link where many can speak is not there
        anybody = anybody || (link->open && link->stations.size() > 1);
        sent = _sendToAll(*link, message) || sent;
    }
    return {sent ? Why::Sent : !open ? Why::LinkClosed : anybody ? Why::Refused : Why::NoVehicle};
}

bool Engine::_sendToAll(Link &link, const mavlink_message_t &message)
{
    std::vector<Transport::Peer> peers;         // a link that closes while it sends forgets them
    for (const auto &[peer, station] : link.stations) {
        peers.push_back(peer);
    }
    bool sent = false;
    for (const Transport::Peer peer : peers) {
        sent = _sendTo(link, peer, message) || sent;
    }
    return sent;
}

bool Engine::_sendTo(Link &link, Transport::Peer peer, mavlink_message_t message)
{
    const auto station = link.stations.find(peer);
    const mavlink_msg_entry_t *const entry = mavlink_get_msg_entry(message.msgid);
    if (!link.open || !entry || station == link.stations.end()) {
        return false;
    }
    if (message.len < entry->max_msg_len) {
        std::fill(_MAV_PAYLOAD_NON_CONST(&message) + message.len, _MAV_PAYLOAD_NON_CONST(&message) + entry->max_msg_len, char(0));
    }
    const bool order = isOrder(message);        // now: the checksum is written behind the payload, where zeros of a command were cut off
    (void) mavlink_finalize_message_buffer(&message, _config.systemId, _config.componentId, &station->second->sending,
                                           entry->min_msg_len, entry->max_msg_len, entry->crc_extra);
    if (message.msgid == MAVLINK_MSG_ID_HEARTBEAT) {
        const Time now = _now();
        while (!_ownHeartbeats.empty() && now - _ownHeartbeats.front().time > kOwnComesBack) {
            _ownHeartbeats.pop_front();
        }
        _ownHeartbeats.push_back({now, link.id, peer, message});
    }
    uint8_t data[MAVLINK_MAX_PACKET_LEN];
    const uint16_t length = mavlink_msg_to_send_buffer(data, &message);
    if (order) {
        return link.transport->sendFirst({data, length}, peer);
    }
    switch (message.msgid) {
    case MAVLINK_MSG_ID_HEARTBEAT:
        return link.transport->sendVital({data, length}, peer);
    case MAVLINK_MSG_ID_MANUAL_CONTROL:
    case MAVLINK_MSG_ID_RC_CHANNELS_OVERRIDE:
    case MAVLINK_MSG_ID_TIMESYNC:
        return link.transport->sendLatest({data, length}, peer, message.msgid);
    case MAVLINK_MSG_ID_REQUEST_DATA_STREAM:            // the same again and again, until the vehicle has heard it: one place for each stream
        return link.transport->sendLatest({data, length}, peer,
                                          message.msgid | uint32_t(mavlink_msg_request_data_stream_get_req_stream_id(&message)) << 24);
    case MAVLINK_MSG_ID_TERRAIN_DATA:
    case MAVLINK_MSG_ID_GPS_RTCM_DATA:
        return link.transport->sendLast({data, length}, peer);
    case MAVLINK_MSG_ID_PARAM_REQUEST_READ:
    case MAVLINK_MSG_ID_PARAM_REQUEST_LIST:
        return link.transport->sendInTurn({data, length}, peer, 1);
    case MAVLINK_MSG_ID_MISSION_REQUEST_LIST:
    case MAVLINK_MSG_ID_MISSION_REQUEST_INT:
    case MAVLINK_MSG_ID_MISSION_REQUEST:
    case MAVLINK_MSG_ID_MISSION_COUNT:
    case MAVLINK_MSG_ID_MISSION_ITEM_INT:
    case MAVLINK_MSG_ID_MISSION_ITEM:
    case MAVLINK_MSG_ID_MISSION_ACK:
    case MAVLINK_MSG_ID_MISSION_CLEAR_ALL:
        return link.transport->sendInTurn({data, length}, peer, 2);
    default:
        return link.transport->sendInTurn({data, length}, peer, 0);
    }
}

bool Engine::_isOwnHeartbeat(const Link &link, const mavlink_message_t &message, Transport::Peer from) const
{
    if (message.msgid != MAVLINK_MSG_ID_HEARTBEAT || message.sysid != _config.systemId) {
        return false;
    }
    // Another DroneHub with our id sends the same, and its number may stay just behind ours for ever. But only a vehicle
    // passes ours on, and that one speaks there itself
    const auto station = link.stations.find(from);
    if (station == link.stations.end() || !station->second->others) {
        return false;
    }
    const Time now = _now();
    return std::any_of(_ownHeartbeats.begin(), _ownHeartbeats.end(), [&](const OwnHeartbeat &own) {
        return (own.link != link.id || own.peer != from) && now - own.time <= kOwnComesBack && own.message.seq == message.seq
            && own.message.compid == message.compid && own.message.len == message.len
            && std::equal(_MAV_PAYLOAD(&message), _MAV_PAYLOAD(&message) + message.len, _MAV_PAYLOAD(&own.message));
    });
}

bool Engine::_isVehicle(LinkId link, Transport::Peer peer) const
{
    return std::any_of(_vehicles.begin(), _vehicles.end(), [&](const auto &entry) {
        const auto path = entry.second->paths.find(link);
        return path != entry.second->paths.end() && (path->second.peer == peer || path->second.addresses.contains(peer));
    });
}

std::shared_ptr<Engine::Station> Engine::_stationOf(Link &link, Transport::Peer peer)
{
    auto found = link.stations.find(peer);
    if (found == link.stations.end()) {
        if (link.stations.size() - link.stations.count(Transport::kOnly) >= _config.mostPeers) {
            auto oldest = link.stations.end();
            for (auto it = link.stations.begin(); it != link.stations.end(); ++it) {
                if (it->first != Transport::kOnly && !_isVehicle(link.id, it->first)
                    && (oldest == link.stations.end() || it->second->lastHeard < oldest->second->lastHeard)) {
                    oldest = it;
                }
            }
            if (oldest == link.stations.end()) {
                link.transport->forget(peer);
                return nullptr;
            }
            const Transport::Peer number = oldest->first;
            link.stations.erase(oldest);
            link.transport->forget(number);
        }
        found = link.stations.emplace(peer, std::make_shared<Station>()).first;
    }
    found->second->lastHeard = _now();
    return found->second;
}

void Engine::_received(Link &link, const mavlink_message_t &message, Transport::Peer from)
{
    if (_isOwnHeartbeat(link, message, from)) {
        return;
    }
    if (message.msgid == MAVLINK_MSG_ID_HEARTBEAT) {
        const Scope scope(*this);
        _heartbeatOf(link, message, from);
    }
    bool certain = false;
    bool one = false;                           // one vehicle at several addresses of this link
    bool again = false;                         // heard before from another address, but not by those who want to be sure
    const auto known = _vehicles.find(message.sysid);
    if (known != _vehicles.end()) {
        auto path = known->second->paths.find(link.id);
        if (path != known->second->paths.end() && message.compid == known->second->vehicle.componentId) {
            const auto count = path->second.counts.find(from);
            const Time now = _now();
            // One vehicle on several ways of this link: what has come on another one already is not said twice, and what only
            // this one has brought is not lost. Also before it is known that it is one: the same bytes say nothing new, whoever
            // has sent them. Its heartbeat is taken from the address that messages go to
            const bool heartbeat = message.msgid == MAVLINK_MSG_ID_HEARTBEAT;
            const Count::Print print{now, message.msgid, message.seq, message.checksum};
            const auto round = count == path->second.counts.end() ? std::pair(Time::min(), Time::max()) : count->second.round(count->second.nextPlace(message.seq, now));
            for (const auto &[peer, other] : path->second.counts) {
                if (heartbeat || count == path->second.counts.end() || peer == from || !path->second.addresses.contains(peer)) {
                    continue;
                }
                if (const Count::Print *before = other.find(print, round)) {
                    const Clock::duration behind = now - before->time;
                    const auto until = count->second.behind;
                    count->second.behind = behind;
                    // What came before it was known how far behind this address is was compared with nothing: its last
                    // messages are looked at again, also when it is another distance now (review of #277, b7)
                    if (!until || std::max(*until, behind) - std::min(*until, behind) > kSameMoment) {
                        const auto &prints = count->second.prints;
                        for (size_t i = prints.size() > kCopiesAsked ? prints.size() - kCopiesAsked : 0; i < prints.size(); ++i) {
                            if (!other.has(prints[i], count->second.round(prints[i].place)) && other.hasAnotherAt(prints[i], prints[i].time - behind)) {
                                path->second.differed = now;
                            }
                        }
                    }
                } else if (count->second.behind && other.hasAnotherAt(print, now - *count->second.behind)) {
                    path->second.differed = now;        // two vehicles: before it is asked whether it is one
                }
            }
            one = path->second.oneStream(now, _config.silentAfter);
            // Whether this one is for those who want to be sure whose message it is, as far as it is known before _saysWho
            const bool sure = (path->second.peer == from || one) && !known->second->sameId()
                && !known->second->twoAddresses(now, _config.silentAfter);
            bool copy = heartbeat && one && from != path->second.peer;
            if (!heartbeat) {
                for (const auto &[peer, other] : path->second.counts) {
                    if (peer == from || !path->second.addresses.contains(peer)) {
                        continue;
                    }
                    if (const Count::Print *before = other.find(print, round)) {
                        // It has come from an address that messages do not go to, while it was not known that this is one
                        // vehicle: then only those have heard it who do not ask whose it is. The answer to what was sent
                        // must not be lost by that: the others get it now, and only they
                        if (before->certain || !sure) {
                            copy = true;
                        } else {
                            again = true;
                        }
                    }
                }
            }
            if (count != path->second.counts.end() && count->second.alive) {
                count->second.lastHeard = now;
                count->second.sequence.add(message.seq);
                count->second.heard(message, now, sure);
            }
            if (copy) {
                return;
            }
            if ((path->second.peer == from || one) && _saysWho(*known->second, message, link.id)) {
                return;
            }
            path = known->second->paths.find(link.id);      // who was told that there are two may have removed the link
        }
        certain = path != known->second->paths.end() && (path->second.peer == from || one) && !known->second->sameId()
            && !known->second->twoAddresses(_now(), _config.silentAfter);
        if (known->second->vehicle.link != link.id) {
            return;                             // the same comes on the other link
        }
        if (again && !certain) {
            return;                             // nobody is left who has not heard it
        }
    }
    _deliver(message, link.id, certain, again);
}

void Engine::_heartbeatOf(Link &link, const mavlink_message_t &message, Transport::Peer from)
{
    if (message.sysid == _config.systemId) {
        if (!link.sameIdReported) {
            link.sameIdReported = true;
            _events.push_back({Event::Kind::SameIdOnLink, link.id, message.sysid, {}});
        }
        return;
    }
    mavlink_heartbeat_t values;
    mavlink_msg_heartbeat_decode(&message, &values);
    if (message.compid != MAV_COMP_ID_AUTOPILOT1 || values.autopilot == MAV_AUTOPILOT_INVALID || values.type == MAV_TYPE_GCS) {
        return;
    }
    auto &known = _vehicles[message.sysid];
    const bool first = !known;
    if (first) {
        known = std::make_unique<Known>(_config.askOnlyWay);
        known->vehicle.systemId = message.sysid;
        known->vehicle.componentId = message.compid;
    }
    Vehicle &vehicle = known->vehicle;
    Path &path = known->paths[link.id];
    known->ways.add(link.id);
    // Before the event of a new vehicle: its handler may send to it
    const Time now = _now();
    const Transport::Peer peer = path.peer;
    // Only then somebody else may be there. Not after each lost heartbeat: who does not hear us cannot say the number again
    const bool back = std::exchange(path.closed, false) || now - path.lastHeartbeat >= _config.silentAfter;
    bool before = known->sameId();
    (void) path.settle(now, _config.silentAfter, known->hearsOneBut(link.id, now, _config.silentAfter));
    _sameId(*known, before, link.id);
    before = known->sameId();
    (void) path.heartbeatFrom(from, now, _config.silentAfter);
    path.alive = true;
    if (back || path.peer != peer) {
        known->ways.forget(link.id);
    }
    // Of two vehicles the other one does not take the place of the one that was used
    if (first || (vehicle.lost && (!known->ways.two() || vehicle.link == link.id))) {
        vehicle.link = link.id;
        vehicle.lost = false;
        _events.push_back({first ? Event::Kind::VehicleFound : Event::Kind::VehicleBack, link.id, message.sysid, {}});
    }
    _sameId(*known, before, link.id);
    // A slower link must not bring back an old mode, and a second vehicle with this id not its own
    if (vehicle.link == link.id && path.peer == from) {
        vehicle.autopilot = values.autopilot;
        vehicle.type = values.type;
        vehicle.baseMode = values.base_mode;
        vehicle.customMode = values.custom_mode;
        vehicle.status = values.system_status;
    }
}

void Engine::_deliver(const mavlink_message_t &message, LinkId link, bool certain, bool onlyCertain)
{
    // A listener may add and remove listeners, itself too
    for (auto it = _listeners.begin(); it != _listeners.end();) {
        const int id = it->first;
        const std::shared_ptr<const Entry> entry = it->second;
        const Filter &filter = entry->first;
        if ((filter.certain ? certain : !onlyCertain) && (!filter.systemId || *filter.systemId == message.sysid)
            && (!filter.componentId || *filter.componentId == message.compid)
            && (!filter.messageId || *filter.messageId == message.msgid)) {
            entry->second(message, link);
        }
        it = _listeners.upper_bound(id);
    }
}

void Engine::_breakPaths(LinkId link)
{
    for (const auto &[systemId, known] : _vehicles) {
        const auto path = known->paths.find(link);
        if (path != known->paths.end()) {
            path->second.breaks();
            path->second.closed = true;
            _judge(*known);
        }
    }
}

void Engine::_judge(Known &known)
{
    Vehicle &vehicle = known.vehicle;
    if (const std::string number = known.ways.number(vehicle.link); !number.empty() || known.ways.answered(vehicle.link)) {
        known.number = number;
    }
    known.held.reset();
    if (vehicle.lost) {
        return;
    }
    const Time now = _now();
    const auto current = known.paths.find(vehicle.link);
    if (current != known.paths.end() && current->second.alive) {
        // Once it is deaf only an answer ends that. That nobody is asked is none: the other way may be silent or gone (#240)
        const bool hears = vehicle.deaf ? known.ways.works(vehicle.link, now) : !known.ways.deaf(vehicle.link, now);
        // Its heartbeat still comes, but nothing gets there. Only to a way that is known to lead to the vehicle that messages went
        // to: here the choice is not between that one and none. Who is on the deaf one now may not be known any more (#232)
        const auto whole = [&](const auto &entry) { return entry.first != vehicle.link && entry.second.alive && known.ways.works(entry.first, now); };
        const auto better = std::find_if(known.paths.begin(), known.paths.end(), [&](const auto &entry) {
            return whole(entry) && !known.ways.two() && (!hears || known.ways.worse(vehicle.link, entry.first, now))
                && ((!known.number.empty() && known.ways.number(entry.first) == known.number) || known.ways.same(vehicle.link, entry.first));
        });
        if (hears && better == known.paths.end()) {
            vehicle.deaf = false;
            return;
        }
        if (better == known.paths.end()) {
            // When there are two nothing is sent at all, and that is said already
            // When nothing comes any more it is not deaf but lost, and that is said a moment later
            const bool other = std::any_of(known.paths.begin(), known.paths.end(), whole);
            if (!vehicle.deaf && !known.ways.two() && (other || (_config.askOnlyWay && now - current->second.lastHeartbeat < kHeardLately))) {
                vehicle.deaf = true;
                _events.push_back({Event::Kind::VehicleDeaf, vehicle.link, vehicle.systemId,
                    other ? "the vehicle does not hear us, and another one may be on the other link" : "the vehicle does not hear us"});
            }
        } else if (known.changed && now - *known.changed < kStaysAfterChange) {
            // Not yet: see kStaysAfterChange. Nothing else changes either, so that it is said once and not again and again
            if (!hears) {
                known.held = better->first;
            }
        } else {
            vehicle.deaf = false;
            vehicle.link = better->first;
            known.changed = now;
            _events.push_back({Event::Kind::LinkChanged, vehicle.link, vehicle.systemId, hears ? "too much gets lost on the other link" : "the vehicle does not hear us on the other link"});
        }
        return;
    }
    const auto best = std::max_element(known.paths.begin(), known.paths.end(), [&](const auto &a, const auto &b) {
        const auto rank = [&](const auto &entry) { return std::tuple(entry.second.alive, known.ways.works(entry.first, now), entry.second.lastHeartbeat); };
        return rank(a) < rank(b);
    });
    vehicle.deaf = false;
    if (best != known.paths.end() && best->second.alive && !known.ways.two()) {
        vehicle.link = best->first;
        known.changed = now;
        _events.push_back({Event::Kind::LinkChanged, vehicle.link, vehicle.systemId, "the vehicle is not heard on the other link"});
    } else {
        vehicle.lost = true;
        _events.push_back({Event::Kind::VehicleLost, vehicle.link, vehicle.systemId, {}});
    }
}

void Engine::_askWho(uint8_t systemId, Known &known, bool again)
{
    std::vector<LinkId> open;
    for (const auto &[id, path] : known.paths) {
        // Of two addresses nobody knows which one would answer
        if (path.alive && path.inUse(_now(), _config.silentAfter) >= 1 && !path.inDoubt(_now(), _config.silentAfter)) {
            open.push_back(id);
        }
    }
    const std::vector<Ways::Question> questions = again ? known.ways.askAgain(_now(), open)
        : known.ways.ask(_now(), open, known.vehicle.deaf ? std::optional(known.vehicle.link) : std::nullopt);
    for (const Ways::Question &question : questions) {
        const auto link = _links.find(question.way);
        if (link == _links.end()) {
            continue;
        }
        const Transport::Peer peer = known.paths.at(question.way).peer;
        if (question.number) {
            (void) _sendTo(*link->second, peer, requestMessage(systemId, MAVLINK_MSG_ID_AUTOPILOT_VERSION));
        }
        if (question.clock) {
            mavlink_timesync_t values{};
            values.ts1 = *question.clock;
            values.target_system = systemId;
            values.target_component = MAV_COMP_ID_AUTOPILOT1;
            mavlink_message_t message{};
            (void) mavlink_msg_timesync_encode(0, 0, &message, &values);
            (void) _sendTo(*link->second, peer, message);
        }
    }
}

bool Engine::_saysWho(Known &known, const mavlink_message_t &message, LinkId link)
{
    const Scope scope(*this);
    const bool before = known.sameId();
    bool ours = false;
    if (message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION) {
        known.ways.saysNumber(link, uidOf(message));
    } else if (message.msgid == MAVLINK_MSG_ID_TIMESYNC) {
        ours = known.ways.saysTime(link, mavlink_msg_timesync_get_ts1(&message), mavlink_msg_timesync_get_tc1(&message), _now());
    }
    _sameId(known, before, link);
    return ours;
}

void Engine::_sameId(Known &known, bool before, LinkId link)
{
    if (known.sameId() != before) {
        _events.push_back({before ? Event::Kind::SameIdEnded : Event::Kind::SameIdOnLink, link, known.vehicle.systemId, {}});
    }
}

void Engine::_report()
{
    if (_changing > 0 || _reporting) {
        return;
    }
    _reporting = true;
    while (!_events.empty()) {
        const Event event = std::move(_events.front());
        _events.pop_front();
        if (const auto handler = _onEvent) {
            handler(event);
        }
    }
    _reporting = false;
}

bool Engine::useLink(uint8_t systemId, LinkId link)
{
    const auto found = _vehicles.find(systemId);
    if (found == _vehicles.end()) {
        return false;
    }
    Known &known = *found->second;
    const auto path = known.paths.find(link);
    if (known.vehicle.lost || known.sameId() || path == known.paths.end() || !path->second.alive) {
        return false;
    }
    if (known.vehicle.link == link) {
        return true;
    }
    const Scope scope(*this);
    known.vehicle.link = link;
    known.vehicle.deaf = false;                 // of this one it is not known yet
    known.held.reset();
    known.changed = _now();
    _events.push_back({Event::Kind::LinkChanged, link, systemId, "it was chosen by hand"});
    return true;
}

std::vector<Engine::Vehicle> Engine::vehicles() const
{
    std::vector<Vehicle> all;
    for (const auto &[systemId, known] : _vehicles) {
        all.push_back(*vehicle(systemId));
    }
    return all;
}

std::optional<Engine::Vehicle> Engine::vehicle(uint8_t systemId) const
{
    const auto known = _vehicles.find(systemId);
    if (known == _vehicles.end()) {
        return {};
    }
    Vehicle vehicle = known->second->vehicle;
    vehicle.sameId = known->second->sameId();
    vehicle.twoAddresses = vehicle.sameId || known->second->twoAddresses(_now(), _config.silentAfter);
    for (const auto &[link, path] : known->second->paths) {
        for (const auto &[peer, count] : path.counts) {
            const bool current = link == vehicle.link && peer == path.peer;
            vehicle.ways.push_back({link, peer, current, !count.alive, count.sequence.received(), count.sequence.lost(), count.lossPercent(),
                peer == path.peer ? known->second->ways.answered(link) : std::nullopt});
            if (current) {
                vehicle.messagesReceived = vehicle.ways.back().messagesReceived;
                vehicle.messagesLost = vehicle.ways.back().messagesLost;
                vehicle.lossPercent = vehicle.ways.back().lossPercent;
            }
        }
    }
    return vehicle;
}

int Engine::listen(Filter filter, Listener listener)
{
    const int id = ++_lastId;
    _listeners.emplace(id, std::make_shared<const Entry>(filter, std::move(listener)));
    return id;
}

void Engine::unlisten(int id)
{
    _listeners.erase(id);
}

} // namespace dh
