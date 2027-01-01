#include "Missions.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <iterator>
#include <tuple>
#include <utility>

#include "Identity.h"

namespace dh {

namespace {

const char *resultText(uint8_t result)
{
    switch (result) {
    case MAV_MISSION_ERROR: return "ERROR";
    case MAV_MISSION_UNSUPPORTED_FRAME: return "UNSUPPORTED_FRAME";
    case MAV_MISSION_UNSUPPORTED: return "UNSUPPORTED";
    case MAV_MISSION_NO_SPACE: return "NO_SPACE";
    case MAV_MISSION_INVALID: return "INVALID";
    case MAV_MISSION_INVALID_PARAM1: return "INVALID_PARAM1";
    case MAV_MISSION_INVALID_PARAM2: return "INVALID_PARAM2";
    case MAV_MISSION_INVALID_PARAM3: return "INVALID_PARAM3";
    case MAV_MISSION_INVALID_PARAM4: return "INVALID_PARAM4";
    case MAV_MISSION_INVALID_PARAM5_X: return "INVALID_PARAM5_X";
    case MAV_MISSION_INVALID_PARAM6_Y: return "INVALID_PARAM6_Y";
    case MAV_MISSION_INVALID_PARAM7: return "INVALID_PARAM7";
    case MAV_MISSION_INVALID_SEQUENCE: return "INVALID_SEQUENCE";
    case MAV_MISSION_DENIED: return "DENIED";
    case MAV_MISSION_OPERATION_CANCELLED: return "OPERATION_CANCELLED";
    default: return "another error";
    }
}

template <typename Values>
void toAutopilot(Values &values, uint8_t systemId, MissionPart part)
{
    values.target_system = systemId;
    values.target_component = MAV_COMP_ID_AUTOPILOT1;
    values.mission_type = uint8_t(part);
}

bool isArduPilot(uint8_t autopilot) { return autopilot == MAV_AUTOPILOT_ARDUPILOTMEGA; }

std::string text(float value)
{
    char buffer[32];
    (void) std::snprintf(buffer, sizeof(buffer), "%.7g", double(value));
    return buffer;
}
std::string text(const std::vector<MissionDifference> &changed)
{
    std::string all;
    for (const MissionDifference &one : changed) {
        all += (all.empty() ? "#" : ", #") + std::to_string(one.item) + " " + one.field + " " + text(one.sent) + " is now " + text(one.has);
    }
    return all;
}

std::deque<MissionPart> eachOnce(const std::vector<MissionPart> &parts)
{
    std::deque<MissionPart> once;
    for (const MissionPart part : parts) {
        if (std::find(once.begin(), once.end(), part) == once.end()) {
            once.push_back(part);
        }
    }
    return once;
}

} // namespace

using Reason = Missions::Cause::Reason;

/// For people and for programs
struct Missions::Why
{
    std::string text;
    Cause cause;
    bool empty() const { return text.empty(); }
};

/// Empty: whoever has this id now is the one that had it all the time
Missions::Why Missions::_whyNotSure(const Engine::Vehicle &vehicle)
{
    return vehicle.lost ? Why{"the vehicle was lost", {Reason::Lost, {}, {}}}
        : vehicle.sameId || vehicle.twoAddresses ? Why{"it is heard at two addresses: there may be two vehicles with this id", {Reason::TwoAddresses, {}, {}}}
        : Why();
}

Missions::Why Missions::_whyNoAnswer(const Request &request, const std::string &before, std::optional<int> item)
{
    return {before + request.reason(), {request.refused > 0 ? Reason::LinkRefuses : Reason::NoAnswer, item, {}}};
}

void Missions::_finds(Checked &result, Part part, const Why &wrong)
{
    if (!wrong.empty()) {
        result.why += (result.why.empty() ? "" : "; ") + wrong.text;
        result.causes.push_back({part, wrong.cause});
        result.ok = false;
    }
}

/// What a user can see of a vehicle, to find out whether it is something else than before
struct Missions::Shown
{
    struct One
    {
        State state = State::None;
        std::string why;
        Cause cause;
        int count = 0;
        std::optional<uint32_t> id;
        double progress = 0;
        int version = 0;                    ///< of the items
        bool operator==(const One &) const = default;
    };
    std::array<One, kMissionParts.size()> parts;
    std::vector<std::tuple<Warning::Kind, std::optional<Part>, std::string>> warnings;
    std::optional<std::pair<int, std::optional<int>>> current;
    bool operator==(const Shown &) const = default;
};

/// What is done with a vehicle, one after the other
struct Missions::Job
{
    enum class Kind { Load, Upload, Check, Count };
    Kind kind = Kind::Load;
    std::deque<Part> parts;                 ///< still to do; the first one is being done

    // Upload
    MissionPlan plan;                       ///< as the user counts
    MissionItem home;
    bool clears = false;                    ///< MISSION_COUNT 0, also without the home position
    std::vector<Uploaded> results;
    UploadDone uploaded;

    // Load
    bool whole = false;                     ///< load() of all parts: another one makes it begin again
    std::vector<Loaded> read;
    LoadDone loaded;
    bool forArm = false;                    ///< readBeforeArm()
    std::vector<std::pair<std::deque<Part>, LoadDone>> others;      ///< load() of parts that this job reads anyway

    // Check
    Checked result{true, {}};
    bool readAll = true;
    CheckDone checked;
    Time askedAt;
    std::optional<Time> oldest;             ///< reading that was not repeated

    // Count: only how many there are
    Counted count;
    CountDone counted;
};

struct Missions::Table
{
    /// Begin: the round trip is measured first. Count: is there room for so many items, until the first one is asked for. Send: they are asked for.
    /// Settle: it is read after a pause. List: how many items are there. Items: one by one. Again: it begins again after a pause
    enum class Phase { Idle, Begin, Count, Send, Settle, List, Items, Again };
    struct Read
    {
        Status status;
        MissionItems items;                 ///< as the user counts, from the last time that it was complete
        uint32_t print = 0;                 ///< missionId() of them
        int version = 0;                    ///< one more whenever they are set
        bool known = false;                 ///< it was complete once: that there are no items means that there are none
        bool forArm = false;                ///< the last reading of it was for readBeforeArm(), and no check has used it yet
        Time beganAt;                       ///< the last reading that was complete
        int vehicleCount = 0;               ///< then, as the vehicle counts: of ArduPilot the mission with the home position
    };
    /// A part that is uploaded
    struct Sending
    {
        MissionItems items;                 ///< as the vehicle counts
        uint32_t id = 0;                    ///< that PX4 will give it
        std::vector<int> times;             ///< how often each was sent
        int asked = -1;                     ///< the last one that it has asked for
        bool all = false;                   ///< the last one was sent
        Time since;                         ///< the last question
        std::optional<uint8_t> refusal;     ///< It counts when no question comes after it: it may be about something older
        Time refusedAt;
        bool accepted = false;
        bool confirmed = false;             ///< PX4: with the right id
        bool refused = false;
        std::optional<int> item;            ///< refused, as the user counts
        Why why;
        std::optional<uint32_t> old;        ///< the print of what was there
        MissionMark before;
    };
    /// A part that is uploaded: a late copy of MISSION_COUNT may open it again in the vehicle
    struct Late
    {
        MissionItems items;
        std::vector<int> times;
        Time until;
    };

    Read &of(Part part) { return parts[size_t(part)]; }
    const Read &of(Part part) const { return parts[size_t(part)]; }

    std::array<Read, kMissionParts.size()> parts;
    Shown shown;                            ///< at the last tick
    std::optional<MissionItem> home;

    MissionMarks marks;
    bool marksLoaded = false;               ///< for this number of the hardware
    Identity identity;                      ///< whose they are
    bool asksIdentity = false;
    bool rereads = false;                   ///< something was broken off, or is Outdated: what is there is read as soon as it can be
    std::array<std::optional<Late>, kMissionParts.size()> late;

    std::optional<Time> heartbeat;
    bool armed = false;
    std::optional<Time> checkedAt;

    bool wantsCurrent = false;              ///< ArduPilot: it is asked for MISSION_CURRENT and MIS_RESTART
    std::optional<mavlink_mission_current_t> current;
    Time currentAt;
    Request currentRequest;
    std::optional<float> restart;           ///< MIS_RESTART
    bool wantsRestart = false;
    Request restartRequest;

