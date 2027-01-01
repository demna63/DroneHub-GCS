#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Engine.h"
#include "MissionItem.h"
#include "MissionMarks.h"
#include "Request.h"
#include "RoundTrip.h"

namespace dh {

/// The plans in the vehicles: mission, geofence and rally points, read and uploaded over the link of an Engine. Like the engine
/// it knows no clock and no thread: tick() some times a second, after the ones of the engine and of the round trip.
///
/// The items are asked for one by one: PX4 answers only the number that is next, and the one before it again; at any other it
/// breaks the transfer off. For the same reason there is only one transfer at a time with a vehicle.
///
/// Nothing is written without upload() or clear(), and never again after it was broken off: then it is only read, to say what is
/// there. "Uploaded" is said when the vehicle has the plan, and not when it has answered ACCEPTED: PX4 proves it with the
/// opaque_id, any other has to be read back.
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

        int mostCounts = 7;                                 ///< MISSION_COUNT, until the first item is asked for
        int mostSent = 10, mostSentPx4 = 21;                ///< of one item
        std::chrono::milliseconds silentAfter{10000};       ///< no more questions for items, and the round trip more: it has ended
        std::chrono::milliseconds lateFor{10000};           ///< so long, and the round trip more, questions are answered after the end
        std::chrono::milliseconds fenceSettles{1000};       ///< ArduPilot may erase a fence that it has accepted, some 0.1 s later
        std::chrono::milliseconds heartbeatAtMost{3000};    ///< an older one does not say whether it is armed now
        std::chrono::milliseconds checkedFor{30000};        ///< so long checkBeforeArm() counts
        std::chrono::milliseconds armReadFor{30000};        ///< so long what readBeforeArm() has read is only counted
        std::chrono::milliseconds againQuestion{1000};      ///< a question for its number, for a parameter or for a message
        int mostQuestions = 5;
    };

    enum class State {
        None,           ///< never asked for
        Loading,
        Complete,
        Incomplete,     ///< it has ended without all items: Status::why. plan() still has the one from before
        Outdated,       ///< It was complete, and the vehicle was lost since, or heard at two addresses: Status::why. plan() has the old one, and
                        ///< nothing when it is another vehicle. It is read again by itself, but not while it is armed
    };

    /// The same as a `why`, for a program that says it in another language
    struct Cause
    {
        enum class Reason {
            None,
            // Who it is
            NeverHeard,
            Lost,
            TwoAddresses,       ///< there may be two vehicles with this id
            AnotherVehicle,     ///< with the same id has come
            NotIdentified,      ///< it was lost, and has not said its number since
            // It does not get through
            NoAnswer,           ///< `item`: to this one
            LinkRefuses,        ///< nothing could be sent
            StoppedAsking,      ///< for items, at `item`
            AsksAgain,          ///< for `item`, too often
            BeginsAgain,        ///< too often: it is broken off all the time, or the plan changes all the time
            // The vehicle does not want to
            Refused,            ///< `result`, and `item` when it is about one
            Cancelled,          ///< at `item`
            BreaksOff,          ///< at `item`, again
            OnlyRounded,        ///< it sends `item` only as a MISSION_ITEM
            // It may not be sent
            Armed,
            MayBeArmed,         ///< the last heartbeat is too old
            WrongPlan,          ///< something in it is wrong: at `item` of this part, or, without one, in another part
            NotWrittenDown,     ///< the mark store does not take it
            AnotherUpload,      ///< is going on
            // It is there, but
            AnotherPlan,        ///< not the one that was sent
            Untrusted,          ///< it is not known whether the whole plan is there
            Gone,               ///< it was uploaded from here, and there is nothing any more
            Unverified,         ///< it was not uploaded from here, or somebody has changed it
        };
        Reason reason = Reason::None;
        std::optional<int> item;            ///< as the user counts; 0: the home position
        std::optional<uint8_t> result;      ///< MAV_MISSION_RESULT
        bool operator==(const Cause &) const = default;
    };

    struct Status
    {
        State state = State::None;
        std::string why;                    ///< Incomplete, Outdated
        Cause cause;
        int count = 0;                      ///< how many the vehicle says it has, without the home position
        std::optional<uint32_t> id;         ///< PX4: opaque_id
        int lists = 0;                      ///< requests sent since load()
        int reads = 0;
        double progress = 0;                ///< 0 to 1, of the last transfer of this part, and 1 only when it is Complete. It never goes back, also
                                            ///< when the transfer begins again. Of an upload the reading afterwards is the second half
    };

    /// How the reading of one part has ended
    struct Loaded
    {
        Part part = Part::Mission;
        Status status;
    };
    using LoadDone = std::function<void(const std::vector<Loaded> &)>;

    struct Warning
    {
        enum class Kind {
            ForeignItems,       ///< a part holds commands that do not belong there. PX4 takes them, and leaves them out without a word
            SlowLink,           ///< a round trip takes so long that transfers may fail
            Changed,            ///< the vehicle has changed values of what was uploaded. Until it is armed
            ChangesUnknown,     ///< it is uploaded, but whether the vehicle has changed something is not known
            Untrusted,          ///< a part is neither the old one nor the new one, or it is not known what is there
            Unverified,         ///< a part that was not uploaded from here, or that somebody has changed
            Gone,               ///< a part that was uploaded from here is not there any more. Until it is uploaded again, or confirmGone()
            RecheckFailed,      ///< ArduPilot: it was not read again before it was armed. Until checkBeforeArm() succeeds
            StartsInTheMiddle,  ///< ArduPilot: a new mission goes on at the number of the old one
        };
        Kind kind;
        std::optional<Part> part;
        std::string text;
    };

    /// What became of one part
    struct Uploaded
    {
        enum class How {
            Uploaded,
            Changed,            ///< uploaded, but the vehicle has changed some values
            Refused,            ///< by the vehicle
            Failed,
            Unknown,            ///< it was broken off, or it cannot be read
            NotSent,            ///< nothing was sent of this part
        };
        enum class Has { New, Old, Mixed, Empty, Unknown };
        Part part = Part::Mission;
        How how = How::NotSent;
        Has has = Has::Unknown;             ///< what is in the vehicle now
        std::optional<int> item;            ///< the one that was refused, as the user counts
        std::string why;                    ///< empty when it is uploaded
        Cause cause;
        std::vector<MissionDifference> changed;

        bool uploaded() const { return how == How::Uploaded || how == How::Changed; }
    };
    using UploadDone = std::function<void(const std::vector<Uploaded> &)>;

    struct Checked
    {
        bool ok = false;
        std::string why;
        std::vector<std::pair<Part, Cause>> causes = {}; ///< of each part that is not good
    };
    using CheckDone = std::function<void(const Checked &)>;

    /// What the vehicle says about how many items a part has
    struct Counted
    {
        Part part = Part::Mission;
        std::optional<int> count;           ///< as the vehicle counts: of ArduPilot the mission with the home position. None: `why`, or it gave way
        std::optional<uint32_t> id;         ///< PX4: opaque_id, when it says one
        bool gaveWay = false;               ///< something else was asked for with this vehicle, and that comes first. Nothing is known then
        std::string why;                    ///< when there is no count and it did not give way
        Cause cause;
    };
    using CountDone = std::function<void(const Counted &)>;

    struct Current
    {
        int item = 0;                       ///< as the user counts; 0: not begun
        std::optional<int> total;
    };

    Missions(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now = Engine::Clock::now, MissionMarkStore *store = nullptr);
    Missions(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now, MissionMarkStore *store = nullptr);
    ~Missions();
    Missions(const Missions &) = delete;
    Missions &operator=(const Missions &) = delete;

    /// Reads all three parts, one after the other. One that fails does not stop the next. While something else is going on with
    /// this vehicle it waits for the end of that
    void load(uint8_t systemId);
    /// Only these, and nothing is asked about the others. It begins after everything that is going on, also after another load().
    /// `done` is called once, from tick(), with each of them
    void load(uint8_t systemId, std::vector<Part> parts, LoadDone done);
    Status status(uint8_t systemId, Part part) const;
    /// As it was read from the vehicle: each part from the last time that it was Complete
    MissionPlan plan(uint8_t systemId) const;
    /// Of ArduPilot, which has it as item 0 of the mission
    std::optional<MissionItem> home(uint8_t systemId) const;
    /// They stay as long as their reason
    std::vector<Warning> warnings(uint8_t systemId) const;

    /// All three parts, as the user counts: what is empty is erased. One that fails does not stop the next. `home` is for ArduPilot, which
    /// has it as item 0. Nothing is sent when something in the plan is wrong, when the vehicle is armed or may be, or when it cannot
    /// be written down that an upload has begun. `done` is called once, from tick(), with every part
    void upload(uint8_t systemId, MissionPlan plan, const MissionItem &home, UploadDone done);
    /// Only these. The others stay in the vehicle as they are, and what `plan` has of them does not count
    void upload(uint8_t systemId, MissionPlan plan, const MissionItem &home, std::vector<Part> parts, UploadDone done);
    void clear(uint8_t systemId, std::vector<Part> parts, UploadDone done);

    /// How many items the vehicle has of this part, and nothing more: one question and one answer, no item is read. For who looks
    /// now and then whether a part is still there, on a link that has no room for the whole of it every time (#291). It changes
    /// neither status() nor plan() nor warnings(). It waits for what is going on. Whatever else is asked for with this vehicle
    /// while it waits or is on its way (load, upload, clear, checkBeforeArm) comes first: then it ends at once with `gaveWay`,
    /// and who wants to know asks again later. `done` is called once, from tick()
    void count(uint8_t systemId, Part part, CountDone done);

    /// To be called before the user arms: whether the plan in the vehicle is still the one that was confirmed. ArduPilot does not say when
    /// another station has changed it, so it is read again; PX4 says the ids all the time,
    /// and is read only when one is 0 (unknown, or there is nothing) or another one. It does not arm. `done`: from tick()
    void checkBeforeArm(uint8_t systemId, CheckDone done);

    /// The question whether to arm is shown to the user now. ArduPilot is read whole for it, so that the answer does not have to wait:
    /// the next checkBeforeArm() then only counts what this has read (#137). Once, and for `armReadFor`; any other reading, an
    /// upload or another number of items ends it. What another station changes between the question and the answer, with as
    /// many items, is not seen. PX4 says its ids, and nothing is read. One that is going on already is enough
    void readBeforeArm(uint8_t systemId);

    /// The user has read that this part is Gone, and that is right. Empty when it is done, otherwise why not
    std::string confirmGone(uint8_t systemId, Part part);

    /// Of the mission. ArduPilot is asked for it only after an upload or a check
    std::optional<Current> current(uint8_t systemId) const;

    /// `changed` is called from tick(), after the answers, at most once for each vehicle: status(), plan(), home(), warnings() or current() say
    /// something else than at the last tick(). The counters `lists` and `reads` do not count. There is only one; an empty one ends it.
    /// The first call for a vehicle tells what is there already
    void onChange(std::function<void(uint8_t systemId)> changed);

    void tick();

