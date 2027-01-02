#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "Engine.h"
#include "ParamValue.h"
#include "RoundTrip.h"

namespace dh {

struct Request;

/// The parameters of the autopilots, read over the link of an Engine. Like the engine it knows no clock and no thread:
/// tick() some times a second, after the one of the engine.
///
/// A list is complete when there are as many different names as the vehicle says it has. That every index has come is not
/// enough: when a parameter is switched on that lies before the place that the list has reached, the ones after it get other
/// indexes, and asking for the missing indexes brings only parameters that are there already.
class Params
{
public:
    using Time = Engine::Time;

    struct Config
    {
        std::chrono::milliseconds listAgainAfter{3000};     ///< without any parameter
        int mostListsUnanswered = 4;
        std::chrono::milliseconds quietAfter{1000};         ///< without a new parameter the list has ended
        int mostListsMore = 3;                              ///< PX4: so often the same list comes again when more than a fifth of it is missing
        std::chrono::milliseconds readAgainAfter{1500};
        int mostReads = 5;                                  ///< of one parameter
        std::chrono::milliseconds soonestAgain{300};        ///< a PX4 is asked for a missing one again, however fast it answers
        size_t mostOutstanding = 10;                        ///< ArduPilot keeps 20 requests of all ground stations and drops the others
        int mostRounds = 3;                                 ///< whole lists of one load(): the parameters change meanwhile, or two vehicles have the id
        size_t mostParams = 10000;                          ///< names; ArduCopter has 1400. More are no parameters
        std::chrono::milliseconds pausedAtMost{30000};      ///< while two vehicles have the id
        std::chrono::milliseconds bootAtMost{10000};        ///< a list waits for the vehicle to start. Longer: something is wrong, perhaps a parameter
        int mostWrites = 5;                                 ///< of one parameter
        int mostWriteReads = 5;                             ///< before a write (Change::shown, or one that is not in the list), and again after one that got no answer
        std::chrono::milliseconds lateAnswers{5000};        ///< after a write an old value may still be on its way
        std::chrono::milliseconds heartbeatAtMost{3000};    ///< an older one does not say whether it is armed now
    };

    /// The same as the text of a Why, for a program that says it in another language
    enum class Reason {
        None,
        // Who it is
        NoVehicle, Lost, TwoAddresses, AnotherVehicle,
        NotIdentified,          ///< it was lost, and it is not known whether this is the same one
        // It does not get through
        NoAnswer, LinkRefuses,
        CutOften,               ///< the link, and so the list is not finished
        // The list may be old
        WasLost, Started,
        Starting,               ///< the vehicle, still
        OtherCount,             ///< the vehicle has more or fewer parameters now
        Cut,                    ///< while the list was read
        WriteUnknown,           ///< nobody knows whether something has been written
        OtherHash,
        // It is not whole
        KeepsChanging, Interrupted, TooManyNames, UnknownType, UnknownEncoding, SomeMissing,
        NotInStore,             ///< From::CacheOnly
        NotProven,              ///< PX4, a Complete list: its last hash did not come
        // It is not written, or not read
        NotRead, BeingRead, NoSuchParameter, WrongName, Twice, CannotHold, Armed,
        MayBeArmed,             ///< the last heartbeat is old
        OtherThanShown,         ///< Change::shown
        StartUnknown,           ///< the vehicle does not say whether it has started since the list was read
        NotAllowed, NoComponent, CannotRead, OutOfRange, ReadOnly, WrongType,       ///< says the vehicle
        OldValue, OtherValue,   ///< after the write
        BeingWritten, NothingToCheck,       ///< checkBeforeArm()
    };
    /// The text, in English, with its Reason. There is none without the other
    struct Why : std::string
    {
        Reason reason = Reason::None;
        Why() = default;
        Why(Reason why, std::string text) : std::string(std::move(text)), reason(why) {}
        /// The same Reason, and more text after or before it
        Why then(const std::string &more) const { return {reason, *this + more}; }
        Why behind(const std::string &before) const { return {reason, before + *this}; }
    };

    enum class State {
        None,           ///< never asked for
        Loading,
        Complete,
        Incomplete,     ///< It has ended without all of them: Status::why. A whole list() from before stays, with the values
                        ///< that have come: of two times, so nothing is written, and checkBeforeArm() does not trust it
        Outdated,       ///< It was complete, but something may be wrong now: Status::why. The vehicle was lost or heard at two addresses,
                        ///< has started since, says that it has another number of parameters, the list was cut while it was read, or nobody
                        ///< knows whether the vehicle has taken something that was written. Nothing is written
    };

    struct Param
    {
        uint8_t type = 0;       ///< MAV_PARAM_TYPE
        ParamValue value;
    };
    using List = std::map<std::string, Param>;