    // What is going on
    std::deque<Job> jobs;                   ///< the first one is being done
    Sending sending;
    Phase phase = Phase::Idle;
    Time since;                             ///< of the phase
    Time partBegan;
    std::chrono::milliseconds pause{0};     ///< of Again and Settle
    Request request;
    std::optional<uint8_t> refusal;         ///< MAV_MISSION_RESULT, instead of the number of items
    int count = 0;
    uint32_t id = 0;
    MissionItems fresh;                     ///< as the vehicle counts
    std::optional<Time> brokenOff;          ///< it has said so, but the item may come all the same: then that was about something older
    int brokenOffAt = -1;                   ///< the item at which it was broken off the last time
    int mostCame = 0;                       ///< items of this plan, in any of its readings: the vehicle does not refuse these
    bool maybeOff = false;                  ///< It has said so since the list was asked for, and then the item came: sent before that, or after it
    int restarts = 0;
    bool oldForm = false;                   ///< the item has come as a MISSION_ITEM

    Part part() const { return jobs.front().parts.front(); }
    /// Of the transfer that is going on. 1 is only for the end
    void gets(double progress)
    {
        double &has = of(part()).status.progress;
        has = std::max(has, std::min(progress, 0.999));
    }
    bool uploads() const { return !jobs.empty() && jobs.front().kind == Job::Kind::Upload; }
    MissionMark &mark(Part one) { return marks[size_t(one)]; }
    bool identityIsSettled(const Config &config, Time now) const
    {
        return !asksIdentity || identity.answered || (identity.request.tries >= config.mostQuestions && !identity.request.waits(now, config.againQuestion));
    }

    void enters(Phase next, Time now)
    {
        phase = next;
        since = now;
        request = {};
        refusal.reset();
        brokenOff.reset();
        oldForm = false;
    }
    void beginsAgain(Time now, std::chrono::milliseconds after)
    {
        ++restarts;
        maybeOff = false;
        enters(Phase::Again, now);
        pause = after;
    }
    /// What was with the plan before does not count
    void isAnotherPlan()
    {
        brokenOffAt = -1;
        mostCame = 0;
    }
    void beginsPart(Time now)
    {
        restarts = 0;
        partBegan = now;
        isAnotherPlan();
        maybeOff = false;
        enters(Phase::List, now);
    }
};

Missions::Missions(Engine &engine, RoundTrip &roundTrip, std::function<Time()> now, MissionMarkStore *store)
    : Missions(engine, roundTrip, Config(), std::move(now), store) {}

Missions::Missions(Engine &engine, RoundTrip &roundTrip, Config config, std::function<Time()> now, MissionMarkStore *store)
    : _engine(engine), _roundTrip(roundTrip), _config(config), _now(std::move(now)), _store(store)
{
    for (const uint32_t id : {uint32_t(MAVLINK_MSG_ID_MISSION_COUNT), uint32_t(MAVLINK_MSG_ID_MISSION_ITEM_INT), uint32_t(MAVLINK_MSG_ID_MISSION_ITEM),
                              uint32_t(MAVLINK_MSG_ID_MISSION_ACK), uint32_t(MAVLINK_MSG_ID_MISSION_REQUEST), uint32_t(MAVLINK_MSG_ID_MISSION_REQUEST_INT),
                              uint32_t(MAVLINK_MSG_ID_HEARTBEAT), uint32_t(MAVLINK_MSG_ID_AUTOPILOT_VERSION), uint32_t(MAVLINK_MSG_ID_MISSION_CURRENT),
                              uint32_t(MAVLINK_MSG_ID_PARAM_VALUE)}) {
        _listeners.push_back(_engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .messageId = id, .certain = true},
                                            [this](const mavlink_message_t &message, Engine::LinkId) { _received(message); }));
    }
}

Missions::~Missions()
{
    for (const int listener : _listeners) {
        _engine.unlisten(listener);
    }
}

Missions::Table &Missions::_table(uint8_t systemId)
{
    auto &table = _tables[systemId];
    if (!table) {
        table = std::make_unique<Table>();
        table->asksIdentity = _store != nullptr;
        const auto vehicle = _engine.vehicle(systemId);
        table->armed = vehicle && (vehicle->baseMode & MAV_MODE_FLAG_SAFETY_ARMED);
    }
    return *table;
}

void Missions::load(uint8_t systemId)
{
    Table &table = _table(systemId);
    _countsGiveWay(systemId, table);            // also to a reading that is going on already: _adds is not called for that one
    const std::deque<Part> all(kMissionParts.begin(), kMissionParts.end());
    const auto isLoad = [](const Job &job) { return job.whole; };
    const auto going = std::find_if(table.jobs.begin(), table.jobs.end(), isLoad);
    table.rereads = false;
    for (const Part part : all) {
        if (!table.uploads()) {
            table.of(part).status = {};
        }
        table.of(part).status.state = State::Loading;
    }
    if (going == table.jobs.end()) {
        Job job;
        job.parts = all;
        job.whole = true;
        _adds(systemId, table, std::move(job));
    } else if (going == table.jobs.begin()) {
        going->parts = all;
        table.beginsPart(_now());
        table.enters(Table::Phase::Begin, _now());
    }
}

void Missions::load(uint8_t systemId, std::vector<Part> parts, LoadDone done)
{
    if (parts.empty()) {
        _calls.push_back([done = std::move(done)]() {
            if (done) {
                done({});
            }
        });
        return;
    }
    Table &table = _table(systemId);
    if (!table.jobs.empty() && table.jobs.back().forArm) {      // nothing that comes after it could change what it reads
        Job &reading = table.jobs.back();
        const bool still = std::all_of(parts.begin(), parts.end(), [&](Part part) { return std::count(reading.parts.begin(), reading.parts.end(), part) > 0; });
        if (still) {
            reading.others.emplace_back(eachOnce(parts), std::move(done));
            return;
        }
    }
    Job job;
    job.parts = eachOnce(parts);
    job.loaded = std::move(done);
    _adds(systemId, _table(systemId), std::move(job));
}

void Missions::count(uint8_t systemId, Part part, CountDone done)
{
    Job job;
    job.kind = Job::Kind::Count;
    job.parts = {part};
    job.count.part = part;
    job.counted = std::move(done);
    if (!_engine.vehicle(systemId)) {
        job.count.why = "this vehicle was never heard";
        job.count.cause = {Reason::NeverHeard, {}, {}};
        _calls.push_back([done = std::move(job.counted), result = std::move(job.count)]() {
            if (done) {
                done(result);
            }
        });
        return;
    }
    _adds(systemId, _table(systemId), std::move(job));
}

/// Who only counts gives way to everything else: the one that is on its way too. Its answer may still come, and is nobody's then
void Missions::_countsGiveWay(uint8_t systemId, Table &table)
{
    const auto gives = [this](Job &job) {
        job.count.gaveWay = true;
        _calls.push_back([done = std::move(job.counted), result = std::move(job.count)]() {
            if (done) {
                done(result);
            }
        });
    };
    // First those that wait: else one of them would begin when the first one is taken away
    for (auto job = table.jobs.begin(); job != table.jobs.end();) {
        if (job->kind == Job::Kind::Count && job != table.jobs.begin()) {
            gives(*job);
            job = table.jobs.erase(job);
        } else {
            ++job;
        }
    }
    if (!table.jobs.empty() && table.jobs.front().kind == Job::Kind::Count) {
        if (table.phase == Table::Phase::List && table.request.tries > 0) {
            _acknowledges(systemId, table.part());      // else PX4 waits for the questions about the items, and refuses the next part
        }
        gives(table.jobs.front());
        table.jobs.pop_front();
        table.fresh.clear();
        if (table.jobs.empty()) {
            table.phase = Table::Phase::Idle;
            _roundTrip.end(systemId);
        } else {
            _beginsJob(systemId, table);
        }
    }
}

void Missions::_adds(uint8_t systemId, Table &table, Job job)
{
    if (job.kind != Job::Kind::Count) {
        _countsGiveWay(systemId, table);
    }
    table.jobs.push_back(std::move(job));
    if (table.jobs.size() == 1) {
        _roundTrip.begin(systemId);
        _beginsJob(systemId, table);
    }
}

/// The check before arming, and the plan was read for it when the question was shown (readBeforeArm)
bool Missions::_wasReadForArm(const Table &table, Part part) const
{
    const Table::Read &read = table.of(part);
    return table.jobs.front().kind == Job::Kind::Check && read.forArm && read.status.state == State::Complete
            && _now() - read.beganAt <= _config.armReadFor;
}

/// The check has all it needs to know about a part without reading it again
void Missions::_isAsRead(Table &table, Part part)
{
    Job &job = table.jobs.front();
    job.oldest = std::min(job.oldest.value_or(table.of(part).beganAt), table.of(part).beganAt);
    _finds(job.result, part, _doubtsAbout(table, part));
    if (std::exchange(table.mark(part).recheckFailed, false)) {
        (void) _save(table);
    }
}