private:
    struct Table;
    struct Job;
    struct Shown;
    struct Why;
    /// Something that is wrong before arming, or nothing
    static void _finds(Checked &result, Part part, const Why &wrong);
    static Why _whyNotSure(const Engine::Vehicle &vehicle);
    static Why _whyNoAnswer(const Request &request, const std::string &before = {}, std::optional<int> item = {});

    Table &_table(uint8_t systemId);
    void _adds(uint8_t systemId, Table &table, Job job);
    void _countsGiveWay(uint8_t systemId, Table &table);
    void _acknowledges(uint8_t systemId, Part part);
    bool _wasReadForArm(const Table &table, Part part) const;
    void _isAsRead(Table &table, Part part);
    void _beginsJob(uint8_t systemId, Table &table);
    void _nextPart(uint8_t systemId, Table &table);
    void _upload(uint8_t systemId, Job job);
    void _startsPart(uint8_t systemId, Table &table);
    Why _mayNotSend(uint8_t systemId, const Table &table) const;
    void _askCount(uint8_t systemId, Table &table);
    bool _sendItem(uint8_t systemId, Part part, const MissionItems &items, int seq, std::vector<int> &times);
    void _tickSending(uint8_t systemId, Table &table);
    void _readsBack(uint8_t systemId, Table &table);
    void _breaksOff(uint8_t systemId, Table &table, const Why &why);
    Uploaded _judged(uint8_t systemId, Table &table, State state, const Why &why);

    std::string _save(Table &table);
    void _takesBack(Table &table, Part part, const MissionMark &before);
    void _sortsOut(uint8_t systemId, Table &table, Part part);
    static bool _untrusted(const Table &table, Part part);
    static bool _gone(const Table &table, Part part);
    static bool _unverified(const Table &table, Part part);
    static Why _doubtsAbout(const Table &table, Part part);
    void _receivedVersion(const mavlink_message_t &message, Table &table);
    void _receivedArmed(uint8_t systemId, Table &table, bool armed);
    void _asksCurrent(Table &table);
    void _tickVehicle(uint8_t systemId, Table &table);

    void _received(const mavlink_message_t &message);
    bool _receivedOther(const mavlink_message_t &message, Table &table);
    void _receivedRequest(const mavlink_message_t &message, Table &table);
    void _receivedVerdict(const mavlink_message_t &message, Table &table);
    void _tick(uint8_t systemId, Table &table);
    void _askList(uint8_t systemId, Table &table);
    void _askItem(uint8_t systemId, Table &table);
    void _complete(uint8_t systemId, Table &table);
    void _ends(uint8_t systemId, Table &table, State state, const Why &why);
    void _saysChanges();

    Engine &_engine;
    RoundTrip &_roundTrip;
    const Config _config;
    const std::function<Time()> _now;
    MissionMarkStore *const _store;
    std::vector<int> _listeners;
    std::map<uint8_t, std::unique_ptr<Table>> _tables;
    std::map<std::string, MissionMarks> _remembered;            ///< by Identity::uid, also what is on the disk
    std::vector<std::function<void()>> _calls;                  ///< for the next tick()
    std::function<void(uint8_t)> _changed;
};

} // namespace dh