    struct Status
    {
        State state = State::None;
        bool whole = false;                 ///< list() has all parameters, perhaps from before: `state` says whether they are right.
                                            ///< Otherwise it is a part, or empty while the first one is read
        size_t known = 0;                   ///< different names, of the list that is being read; otherwise of list()
        uint16_t count = 0;                 ///< how many the vehicle says it has
        std::vector<uint16_t> missing;      ///< indexes
        std::set<std::string> old;          ///< Incomplete and `whole`: those that have not come this time. list() has what they were before
        Why why;                    ///< Incomplete, Outdated. Also Complete, as a warning: read while the vehicle was still starting,
                                            ///< or the last hash of PX4 did not come. Also
                                            ///< Loading: what it waits for, or that the link is cut too often to finish the list
        std::optional<uint32_t> hash;       ///< PX4: of the names and values, but not of those that it calls volatile. Incomplete: from before
        int lists = 0;                      ///< requests sent since load()
        int reads = 0;
        bool fromCache = false;             ///< Complete: only those that the hash of PX4 does not cover were read
    };

    struct ReadResult
    {
        std::optional<Param> param;
        Why why;                    ///< when there is none
    };

    struct Change
    {
        std::string name;
        std::variant<int64_t, float> value;
        std::optional<std::variant<int64_t, float>> shown{};    ///< the value that whoever changes it has seen: see write()
    };

    struct Written
    {
        enum class How {
            Written,        ///< the vehicle has confirmed exactly this value
            OldValue,       ///< sent, and the vehicle still has the one from before
            OtherValue,     ///< sent, and the vehicle has neither
            Refused,        ///< by the vehicle
            Unknown,        ///< sent, and then the vehicle did not answer any more: it may have either
            NotSent,        ///< Never. With a `why` when it is because of this one
        };
        std::string name;
        How how = How::NotSent;
        Why why;
        bool unlisted = false;      ///< PX4: it is not in list(), and has answered for it by its name. False when nothing could be sent
    };
    using WriteResult = std::vector<Written>;       ///< in the order of the changes

    explicit Params(Engine &engine, std::function<Time()> now = Engine::Clock::now);
    Params(Engine &engine, Config config, std::function<Time()> now);
    ~Params();
    Params(const Params &) = delete;
    Params &operator=(const Params &) = delete;

    /// How long an answer takes is measured while something is read, and nothing is asked for again before that is over.
    /// Without it Config::readAgainAfter holds, however slow the link is. It has to live longer than this one
    void measureWith(RoundTrip &roundTrip);

    /// Reads all of them again. What was known before stays in list() until this has ended. When the vehicle gets lost it is
    /// Incomplete, and goes on by itself when it is back: with the missing ones, or from the beginning when it has rebooted or
    /// may be another one
    ///
    /// From::Cache: PX4 only, and only when it says before and after that it has the same as in the store. Those that its hash
    /// does not cover are read all the same. When anything speaks against it the whole list is read
    ///
    /// From::CacheOnly: the same, but the whole list is never read: then it is Incomplete, with nothing from the store. For a
    /// vehicle that is armed when somebody connects to it
    enum class From { Vehicle, Cache, CacheOnly };
    void load(uint8_t systemId, From from = From::Vehicle);
    /// When another vehicle has come with this id, that one is read by itself: Outdated, and then Loading. So is the same one when it
    /// comes back, has started, has another number of parameters, does not say whether it has taken something, or when the list was
    /// cut, but not before it is disarmed and nothing is written. Of a PX4 that was only lost, and has the same hash and as many
    /// as list(), only those are read that the hash does not cover.
    /// When it is armed meanwhile that stops, and begins anew when it is disarmed. What load() was called for goes on,
    /// unless another vehicle comes meanwhile: that one is read by itself, and so not while it is armed
    Status status(uint8_t systemId) const;
    /// Of the last load() that has ended and brought any, with every later value of them
    List list(uint8_t systemId) const;

    /// The one of list(), without a copy of all of them
    std::optional<Param> param(uint8_t systemId, const std::string &name) const;

    /// Status::state or Status::why is another one. Every one is said, also one that has lasted for a single tick. Called from tick()
    struct StateChange
    {
        uint8_t systemId = 0;
        State state = State::None;
        Why why;
    };
    void onState(std::function<void(const StateChange &)> handler) { _onState = std::move(handler); }

    /// Asks the vehicle now. `done` is called once, from tick()
    void read(uint8_t systemId, const std::string &name, std::function<void(const ReadResult &)> done);

    /// Only when all parameters are known (Complete). One after the other, and no further after the first that is not written. When one of them cannot be right (no such
    /// parameter, no number that it can hold) none is sent. Nothing is written without this call, and never again after the
    /// vehicle was lost. `done` is called once, from tick()
    ///
    /// With Change::shown it is written only when the vehicle has that value. A single one can then be written also to a list that
    /// may be old, when it is the same vehicle and it has not started since: an Outdated one in flight, and an Incomplete one that
    /// is `whole`. It is first read by its name, and list() has what came. The state stays as it is
    ///
    /// When::OnlyDisarmed: nothing is sent, and nothing again, once the vehicle says that it is armed or its last heartbeat is old. One that was already sent
    /// is then only read
    ///
    /// A PX4 leaves the parameters that no module has used yet out of its list, but it has them. One that is not in list() is asked for by its name before
    /// anything is sent, and written only as with When::OnlyDisarmed. Without an answer nothing is sent. Written::unlisted says that it
    /// was so; list() stays without it. Any other vehicle has no such parameter
    enum class When { Always, OnlyDisarmed };
    void write(uint8_t systemId, std::vector<Change> changes, std::function<void(const WriteResult &)> done, When when = When::Always);