void Missions::_beginsJob(uint8_t systemId, Table &table)
{
    if (table.jobs.front().kind != Job::Kind::Upload && table.jobs.front().kind != Job::Kind::Count) {
        Job &job = table.jobs.front();
        std::deque<Part> left;
        for (const Part part : job.parts) {
            if (!_wasReadForArm(table, part)) {
                table.of(part).status = {};
                table.of(part).status.state = State::Loading;
            } else if (table.of(part).beganAt >= job.askedAt) {     // the user has confirmed before it was read: newer than any count
                _isAsRead(table, part);
                continue;
            }
            left.push_back(part);
        }
        if (left.empty()) {
            job.parts.resize(1);
            _nextPart(systemId, table);
            return;
        }
        job.parts = std::move(left);
    }
    table.beginsPart(_now());
    table.enters(Table::Phase::Begin, _now());
}

/// The first part of the first job is done
void Missions::_nextPart(uint8_t systemId, Table &table)
{
    Job &job = table.jobs.front();
    job.parts.pop_front();
    if (!job.parts.empty()) {
        if (job.kind == Job::Kind::Upload) {
            _startsPart(systemId, table);
        } else {
            table.beginsPart(_now());
        }
        return;
    }
    if (job.uploaded) {
        _calls.push_back([done = std::move(job.uploaded), results = std::move(job.results)]() { done(results); });
    }
    if (job.loaded) {
        _calls.push_back([done = std::move(job.loaded), all = std::move(job.read)]() { done(all); });
    }
    if (job.kind == Job::Kind::Count) {
        _calls.push_back([done = std::move(job.counted), result = std::move(job.count)]() {
            if (done) {
                done(result);
            }
        });
    }
    if (job.kind == Job::Kind::Check) {
        // What was only counted is as old as its reading: who arms with the remote control later must not count from now
        table.checkedAt = job.readAll ? std::optional(job.oldest.value_or(_now())) : std::nullopt;
        for (Table::Read &read : table.parts) {
            read.forArm = false;            // once
        }
        if (job.checked) {
            _calls.push_back([done = std::move(job.checked), result = std::move(job.result)]() { done(result); });
        }
    }
    table.jobs.pop_front();
    if (table.jobs.empty()) {
        table.phase = Table::Phase::Idle;
        _roundTrip.end(systemId);
    } else {
        _beginsJob(systemId, table);
    }
}

void Missions::upload(uint8_t systemId, MissionPlan plan, const MissionItem &home, UploadDone done)
{
    upload(systemId, std::move(plan), home, {kMissionParts.begin(), kMissionParts.end()}, std::move(done));
}

void Missions::upload(uint8_t systemId, MissionPlan plan, const MissionItem &home, std::vector<Part> parts, UploadDone done)
{
    for (const Part part : kMissionParts) {
        if (std::find(parts.begin(), parts.end(), part) == parts.end()) {
            plan[part].clear();
        }
    }
    Job job;
    job.kind = Job::Kind::Upload;
    job.parts = eachOnce(parts);
    job.plan = std::move(plan);
    job.home = home;
    job.uploaded = std::move(done);
    _upload(systemId, std::move(job));
}

void Missions::clear(uint8_t systemId, std::vector<Part> parts, UploadDone done)
{
    Job job;
    job.kind = Job::Kind::Upload;
    job.parts.assign(parts.begin(), parts.end());
    job.clears = true;
    job.uploaded = std::move(done);
    _upload(systemId, std::move(job));
}

void Missions::_upload(uint8_t systemId, Job job)
{
    const auto refuses = [&](const Why &why, std::optional<MissionProblem> problem = {}) {
        for (const Part part : job.parts) {
            Uploaded one;
            one.part = part;
            one.why = why.text;
            one.cause = why.cause;
            if (problem && problem->part == part) {
                one.item = one.cause.item = problem->item;
                one.why = problem->why;
            }
            job.results.push_back(one);
        }
        _calls.push_back([done = std::move(job.uploaded), results = std::move(job.results)]() {
            if (done) {
                done(results);
            }
        });
    };
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle) {
        refuses({"this vehicle was never heard", {Reason::NeverHeard, {}, {}}});
        return;
    }
    if (const auto problem = findMissionProblem(vehicle->autopilot, job.plan)) {
        refuses({std::string("not sent, because something is wrong in the ") + missionPartName(problem->part), {Reason::WrongPlan, {}, {}}}, problem);
        return;
    }
    if (const std::string why = _store ? _store->problem() : std::string(); !why.empty()) {
        refuses({"it cannot be written down that an upload has begun: " + why, {Reason::NotWrittenDown, {}, {}}});
        return;
    }
    Table &table = _table(systemId);
    if (std::any_of(table.jobs.begin(), table.jobs.end(), [](const Job &one) { return one.kind == Job::Kind::Upload; })) {
        refuses({"another upload to this vehicle is going on", {Reason::AnotherUpload, {}, {}}});
        return;
    }
    if (job.parts.empty()) {
        refuses({});
        return;
    }
    table.asksIdentity = true;              // when it is cut off, the one that comes back must be the same one
    _adds(systemId, table, std::move(job));
}

void Missions::checkBeforeArm(uint8_t systemId, CheckDone done)
{
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle) {
        Checked result{false, "this vehicle was never heard"};
        for (const Part part : kMissionParts) {
            result.causes.push_back({part, {Reason::NeverHeard, {}, {}}});
        }
        _calls.push_back([done = std::move(done), result]() { done(result); });
        return;
    }
    Table &table = _table(systemId);
    // Before it is looked whether anything has to be read at all: a counting is a job too, and with one in the way a PX4 whose
    // plan has not changed would be read whole, on the narrow link where the counting is used
    _countsGiveWay(systemId, table);
    if (isArduPilot(vehicle->autopilot)) {
        _asksCurrent(table);
    } else if (table.jobs.empty() && !vehicle->lost && table.current && _now() - table.currentAt <= _config.heartbeatAtMost) {
        const std::array<uint32_t, kMissionParts.size()> ids{table.current->mission_id, table.current->fence_id, table.current->rally_points_id};
        const bool same = std::all_of(kMissionParts.begin(), kMissionParts.end(), [&](Part part) {
            const Status &status = table.of(part).status;
            return status.state == State::Complete && ids[size_t(part)] != 0 && status.id == ids[size_t(part)];       // 0: not known
        });
        if (same) {
            Checked result{true, {}};
            for (const Part part : kMissionParts) {
                _finds(result, part, _doubtsAbout(table, part));
            }
            _calls.push_back([done = std::move(done), result]() { done(result); });
            return;
        }
    }
    Job job;
    job.kind = Job::Kind::Check;
    job.parts.assign(kMissionParts.begin(), kMissionParts.end());
    job.checked = std::move(done);
    job.askedAt = _now();
    _adds(systemId, table, std::move(job));
}

void Missions::readBeforeArm(uint8_t systemId)
{
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle || !isArduPilot(vehicle->autopilot) || !_whyNotSure(*vehicle).empty()) {
        return;
    }
    Table &table = _table(systemId);
    if (table.armed || std::any_of(table.jobs.begin(), table.jobs.end(), [](const Job &job) { return job.forArm; })) {
        return;
    }
    Job job;
    job.parts = {Part::Fence, Part::Mission, Part::Rally};      // the screen waits for the geofence
    job.forArm = true;
    _adds(systemId, table, std::move(job));
}

std::string Missions::confirmGone(uint8_t systemId, Part part)
{
    const auto found = _tables.find(systemId);
    if (found == _tables.end() || !_gone(*found->second, part) || found->second->of(part).status.state != State::Complete) {
        return std::string("it is not known that the ") + missionPartName(part) + " is gone";
    }
    Table &table = *found->second;
    const MissionMark before = table.mark(part);
    MissionMark &mark = table.mark(part);
    mark = {};
    mark.state = MissionMark::State::Verified;          // that nothing is there
    mark.print = missionId({});
    mark.recheckFailed = before.recheckFailed;
    if (const std::string why = _save(table); !why.empty()) {
        _takesBack(table, part, before);
        return "it cannot be written down: " + why;
    }
    return {};
}

std::optional<Missions::Current> Missions::current(uint8_t systemId) const
{
    const auto found = _tables.find(systemId);
    const auto vehicle = _engine.vehicle(systemId);
    if (found == _tables.end() || !found->second->current || !vehicle) {
        return {};
    }
    const mavlink_mission_current_t &has = *found->second->current;
    return Current{missionItemNumber(vehicle->autopilot, Part::Mission, has.seq), has.total == UINT16_MAX ? std::nullopt : std::optional<int>(int(has.total))};
}

void Missions::onChange(std::function<void(uint8_t systemId)> changed)
{
    _changed = std::move(changed);
}

Missions::Status Missions::status(uint8_t systemId, Part part) const
{
    const auto found = _tables.find(systemId);
    return found == _tables.end() ? Status() : found->second->of(part).status;
}

MissionPlan Missions::plan(uint8_t systemId) const
{
    MissionPlan plan;
    if (const auto found = _tables.find(systemId); found != _tables.end()) {
        for (const Part part : kMissionParts) {
            plan[part] = found->second->of(part).items;
        }
    }
    return plan;
}

std::optional<MissionItem> Missions::home(uint8_t systemId) const
{
    const auto found = _tables.find(systemId);
    return found == _tables.end() ? std::nullopt : found->second->home;
}

std::vector<Missions::Warning> Missions::warnings(uint8_t systemId) const
{
    std::vector<Warning> warnings;
    if (const auto found = _tables.find(systemId); found != _tables.end()) {
        const Table &table = *found->second;
        const auto vehicle = _engine.vehicle(systemId);
        for (const Part part : kMissionParts) {
            std::string foreign;
            const std::string the = std::string("the ") + missionPartName(part);
            const MissionItems &items = table.of(part).items;
            for (size_t i = 0; i < items.size(); ++i) {
                if (!missionPartHas(part, items[i].command)) {
                    foreign += (foreign.empty() ? "#" : ", #") + std::to_string(i + 1) + " (command " + std::to_string(items[i].command) + ")";
                }
            }
            if (!foreign.empty()) {
                warnings.push_back({Warning::Kind::ForeignItems, part, the + " in the vehicle has items that do not belong there: " + foreign});
            }
            const MissionMark &mark = table.marks[size_t(part)];
            if (_untrusted(table, part)) {
                warnings.push_back({Warning::Kind::Untrusted, part, mark.state == MissionMark::State::Untrusted
                                    ? the + " in the vehicle is neither the old one nor the new one: upload it again"
                                    : "an upload was broken off, and it is not known what is in the vehicle: " + the});
            } else if (_gone(table, part)) {
                warnings.push_back({Warning::Kind::Gone, part, the + " that was uploaded from here is not in the vehicle any more"});
            } else if (_unverified(table, part)) {
                warnings.push_back({Warning::Kind::Unverified, part, the + " in the vehicle was not uploaded from here, or it was changed since"});
            } else if (mark.changesUnknown) {
                warnings.push_back({Warning::Kind::ChangesUnknown, part, the + " is uploaded, but could not be read to see whether the vehicle has changed it"});
            } else if (!mark.changed.empty()) {
                warnings.push_back({Warning::Kind::Changed, part, "the vehicle has changed " + the + ": " + text(mark.changed)});
            }
            if (mark.recheckFailed) {
                warnings.push_back({Warning::Kind::RecheckFailed, part, the + " was not read again before arming: it may be another one"});
            }
            if (part == Part::Mission && table.wantsCurrent && table.current && table.current->seq > 1 && table.restart != 1.f && !table.armed
                && !items.empty() && vehicle && isArduPilot(vehicle->autopilot)) {
                warnings.push_back({Warning::Kind::StartsInTheMiddle, part, "the mission will not begin at its first item, but at #"
                                    + std::to_string(table.current->seq)});
            }
        }
    }
    if (_roundTrip.slow(systemId)) {
        warnings.push_back({Warning::Kind::SlowLink, {}, "the link is very slow: a plan may not get through"});
    }
    return warnings;
}

void Missions::_received(const mavlink_message_t &message)
{
    const auto found = _tables.find(message.sysid);
    if (found == _tables.end() || _receivedOther(message, *found->second)) {
        return;
    }
    if (message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST || message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST_INT) {
        _receivedRequest(message, *found->second);
        return;
    }
    if (found->second->jobs.empty()) {
        return;
    }
    Table &table = *found->second;
    using Phase = Table::Phase;
    if (table.phase == Phase::Count || table.phase == Phase::Send) {
        if (message.msgid == MAVLINK_MSG_ID_MISSION_ACK) {
            _receivedVerdict(message, table);
        }
        return;
    }
    const uint8_t part = uint8_t(table.part());
    const Engine::Config &us = _engine.config();
    const auto toUs = [&us](const auto &values) { return values.target_system == us.systemId && values.target_component == us.componentId; };
    const int next = int(table.fresh.size());

    if (message.msgid == MAVLINK_MSG_ID_MISSION_COUNT) {
        mavlink_mission_count_t values;
        mavlink_msg_mission_count_decode(&message, &values);
        if (!toUs(values) || values.mission_type != part) {
            return;
        }
        if (table.uploads() && (table.phase == Phase::Items || (table.phase == Phase::List && table.request.tries > 0))) {
            table.sending.confirmed = values.opaque_id != 0 && values.opaque_id == table.sending.id;        // also not any more: somebody has sent another plan
        }
        if (table.phase == Phase::Items && (values.count != table.count || values.opaque_id != table.id)) {
            // The plan is another one now. What is still on its way from before must not be taken for the new one
            table.isAnotherPlan();
            table.beginsAgain(_now(), _roundTrip.wait(message.sysid));
        } else if (table.phase == Phase::List && table.request.tries > 0 && table.jobs.front().kind == Job::Kind::Count) {
            // That is all that was asked. The reading ends here, also for the vehicle
            Job &job = table.jobs.front();
            job.count.count = int(values.count);
            job.count.id = values.opaque_id ? std::optional(uint32_t(values.opaque_id)) : std::nullopt;
            _acknowledges(message.sysid, table.part());
            _nextPart(message.sysid, table);
        } else if (table.phase == Phase::List && table.request.tries > 0 && _wasReadForArm(table, table.part())
                   && int(values.count) == table.of(table.part()).vehicleCount) {
            // As many as were read for the question. It ends here, also for the vehicle
            _acknowledges(message.sysid, table.part());
            _isAsRead(table, table.part());
            _nextPart(message.sysid, table);
        } else if (table.phase == Phase::List && table.request.tries > 0) {
            table.of(table.part()).forArm = false;
            table.of(table.part()).status.state = State::Loading;
            if (values.count != table.count || values.opaque_id != table.id) {
                table.isAnotherPlan();
            }
            table.count = values.count;
            table.id = values.opaque_id;
            table.fresh.clear();
            table.enters(Phase::Items, _now());
            if (table.count == 0) {
                _complete(message.sysid, table);
            } else {
                _askItem(message.sysid, table);
            }
        }
    } else if (message.msgid == MAVLINK_MSG_ID_MISSION_ITEM_INT) {
        mavlink_mission_item_int_t values;
        mavlink_msg_mission_item_int_decode(&message, &values);
        if (!toUs(values) || values.mission_type != part || table.phase != Phase::Items || values.seq != next) {
            return;                             // a copy
        }
        table.fresh.push_back({values.command, values.frame, values.autocontinue, {values.param1, values.param2, values.param3, values.param4},
                               values.x, values.y, values.z});
        table.mostCame = std::max(table.mostCame, next + 1);
        const double read = double(next + 1) / table.count;
        table.gets(table.uploads() ? 0.5 + read / 2 : read);
        table.enters(Phase::Items, _now());
        if (next + 1 == table.count) {
            _complete(message.sysid, table);
        } else {
            _askItem(message.sysid, table);
        }
    } else if (message.msgid == MAVLINK_MSG_ID_MISSION_ITEM) {
        mavlink_mission_item_t values;
        mavlink_msg_mission_item_decode(&message, &values);
        if (toUs(values) && values.mission_type == part && table.phase == Phase::Items && values.seq == next) {
            table.oldForm = true;               // its position is a float: 0.4 m
        }
    } else if (message.msgid == MAVLINK_MSG_ID_MISSION_ACK) {
        // PX4 names the part that it is busy with, and not the one that was asked for
        mavlink_mission_ack_t values;
        mavlink_msg_mission_ack_decode(&message, &values);
        if (!toUs(values) || values.type == MAV_MISSION_ACCEPTED) {
            return;
        }
        if (table.phase == Phase::List) {
            table.refusal = values.type;
        } else if (table.phase == Phase::Items && values.type == MAV_MISSION_DENIED && values.mission_type == part) {
            table.isAnotherPlan();
            table.beginsAgain(_now(), _config.againAfter);      // ArduPilot: somebody uploads another plan right now
        } else if (table.phase == Phase::Items) {
            table.brokenOff = table.brokenOff.value_or(_now());
            table.maybeOff = true;
        }
    }
}