    /// A value in list() is another one now, and no write() has said so: another ground station or the vehicle itself has
    /// changed it, or it had taken something of which write() could not know. Called from tick(). Not while a list is read: all of it may be new then.
    /// But when checkBeforeArm() has it read, then after it
    struct Changed
    {
        uint8_t systemId = 0;
        std::string name;
        Param before;
        Param now;
    };
    void onChanged(std::function<void(const Changed &)> handler) { _onChanged = std::move(handler); }

    /// Has the vehicle what list() says? ArduPilot says nothing when it has no room for the message of a changed value. So those
    /// that decide what happens when something goes wrong in flight are asked for by their names; PX4 has a hash of (nearly) all
    /// of them, and when it is another one the whole list is read. What is wrong in list() is put right, and onChanged() says so.
    /// While a vehicle is lost somebody else may change it, and then its list is read again: the first check after that, which is ok,
    /// says what is another one than before the loss, also when list() has it already. Not for another vehicle or firmware
    ///
    /// Only with ok, and with confirm only after somebody has agreed to `changed`, is there nothing against arming
    struct ArmCheck
    {
        struct Difference
        {
            std::string name;
            std::optional<Param> before;    ///< in list() when the check began, or before the vehicle was lost. Empty: it was not there
            std::optional<Param> now;       ///< Empty: it is there no more
            bool confirm = false;           ///< somebody has to agree to this one. The others are only said
        };
        bool ok = false;                        ///< the vehicle has answered for all of them
        Why why;                        ///< when it is not ok
        bool confirm = false;                   ///< a value is another one (not only how many flights a PX4 has counted) or is there no more, or an important one is new
        std::vector<Difference> changed;
        std::vector<std::string> notChecked;    ///< names, _HASH_CHECK for a PX4. Empty also when nothing could be asked: `why`
        std::vector<std::string> absent;        ///< ArduPilot: this vehicle has no such parameter (no battery monitor, no fence)
    };
    /// Only when all parameters are known (Complete) and nothing is written. Nothing is written by it. `done` is called once,
    /// from tick()
    void checkBeforeArm(uint8_t systemId, std::function<void(const ArmCheck &)> done);

    /// Where the parameters of a PX4 are kept (ParamCache.h), whichever way they were asked for. The key is good as the name of a
    /// file. Called from tick(). Without it nothing is kept
    struct Store
    {
        std::function<std::optional<std::string>(const std::string &key)> read;
        std::function<void(const std::string &key, const std::string &text)> write;
    };
    void useStore(Store store) { _store = std::move(store); }

    void tick();

private:
    struct Table;

    Table &_table(uint8_t systemId);
    void _load(uint8_t systemId, From from, Why byItself);
    bool _send(Request &request, const mavlink_message_t &message);
    ParamEncoding _encoding(uint8_t systemId) const;
    void _received(const mavlink_message_t &message);
    void _receivedVersion(const mavlink_message_t &message);
    void _measure(uint8_t systemId, const Table &table);
    Config _for(uint8_t systemId) const;
    void _tickIdentity(uint8_t systemId, Table &table);
    void _tickLoad(uint8_t systemId, Table &table);
    /// The steps before the check that a list from the store needs. False: the whole one has to be read
    bool _tickStored(uint8_t systemId, Table &table);
    void _tickStore(Table &table);
    void _tickReads(uint8_t systemId, Table &table);
    void _tickWrites(uint8_t systemId, Table &table);
    void _tickSettled(uint8_t systemId, Table &table);
    void _tickCheck(uint8_t systemId, Table &table);
    Why _begin(uint8_t systemId, Table &table);
    bool _mayReadFirst(uint8_t systemId, const Table &table, const std::vector<Change> &changes) const;
    bool _readFirst(uint8_t systemId, Table &table);
    bool _readUnlisted(uint8_t systemId, Table &table);
    Why _mayBeArmed(uint8_t systemId) const;        ///< or empty: it is surely disarmed

    Engine &_engine;
    const Config _config;
    RoundTrip *_roundTrip = nullptr;
    std::set<uint8_t> _measured;                ///< vehicles of which it is told that something is going on
    const std::function<Time()> _now;
    std::vector<int> _listeners;
    std::function<void(const Changed &)> _onChanged;
    std::function<void(const StateChange &)> _onState;
    Store _store;
    std::map<uint8_t, std::unique_ptr<Table>> _tables;
    std::map<uint8_t, Time> _heartbeats;        ///< when the last one came
    std::map<uint8_t, std::pair<uint8_t, uint64_t>> _capabilities;      ///< AUTOPILOT_VERSION, and of which MAV_AUTOPILOT
};

} // namespace dh