void Missions::_askList(uint8_t systemId, Table &table)
{
    mavlink_mission_request_list_t values{};
    toAutopilot(values, systemId, table.part());
    mavlink_message_t message{};
    (void) mavlink_msg_mission_request_list_encode(0, 0, &message, &values);        // the engine sets the sender
    if (table.request.send(_engine, _now(), message) && table.jobs.front().kind != Job::Kind::Count) {
        ++table.of(table.part()).status.lists;      // status() says nothing of one that only counts
    }
}

/// The end of a reading, for the vehicle
void Missions::_acknowledges(uint8_t systemId, Part part)
{
    mavlink_mission_ack_t values{};
    toAutopilot(values, systemId, part);
    values.type = MAV_MISSION_ACCEPTED;
    mavlink_message_t message{};
    (void) mavlink_msg_mission_ack_encode(0, 0, &message, &values);
    (void) _engine.send(message);               // without it PX4 waits for more questions, and refuses the next part for 5 s
}

void Missions::_askItem(uint8_t systemId, Table &table)
{
    mavlink_mission_request_int_t values{};
    toAutopilot(values, systemId, table.part());
    values.seq = uint16_t(table.fresh.size());
    mavlink_message_t message{};
    (void) mavlink_msg_mission_request_int_encode(0, 0, &message, &values);
    if (table.request.send(_engine, _now(), message)) {
        ++table.of(table.part()).status.reads;
    }
}

void Missions::_complete(uint8_t systemId, Table &table)
{
    const Part part = table.part();
    _acknowledges(systemId, part);

    const auto vehicle = _engine.vehicle(systemId);
    const uint8_t autopilot = vehicle ? vehicle->autopilot : uint8_t(MAV_AUTOPILOT_GENERIC);
    if (part == Part::Mission) {
        table.home = homeIsItem0(autopilot, part) && !table.fresh.empty() ? std::optional(table.fresh.front()) : std::nullopt;
    }
    Table::Read &read = table.of(part);
    ++read.version;
    read.vehicleCount = int(table.fresh.size());
    read.items = part == Part::Mission ? missionFromVehicle(autopilot, std::move(table.fresh)) : std::move(table.fresh);
    read.print = missionId(read.items);
    read.known = true;
    read.forArm = table.jobs.front().forArm;
    read.beganAt = table.partBegan;
    read.status.count = int(read.items.size());
    read.status.id = table.id ? std::optional(table.id) : std::nullopt;
    _ends(systemId, table, State::Complete, {});
}

/// A part was read, or could not be
void Missions::_ends(uint8_t systemId, Table &table, State state, const Why &why)
{
    const Part part = table.part();
    if (table.jobs.front().kind == Job::Kind::Count) {      // it could not be counted: nothing is known, and nothing of status() is touched
        table.jobs.front().count.why = why.text;
        table.jobs.front().count.cause = why.cause;
        table.fresh.clear();
        _nextPart(systemId, table);
        return;
    }
    Status &status = table.of(part).status;
    status.state = state;
    status.why = why.text;
    status.cause = why.cause;
    if (state == State::Complete) {
        status.progress = 1;
    }
    table.fresh.clear();
    Job &job = table.jobs.front();
    if (job.loaded) {
        job.read.push_back({part, status});
    }
    if (job.forArm) {
        job.read.push_back({part, status});
        std::erase_if(job.others, [&](auto &other) {        // who waits for this part alone does not wait for the rest
            std::vector<Loaded> has;
            for (const Part wanted : other.first) {
                const auto one = std::find_if(job.read.begin(), job.read.end(), [&](const Loaded &loaded) { return loaded.part == wanted; });
                if (one == job.read.end()) {
                    return false;
                }
                has.push_back(*one);
            }
            if (other.second) {
                _calls.push_back([done = std::move(other.second), has = std::move(has)]() { done(has); });
            }
            return true;
        });
    }
    if (job.kind == Job::Kind::Upload) {
        job.results.push_back(_judged(systemId, table, state, why));
    } else if (state == State::Complete) {
        _sortsOut(systemId, table, part);
    }
    if (job.kind == Job::Kind::Check) {
        const auto vehicle = _engine.vehicle(systemId);
        const bool failed = state != State::Complete;
        _finds(job.result, part, failed ? Why{std::string(missionPartName(part)) + ": it cannot be read: " + why.text, why.cause} : _doubtsAbout(table, part));
        job.readAll = job.readAll && !failed;
        // PX4 says its ids all the time, so there is nothing that could go unnoticed
        if (std::exchange(table.mark(part).recheckFailed, failed && vehicle && isArduPilot(vehicle->autopilot)) != table.mark(part).recheckFailed) {
            (void) _save(table);
        }
    }
    _nextPart(systemId, table);
}

/// Why nothing may be written to it now. Empty: it may
Missions::Why Missions::_mayNotSend(uint8_t systemId, const Table &table) const
{
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle) {
        return {"this vehicle was never heard", {Reason::NeverHeard, {}, {}}};
    }
    if (Why why = _whyNotSure(*vehicle); !why.empty()) {
        return why;
    }
    if (table.armed) {
        return {"the vehicle is armed", {Reason::Armed, {}, {}}};
    }
    if (!table.heartbeat || _now() - *table.heartbeat > _config.heartbeatAtMost) {
        return {"its last heartbeat is too old: it may be armed", {Reason::MayBeArmed, {}, {}}};
    }
    return {};
}

void Missions::_startsPart(uint8_t systemId, Table &table)
{
    Job &job = table.jobs.front();
    const Part part = table.part();
    Why why = _mayNotSend(systemId, table);
    if (why.empty() && !table.identity.uid.empty() && table.identity.doubt) {
        why = {"it was lost and has not said its number since: it may not be the same vehicle", {Reason::NotIdentified, {}, {}}};    // whose would the mark be?
    }
    if (why.empty()) {
        const uint8_t autopilot = _engine.vehicle(systemId)->autopilot;
        const Table::Read &read = table.of(part);
        MissionMark &mark = table.mark(part);
        const bool known = read.status.state == State::Complete;
        table.sending = {};
        table.sending.before = mark;
        table.sending.old = known ? std::optional(read.print) : std::nullopt;
        if (!job.clears) {
            table.sending.items = part == Part::Mission ? missionToVehicle(autopilot, job.plan.mission, job.home) : job.plan[part];
        }
        table.sending.id = missionId(table.sending.items);
        table.sending.times.assign(table.sending.items.size(), 0);
        table.sending.all = table.sending.items.empty();

        const bool verified = mark.state == MissionMark::State::Verified && mark.print == read.print;
        const bool trusted = known && !_gone(table, part) && (verified || mark.state == MissionMark::State::None || mark.state == MissionMark::State::Verified);
        mark.state = MissionMark::State::Uploading;
        mark.print = trusted ? std::optional(read.print) : std::nullopt;
        mark.wasVerified = trusted && verified;
        mark.sent = job.plan[part];
        mark.changed.clear();
        mark.changesUnknown = false;
        const std::string notSaved = _save(table);
        if (notSaved.empty()) {
            table.of(part).status = {};
            table.of(part).status.state = State::Loading;
            table.beginsPart(_now());
            table.enters(Table::Phase::Count, _now());
            _askCount(systemId, table);
            return;
        }
        _takesBack(table, part, table.sending.before);
        why = {"it cannot be written down that an upload has begun: " + notSaved, {Reason::NotWrittenDown, {}, {}}};
    }
    Uploaded one;
    one.part = part;
    one.why = why.text;
    one.cause = why.cause;
    job.results.push_back(one);
    _nextPart(systemId, table);
}

void Missions::_askCount(uint8_t systemId, Table &table)
{
    mavlink_mission_count_t values{};
    toAutopilot(values, systemId, table.part());
    values.count = uint16_t(table.sending.items.size());
    mavlink_message_t message{};
    (void) mavlink_msg_mission_count_encode(0, 0, &message, &values);
    (void) table.request.send(_engine, _now(), message);
}

/// False: it was sent too often
bool Missions::_sendItem(uint8_t systemId, Part part, const MissionItems &items, int seq, std::vector<int> &times)
{
    const auto vehicle = _engine.vehicle(systemId);
    if (times[size_t(seq)] >= (vehicle && vehicle->autopilot == MAV_AUTOPILOT_PX4 ? _config.mostSentPx4 : _config.mostSent)) {
        return false;
    }
    const MissionItem &item = items[size_t(seq)];
    mavlink_mission_item_int_t values{};
    toAutopilot(values, systemId, part);
    values.seq = uint16_t(seq);
    values.current = part == Part::Mission && seq == 0;
    values.command = item.command;
    values.frame = item.frame;
    values.autocontinue = item.autocontinue;
    values.param1 = item.params[0];
    values.param2 = item.params[1];
    values.param3 = item.params[2];
    values.param4 = item.params[3];
    values.x = item.x;
    values.y = item.y;
    values.z = item.z;
    mavlink_message_t message{};
    (void) mavlink_msg_mission_item_int_encode(0, 0, &message, &values);
    if (_engine.send(message)) {
        ++times[size_t(seq)];
    }
    return true;
}

/// The vehicle asks for an item
void Missions::_receivedRequest(const mavlink_message_t &message, Table &table)
{
    // The two have the same fields
    mavlink_mission_request_int_t values{};
    if (message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST_INT) {
        mavlink_msg_mission_request_int_decode(&message, &values);
    } else {
        mavlink_mission_request_t old;
        mavlink_msg_mission_request_decode(&message, &old);
        values.target_system = old.target_system;
        values.target_component = old.target_component;
        values.mission_type = old.mission_type;
        values.seq = old.seq;
    }
    if (values.target_system != _engine.config().systemId || values.target_component != _engine.config().componentId
        || values.mission_type >= kMissionParts.size()) {
        return;
    }
    const uint8_t systemId = message.sysid;
    const Part part = Part(values.mission_type);
    const int seq = values.seq;
    using Phase = Table::Phase;
    if ((table.phase == Phase::Count || table.phase == Phase::Send) && table.part() == part) {
        Table::Sending &sending = table.sending;
        if (seq >= int(sending.items.size()) || table.request.tries == 0) {
            return;
        }
        if (const Why why = _mayNotSend(systemId, table); !why.empty()) {
            _breaksOff(systemId, table, why);
            return;
        }
        if (table.phase == Phase::Count) {
            table.phase = Phase::Send;
        }
        sending.since = _now();
        sending.refusal.reset();
        sending.asked = std::max(sending.asked, seq);
        table.gets(double(seq) / double(sending.items.size()) / 2);     // it has the ones before
        if (!_sendItem(systemId, part, sending.items, seq, sending.times)) {
            const int item = missionItemNumber(_engine.vehicle(systemId)->autopilot, part, seq);
            sending.why = {"the vehicle asks for the item #" + std::to_string(item) + " again and again", {Reason::AsksAgain, item, {}}};
            _readsBack(systemId, table);
            return;
        }
        sending.all = sending.all || seq + 1 == int(sending.items.size());
        return;
    }
    auto &late = table.late[size_t(part)];
    if (late && _now() > late->until) {
        late.reset();
    }
    if (late && seq < int(late->items.size()) && _mayNotSend(systemId, table).empty()) {
        (void) _sendItem(systemId, part, late->items, seq, late->times);
    }
}

/// MISSION_ACK while a part is uploaded. It names no transfer, so it may be about something older
void Missions::_receivedVerdict(const mavlink_message_t &message, Table &table)
{
    mavlink_mission_ack_t values;
    mavlink_msg_mission_ack_decode(&message, &values);
    if (values.target_system != _engine.config().systemId || values.target_component != _engine.config().componentId || table.request.tries == 0) {
        return;
    }
    Table::Sending &sending = table.sending;
    const bool ours = values.mission_type == uint8_t(table.part());
    if (values.type == MAV_MISSION_ACCEPTED) {
        if (ours && values.opaque_id != 0 && values.opaque_id == sending.id) {
            sending.confirmed = true;
        } else if (!ours || values.opaque_id != 0 || !sending.all) {
            return;                             // of an earlier one
        }
        sending.accepted = true;
        _readsBack(message.sysid, table);
        return;
    }
    // PX4 names the part that it is busy with, and not the one that was asked for
    const bool busy = values.type == MAV_MISSION_ERROR || values.type == MAV_MISSION_DENIED;
    if (values.type == MAV_MISSION_INVALID_SEQUENCE || (!ours && !busy)) {
        return;                                 // to a copy
    }
    if (table.phase == Table::Phase::Count && busy) {
        sending.why = {std::string("the vehicle does not take it: ") + resultText(values.type), {Reason::Refused, {}, values.type}};     // asked again
        return;
    }
    if (!sending.refusal) {
        sending.refusal = values.type;
        sending.refusedAt = _now();
    }
}

void Missions::_tickSending(uint8_t systemId, Table &table)
{
    const Time now = _now();
    Table::Sending &sending = table.sending;
    if (const Why why = _mayNotSend(systemId, table); !why.empty()) {
        _breaksOff(systemId, table, why);
        return;
    }
    const auto wait = _roundTrip.wait(systemId);
    const int number = missionItemNumber(_engine.vehicle(systemId)->autopilot, table.part(), sending.asked);
    const std::string asked = "#" + std::to_string(number);
    if (sending.refusal) {
        if (now - sending.refusedAt < wait) {
            return;
        }
        const uint8_t result = *sending.refusal;
        if (result == MAV_MISSION_OPERATION_CANCELLED) {
            sending.why = {"the vehicle has cancelled it, waiting for the item " + asked, {Reason::Cancelled, number, {}}};
        } else {
            sending.refused = true;
            const bool item = sending.asked >= 0 && result != MAV_MISSION_NO_SPACE;
            if (item) {
                sending.item = number;
            }
            sending.why = {(item ? asked + " is refused by the vehicle: " : std::string("refused by the vehicle: ")) + resultText(result),
                           {Reason::Refused, sending.item, result}};
        }
        _readsBack(systemId, table);
        return;
    }
    if (table.phase == Table::Phase::Send) {
        const auto silent = now - sending.since;
        if (sending.all && silent >= wait) {
            _readsBack(systemId, table);        // the last answer is lost, or there is none
        } else if (silent >= _config.silentAfter + _roundTrip.measured(systemId).value_or(std::chrono::milliseconds(0))) {
            sending.why = {"the vehicle has stopped asking for items at " + asked, {Reason::StoppedAsking, number, {}}};
            _readsBack(systemId, table);
        }
        return;
    }
    if (table.request.waits(now, _roundTrip.wait(systemId, std::max(0, table.request.tries - 1)))) {
        return;
    }
    if (table.request.over(_config.mostCounts)) {
        if (sending.why.empty() || table.request.refused > 0) {
            sending.why = _whyNoAnswer(table.request);
        }
        if (table.request.tries == 0) {
            _breaksOff(systemId, table, sending.why);
        } else {
            _readsBack(systemId, table);
        }
        return;
    }
    _askCount(systemId, table);
}

/// Nothing more is sent of this part, but answers to late questions. What is in the vehicle decides
void Missions::_readsBack(uint8_t systemId, Table &table)
{
    const Time now = _now();
    const Part part = table.part();
    const Table::Sending &sending = table.sending;
    if (sending.why.empty() && !sending.items.empty()) {
        table.late[size_t(part)] = Table::Late{sending.items, sending.times,
                                               now + _config.lateFor + _roundTrip.measured(systemId).value_or(std::chrono::milliseconds(0))};
    } else {
        table.late[size_t(part)].reset();
    }
    const auto vehicle = _engine.vehicle(systemId);
    table.beginsPart(now);
    if (sending.why.empty()) {
        table.gets(0.5);
    }
    if (part == Part::Fence && sending.why.empty() && vehicle && isArduPilot(vehicle->autopilot)) {
        table.enters(Table::Phase::Settle, now);
        table.pause = _config.fenceSettles;
    }
}

/// An upload cannot go on: nothing more is sent, of any part
void Missions::_breaksOff(uint8_t systemId, Table &table, const Why &why)
{
    using Phase = Table::Phase;
    Job &job = table.jobs.front();
    const Part part = table.part();
    const bool sent = table.phase != Phase::Begin && (table.phase != Phase::Count || table.request.tries > 0);
    Uploaded one;
    if (sent) {
        table.of(part).status.state = State::Incomplete;
        table.of(part).status.why = why.text;
        table.of(part).status.cause = why.cause;
        one = _judged(systemId, table, State::Incomplete, why);
        table.rereads = true;
    } else {
        if (table.phase == Phase::Count) {
            table.mark(part) = table.sending.before;
            (void) _save(table);
            table.of(part).status.state = State::Incomplete;
            table.of(part).status.why = why.text;
            table.of(part).status.cause = why.cause;
        }
        one.part = part;
        one.why = why.text;
        one.cause = why.cause;
    }
    job.results.push_back(one);
    while (job.parts.size() > 1) {
        job.parts.pop_front();
        Uploaded next;
        next.part = table.part();
        next.why = why.text;
        next.cause = why.cause;
        job.results.push_back(next);
    }
    table.fresh.clear();
    _nextPart(systemId, table);
}

/// What has become of the part that was uploaded, from what is in the vehicle now
Missions::Uploaded Missions::_judged(uint8_t systemId, Table &table, State state, const Why &why)
{
    const Part part = table.part();
    const Table::Read &read = table.of(part);
    const Table::Sending &sending = table.sending;
    const MissionItems &wanted = table.jobs.front().plan[part];
    MissionMark &mark = table.mark(part);
    const auto vehicle = _engine.vehicle(systemId);
    Uploaded one;
    one.part = part;
    if (state != State::Complete) {
        if (sending.confirmed) {
            one.how = Uploaded::How::Uploaded;
            one.has = Uploaded::Has::New;
            mark.state = MissionMark::State::Verified;
            mark.print.reset();
            mark.changesUnknown = true;
        } else {                            // the mark stays: Uploading
            one.how = Uploaded::How::Unknown;
            const bool twice = sending.why.empty() || sending.why.text == why.text;
            one.why = twice ? why.text : sending.why.text + "; and it cannot be read: " + why.text;
            one.cause = twice ? why.cause : sending.why.cause;
        }
    } else if (const MissionCompared compared = compareMission(vehicle ? vehicle->autopilot : uint8_t(0), part, wanted, read.items);
               compared.other.empty()) {
        one.how = compared.changed.empty() ? Uploaded::How::Uploaded : Uploaded::How::Changed;
        one.has = Uploaded::Has::New;
        one.changed = compared.changed;
        mark.state = MissionMark::State::Verified;
        mark.print = read.print;
        mark.sent.clear();
        mark.changed = compared.changed;
    } else {
        const bool old = sending.old == read.print;
        one.how = sending.refused ? Uploaded::How::Refused : Uploaded::How::Failed;
        one.has = old ? Uploaded::Has::Old : read.items.empty() ? Uploaded::Has::Empty : sending.old ? Uploaded::Has::Mixed : Uploaded::Has::Unknown;
        one.item = sending.item;
        one.cause = !sending.why.empty() ? sending.why.cause : Cause{Reason::AnotherPlan, {}, {}};
        one.why = !sending.why.empty() ? sending.why.text : (sending.accepted ? "the vehicle has said that it has it, but " : "") + compared.other;
        const bool recheckFailed = mark.recheckFailed;
        if (old && sending.before.state != MissionMark::State::Uploading) {
            mark = sending.before;
        } else {
            mark = {};
            mark.state = MissionMark::State::Untrusted;
        }
        mark.recheckFailed = recheckFailed;
    }
    if (!one.uploaded()) {
        table.late[size_t(part)].reset();
    }
    (void) _save(table);                    // when that fails, the disk still says that an upload has begun
    if (part == Part::Mission && one.uploaded() && vehicle && isArduPilot(vehicle->autopilot)) {
        _asksCurrent(table);
    }
    return one;
}

/// Empty when it is on the disk, or when there is none
std::string Missions::_save(Table &table)
{
    if (table.identity.uid.empty() || table.identity.doubt) {
        return {};                          // nobody would know whose they are
    }
    _remembered[table.identity.uid] = table.marks;
    return _store ? _store->save(table.identity.uid, table.marks) : std::string();
}

/// It could not be written down and does not count: also not when the vehicle comes back after another one
void Missions::_takesBack(Table &table, Part part, const MissionMark &before)
{
    table.mark(part) = before;
    if (const auto remembered = _remembered.find(table.identity.uid); remembered != _remembered.end()) {
        remembered->second = table.marks;
    }
}

/// A part was read, and not because of an upload: what does that say about one that was broken off?
void Missions::_sortsOut(uint8_t systemId, Table &table, Part part)
{
    const Table::Read &read = table.of(part);
    MissionMark &mark = table.mark(part);
    const bool open = mark.state == MissionMark::State::Uploading;
    if (table.identity.doubt || read.status.state != State::Complete || (!open && !mark.changesUnknown)) {
        return;
    }
    const auto vehicle = _engine.vehicle(systemId);
    const MissionCompared compared = compareMission(vehicle ? vehicle->autopilot : uint8_t(0), part, mark.sent, read.items);
    const bool recheckFailed = mark.recheckFailed;
    if (compared.other.empty()) {
        mark = {};
        mark.state = MissionMark::State::Verified;
        mark.print = read.print;
        mark.changed = compared.changed;
    } else if (!open) {
        return;                             // somebody has changed it since
    } else if (mark.print == read.print) {
        const bool verified = mark.wasVerified;
        mark = {};
        mark.state = verified ? MissionMark::State::Verified : MissionMark::State::None;
        mark.print = verified ? std::optional(read.print) : std::nullopt;
    } else {
        mark = {};
        mark.state = MissionMark::State::Untrusted;
    }
    mark.recheckFailed = recheckFailed;
    (void) _save(table);
}

bool Missions::_untrusted(const Table &table, Part part)
{
    const MissionMark &mark = table.marks[size_t(part)];
    const bool now = table.uploads() && !table.jobs.front().parts.empty() && table.part() == part;        // it is being uploaded right now
    return mark.state == MissionMark::State::Untrusted || (mark.state == MissionMark::State::Uploading && !now);
}

/// Something was confirmed there, and now there is nothing
bool Missions::_gone(const Table &table, Part part)
{
    const MissionMark &mark = table.marks[size_t(part)];
    const Table::Read &read = table.of(part);
    if (!read.known || !read.items.empty() || mark.state != MissionMark::State::Verified) {
        return false;
    }
    if (mark.changesUnknown) {
        return read.status.state == State::Complete && !mark.sent.empty();         // it was read since
    }
    return mark.print != missionId({});
}

bool Missions::_unverified(const Table &table, Part part)
{
    const MissionMark &mark = table.marks[size_t(part)];
    const Table::Read &read = table.of(part);
    if (read.items.empty() || mark.state == MissionMark::State::Uploading) {
        return false;
    }
    if (mark.changesUnknown) {
        return read.status.state == State::Complete;        // it was read since, and is another one
    }
    return mark.state != MissionMark::State::Verified || mark.print != read.print;
}

Missions::Why Missions::_doubtsAbout(const Table &table, Part part)
{
    const std::string name = missionPartName(part);
    return _untrusted(table, part) ? Why{name + ": it is not known whether the whole plan is in the vehicle", {Reason::Untrusted, {}, {}}}
        : _gone(table, part) ? Why{name + ": it was uploaded from here, and is not in the vehicle any more", {Reason::Gone, {}, {}}}
        : _unverified(table, part) ? Why{name + ": it was not uploaded from here, or it was changed since", {Reason::Unverified, {}, {}}} : Why();
}

/// True: it is not about a transfer
bool Missions::_receivedOther(const mavlink_message_t &message, Table &table)
{
    switch (message.msgid) {
    case MAVLINK_MSG_ID_HEARTBEAT:
        table.heartbeat = _now();
        _receivedArmed(message.sysid, table, mavlink_msg_heartbeat_get_base_mode(&message) & MAV_MODE_FLAG_SAFETY_ARMED);
        return true;
    case MAVLINK_MSG_ID_AUTOPILOT_VERSION:
        _receivedVersion(message, table);
        return true;
    case MAVLINK_MSG_ID_MISSION_CURRENT: {
        mavlink_mission_current_t values;
        mavlink_msg_mission_current_decode(&message, &values);
        table.current = values;
        table.currentAt = _now();
        table.currentRequest = {};
        return true;
    }
    case MAVLINK_MSG_ID_PARAM_VALUE: {
        mavlink_param_value_t values;
        mavlink_msg_param_value_decode(&message, &values);
        if (std::strncmp(values.param_id, "MIS_RESTART", sizeof(values.param_id)) == 0) {
            table.restart = values.param_value;
            table.wantsRestart = false;
        }
        return true;
    }
    default:
        return false;
    }
}

void Missions::_receivedVersion(const mavlink_message_t &message, Table &table)
{
    if (!table.asksIdentity) {
        return;
    }
    if (table.identity.uid.empty()) {
        table.identity.doubt = false;           // it has never said one, so there is no other that it could be
    }
    (void) table.identity.received(message);
    if (table.identity.another) {               // the marks of the first one wait for it
        table.identity = {};
        (void) table.identity.received(message);
        table.marks = {};
        table.marksLoaded = false;
        table.home.reset();
        for (Table::Read &read : table.parts) {
            ++read.version;
            read.items.clear();
            read.print = missionId({});
            read.known = false;
            if (read.status.state != State::Loading) {
                read.status = {};
                read.status.state = State::Outdated;
                read.status.why = "another vehicle with this id has come";
                read.status.cause = {Reason::AnotherVehicle, {}, {}};
            }
        }
        table.rereads = true;
    }
    if (table.identity.uid.empty() || table.identity.doubt || std::exchange(table.marksLoaded, true)) {
        return;
    }
    const auto remembered = _remembered.find(table.identity.uid);
    const auto stored = remembered != _remembered.end() ? std::optional(remembered->second) : _store ? _store->load(table.identity.uid) : std::nullopt;
    for (const Part part : kMissionParts) {
        MissionMark &mark = table.mark(part);
        if (stored && mark.state == MissionMark::State::None) {     // otherwise something was uploaded before it has said its number
            const bool recheckFailed = mark.recheckFailed;
            mark = (*stored)[size_t(part)];
            mark.recheckFailed = mark.recheckFailed || recheckFailed;
        }
        _sortsOut(message.sysid, table, part);
    }
}

void Missions::_receivedArmed(uint8_t systemId, Table &table, bool armed)
{
    if (std::exchange(table.armed, armed) == armed || !armed) {
        return;
    }
    const auto vehicle = _engine.vehicle(systemId);
    const bool unchecked = vehicle && isArduPilot(vehicle->autopilot) && !(table.checkedAt && _now() - *table.checkedAt <= _config.checkedFor);
    for (MissionMark &mark : table.marks) {
        mark.changed.clear();
        mark.recheckFailed = mark.recheckFailed || unchecked;
    }
    (void) _save(table);
}

void Missions::_asksCurrent(Table &table)
{
    table.wantsCurrent = table.wantsRestart = true;
    table.currentRequest = table.restartRequest = {};
}

/// What is not a transfer: who it is, and where its mission is
void Missions::_tickVehicle(uint8_t systemId, Table &table)
{
    const Time now = _now();
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle) {
        return;
    }
    if (const Why why = _whyNotSure(*vehicle); !why.empty()) {
        table.identity.lost();
        for (Table::Read &read : table.parts) {
            if (read.status.state == State::Complete) {
                read.status.state = State::Outdated;
                read.status.why = why.text;
                read.status.cause = why.cause;
                table.rereads = true;
            }
        }
        table.checkedAt.reset();
        table.current.reset();
        table.currentRequest = table.restartRequest = {};
        return;
    }
    if (table.asksIdentity) {
        table.identity.ask(_engine, now, systemId, _config.mostQuestions, _config.againQuestion);
    }
    if (table.rereads && table.jobs.empty() && table.identityIsSettled(_config, now) && _mayNotSend(systemId, table).empty()) {
        table.rereads = false;
        std::vector<Part> known;            // only one part may ever have been asked for
        std::copy_if(kMissionParts.begin(), kMissionParts.end(), std::back_inserter(known), [&table](Part part) {
            return table.of(part).status.state != State::None;
        });
        if (known.size() == kMissionParts.size()) {
            load(systemId);
        } else if (!known.empty()) {
            load(systemId, known, {});
        }
    }
    if (table.wantsCurrent && (!table.current || now - table.currentAt > _config.heartbeatAtMost) && table.currentRequest.tries < _config.mostQuestions
        && !table.currentRequest.waits(now, _config.againQuestion)) {
        mavlink_command_long_t values{};
        values.target_system = systemId;
        values.target_component = MAV_COMP_ID_AUTOPILOT1;
        values.command = MAV_CMD_SET_MESSAGE_INTERVAL;
        values.param1 = MAVLINK_MSG_ID_MISSION_CURRENT;
        values.param2 = 1e6f;                   // us
        mavlink_message_t message{};
        (void) mavlink_msg_command_long_encode(0, 0, &message, &values);
        (void) table.currentRequest.send(_engine, now, message);
    }
    if (table.wantsRestart && table.restartRequest.tries < _config.mostQuestions && !table.restartRequest.waits(now, _config.againQuestion)) {
        mavlink_param_request_read_t values{};
        values.target_system = systemId;
        values.target_component = MAV_COMP_ID_AUTOPILOT1;
        values.param_index = -1;
        std::memcpy(values.param_id, "MIS_RESTART", 11);
        mavlink_message_t message{};
        (void) mavlink_msg_param_request_read_encode(0, 0, &message, &values);
        (void) table.restartRequest.send(_engine, now, message);
    }
}

void Missions::tick()
{
    for (const auto &[systemId, table] : _tables) {
        _tickVehicle(systemId, *table);
        if (!table->jobs.empty()) {
            _tick(systemId, *table);
        }
    }
    for (const auto &call : std::exchange(_calls, {})) {
        call();                                 // it may ask for the next thing
    }
    _saysChanges();
}

void Missions::_saysChanges()
{
    if (!_changed) {
        return;
    }
    std::vector<uint8_t> others;
    for (const auto &[systemId, table] : _tables) {
        Shown now;
        for (const Part part : kMissionParts) {
            const Table::Read &read = table->of(part);
            now.parts[size_t(part)] = {read.status.state, read.status.why, read.status.cause, read.status.count, read.status.id, read.status.progress, read.version};
        }
        for (Warning &one : warnings(systemId)) {
            now.warnings.emplace_back(one.kind, one.part, std::move(one.text));
        }
        if (const auto at = current(systemId)) {
            now.current = std::pair(at->item, at->total);
        }
        if (now != table->shown) {
            table->shown = std::move(now);
            others.push_back(systemId);
        }
    }
    for (const uint8_t systemId : others) {
        if (const auto changed = _changed) {    // a copy: it may set another one, or none
            changed(systemId);
        }
    }
}

void Missions::_tick(uint8_t systemId, Table &table)
{
    using Phase = Table::Phase;
    const Time now = _now();
    const auto vehicle = _engine.vehicle(systemId);
    if (const Why why = vehicle ? _whyNotSure(*vehicle) : Why{"this vehicle was never heard", {Reason::NeverHeard, {}, {}}}; !why.empty()) {
        while (!table.jobs.empty()) {
            if (table.uploads()) {
                _breaksOff(systemId, table, why);
            } else {
                _ends(systemId, table, State::Incomplete, {vehicle ? why.text + ", while its plan was read" : why.text, why.cause});
                table.rereads = vehicle.has_value();
            }
        }
        return;
    }
    if (table.phase == Phase::Begin && (_roundTrip.measured(systemId) || now - table.since >= _config.firstTripAtMost)) {
        if (!table.uploads()) {
            table.enters(Phase::List, now);
        } else if (table.identityIsSettled(_config, now) && (table.heartbeat || now - table.since >= _config.heartbeatAtMost)) {
            _startsPart(systemId, table);
            return;
        }
    }
    if (table.phase == Phase::Count || table.phase == Phase::Send) {
        _tickSending(systemId, table);
        return;
    }
    if ((table.phase == Phase::Again || table.phase == Phase::Settle) && now - table.since >= table.pause) {
        table.enters(Phase::List, now);
    }
    if (table.phase != Phase::List && table.phase != Phase::Items) {
        return;
    }
    if (table.restarts > _config.mostRestarts) {
        _ends(systemId, table, State::Incomplete, {"it was begun again and again: the vehicle breaks it off, or its plan changes all the time",
                                                   {Reason::BeginsAgain, {}, {}}});
        return;
    }

    const int number = missionItemNumber(vehicle->autopilot, table.part(), int(table.fresh.size()));
    const std::string item = number > 0 ? "item #" + std::to_string(number) : "the home position";
    if (table.brokenOff && now - *table.brokenOff >= _config.againAfter) {
        const int at = int(table.fresh.size());
        if (std::exchange(table.brokenOffAt, at) == at && at >= table.mostCame) {
            _ends(systemId, table, State::Incomplete, {"the vehicle breaks it off at " + item, {Reason::BreaksOff, number, {}}});
        } else {
            table.beginsAgain(now, std::chrono::milliseconds(0));
        }
        return;
    }
    if (table.request.waits(now, _roundTrip.wait(systemId, std::max(0, table.request.tries - 1)))) {
        return;
    }
    if (table.phase == Phase::List) {
        if (table.request.over(_config.mostLists)) {
            _ends(systemId, table, State::Incomplete, table.refusal && table.request.refused == 0
                  ? Why{std::string("the vehicle does not say how many items it has: ") + resultText(*table.refusal), {Reason::Refused, {}, *table.refusal}}
                  : _whyNoAnswer(table.request));
        } else {
            _askList(systemId, table);
        }
    } else if (table.maybeOff && table.request.tries >= 2) {
        table.beginsAgain(now, std::chrono::milliseconds(0));       // it was broken off: PX4 does not answer any more
    } else if (table.request.over(_config.mostReads)) {
        _ends(systemId, table, State::Incomplete, table.oldForm
              ? Why{"the vehicle sends " + item + " only as a MISSION_ITEM, whose position is rounded", {Reason::OnlyRounded, number, {}}}
              : _whyNoAnswer(table.request, item + " is missing: ", number));
    } else {
        _askItem(systemId, table);
    }
}

} // namespace dh
