#include "Params.h"
#include "ParamCache.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <set>
#include <string_view>

#include "Identity.h"

namespace dh {

namespace {

constexpr uint16_t kNoIndex = 65535;
const Params::Why kUnknownEncoding(Params::Reason::UnknownEncoding, "it is not known how this autopilot sends whole numbers");
const std::string kNotRight = "not written, because the list of the parameters may be wrong: ";
constexpr const char *kReadWhenDisarmed = ". It is armed: the list is read again when it is disarmed";
const Params::Why kStarting(Params::Reason::Starting, "the vehicle is still starting");
const Params::Why kCutOften(Params::Reason::CutOften, "the link is cut again and again, and the list cannot be finished");
constexpr size_t kNameLength = 16;
const std::string kHash = "_HASH_CHECK";

/// What ArduCopter does when something goes wrong in flight, and what it does not check before it arms. In each row the name in
/// 4.7.3, and the one that older versions have
const std::vector<std::vector<std::string>> kBeforeArm{
    {"FS_THR_ENABLE"}, {"FS_THR_VALUE"}, {"FS_GCS_ENABLE"}, {"FS_EKF_ACTION"},
    {"BATT_FS_LOW_ACT"}, {"BATT_FS_CRT_ACT"}, {"BATT_LOW_VOLT"}, {"BATT_CRT_VOLT"},
    {"FENCE_ENABLE"}, {"FENCE_TYPE"}, {"FENCE_ACTION"}, {"FENCE_ALT_MAX"}, {"FENCE_RADIUS"},
    {"RTL_ALT_M", "RTL_ALT"}, {"ARMING_SKIPCHK", "ARMING_CHECK"}};

/// Those that decide the same in a PX4 (1.18.0). Its hash covers them, so they are not asked for; but one that is new in the list
/// has to be confirmed
const std::set<std::string> kImportantInPx4{
    "NAV_RCL_ACT", "RC_FAILS_THR", "NAV_DLL_ACT", "COM_POS_FS_EPH", "COM_LOW_BAT_ACT", "BAT_LOW_THR", "BAT_CRIT_THR", "BAT_EMERGEN_THR",
    "GF_ACTION", "GF_MAX_HOR_DIST", "GF_MAX_VER_DIST", "RTL_RETURN_ALT", "COM_ARM_WO_GPS", "CBRK_SUPPLY_CHK"};

/// A PX4 counts its flights and its time in the air in them, and says so to nobody. Another count decides nothing. The others
/// that its hash leaves out are calibrations and the like (px4Volatile()): those have to be confirmed, but for what it writes
/// itself (itselfInPx4())
const std::set<std::string> kCountsInPx4{"COM_FLIGHT_UUID", "LND_FLIGHT_T_HI", "LND_FLIGHT_T_LO"};

/// The declination where it is: its estimator writes it once after it is switched on, when it knows its place and the one
/// that is stored differs by more than 0.1 degrees (EKF2_DECL_TYPE, 3 unless it is set)
const std::string kDeclinationInPx4 = "EKF2_MAG_DECL";

/// What a PX4 (1.18.0) writes itself: its counts, the declination, and the offsets of its sensors:
/// - CAL_MAGn_[XYZ]OFF: after a flight, from what its estimator has learned (with or without SENS_MAG_AUTOCAL, which is only
///   for the first value of a compass that was never calibrated);
/// - CAL_ACCn_[XYZ]OFF and CAL_GYROn_[XYZ]OFF: SENS_IMU_AUTOCAL;
/// - CAL_BAROn_OFF: of the second barometer and the ones after it each time it is switched on, and with SENS_BAR_AUTOCAL
///   from the height of the GNSS.
/// Another value of one is said, and nobody has to confirm it: a pilot can do nothing about it, and a card that comes before
/// every flight is read by nobody (#295). A scale and the like only a person's calibration writes: that has to be confirmed.
/// Not here: ASPD_SCALE_n, which it writes when it is disarmed, with a sensor of the airspeed (a plane, a VTOL: #292)
bool itselfInPx4(const std::string &name)
{
    const auto offset = [&](std::string_view sensor, bool axis) {
        const size_t at = sensor.size();
        if (!name.starts_with(sensor) || name.size() != at + (axis ? 6 : 5) || name[at] < '0' || name[at] > '3' || name[at + 1] != '_') {
            return false;
        }
        const std::string_view rest = std::string_view(name).substr(at + 2);
        return axis ? (rest[0] >= 'X' && rest[0] <= 'Z' && rest.substr(1) == "OFF") : rest == "OFF";
    };
    return kCountsInPx4.contains(name) || name == kDeclinationInPx4 || offset("CAL_MAG", true) || offset("CAL_ACC", true) || offset("CAL_GYRO", true)
           || offset("CAL_BARO", false);
}

/// No zero at the end of one that fills the field
template <size_t N>
std::string nameOf(const char (&field)[N])
{
    return {field, std::find(field, field + N, '\0')};
}

std::optional<Params::Why> errorText(uint8_t error)
{
    switch (error) {
    case MAV_PARAM_ERROR_DOES_NOT_EXIST: return Params::Why(Params::Reason::NoSuchParameter, "the vehicle has no such parameter");
    case MAV_PARAM_ERROR_PERMISSION_DENIED: return Params::Why(Params::Reason::NotAllowed, "the vehicle does not allow it");
    case MAV_PARAM_ERROR_COMPONENT_NOT_FOUND: return Params::Why(Params::Reason::NoComponent, "the vehicle has no such component");
    case MAV_PARAM_ERROR_READ_FAIL: return Params::Why(Params::Reason::CannotRead, "the vehicle cannot read it");
    default: return {};                    // about a value that somebody has written
    }
}

/// Two versions of it may have parameters of the same name and of another type
std::string firmwareOf(const mavlink_autopilot_version_t &values)
{
    std::string text = std::to_string(values.flight_sw_version) + " ";
    for (const uint8_t byte : values.flight_custom_version) {
        text += hexOf(byte);
    }
    return text;
}

/// Why a value was not taken. Null: this is not about a value
std::optional<Params::Why> refusalText(uint8_t error)
{
    switch (error) {
    case MAV_PARAM_ERROR_VALUE_OUT_OF_RANGE: return Params::Why(Params::Reason::OutOfRange, "the vehicle says that the value is out of range");
    case MAV_PARAM_ERROR_READ_ONLY: return Params::Why(Params::Reason::ReadOnly, "the vehicle says that it can only be read");
    case MAV_PARAM_ERROR_TYPE_UNSUPPORTED: return Params::Why(Params::Reason::WrongType, "the vehicle does not support its type");
    case MAV_PARAM_ERROR_TYPE_MISMATCH: return Params::Why(Params::Reason::WrongType, "the vehicle says that it has another type");
    case MAV_PARAM_ERROR_READ_FAIL: return {};
    default: return errorText(error);
    }
}

Params::Why saysWhy(const Request &request)
{
    return {request.refused > 0 ? Params::Reason::LinkRefuses : Params::Reason::NoAnswer, request.reason()};
}

mavlink_message_t requestList(uint8_t systemId)
{
    mavlink_message_t message{};
    mavlink_param_request_list_t values{};
    values.target_system = systemId;
    values.target_component = MAV_COMP_ID_AUTOPILOT1;
    (void) mavlink_msg_param_request_list_encode(0, 0, &message, &values);      // the engine sets the sender
    return message;
}

mavlink_message_t requestRead(uint8_t systemId, int16_t index, const std::string &name = {})
{
    mavlink_message_t message{};
    mavlink_param_request_read_t values{};
    values.target_system = systemId;
    values.target_component = MAV_COMP_ID_AUTOPILOT1;
    values.param_index = index;
    std::copy_n(name.data(), std::min(name.size(), kNameLength), values.param_id);
    (void) mavlink_msg_param_request_read_encode(0, 0, &message, &values);
    return message;
}

mavlink_message_t set(uint8_t systemId, const std::string &name, uint8_t type, uint32_t bits)
{
    mavlink_message_t message{};
    mavlink_param_set_t values{};
    values.target_system = systemId;
    values.target_component = MAV_COMP_ID_AUTOPILOT1;
    values.param_type = type;
    std::copy_n(name.data(), std::min(name.size(), kNameLength), values.param_id);
    static_assert(sizeof(values.param_value) == sizeof(bits));
    std::memcpy(&values.param_value, &bits, sizeof(bits));          // never as a float: some whole numbers look like a NaN
    (void) mavlink_msg_param_set_encode(0, 0, &message, &values);
    return message;
}

} // namespace

struct Params::Table
{
    /// List: its messages come. Check: how many are there now, and the hash. Gaps: the missing ones, one by one.
    /// Paused: two vehicles may have this id, nothing can be asked. Cut: the vehicle was lost meanwhile. What has come is kept,
    /// and when the same one is back and has not rebooted it goes on.
    /// Stored: whose list is in the store, and has the vehicle the same hash. Uncovered: those that the hash says nothing about,
    /// by their names. Then Check, as for a list that has come
    enum class Phase { Idle, List, Check, Gaps, Paused, Cut, Stored, Uncovered };
    struct Read
    {
        std::string name;
        std::function<void(const ReadResult &)> done;
        std::optional<Request> request;
        std::optional<ReadResult> result;
    };

    using Value = std::variant<int64_t, float>;
    struct Item
    {
        uint8_t type = 0;
        uint32_t bits = 0;
        Value value;                            ///< what the vehicle must say
        Value before;
        bool unlisted = false;
    };
    struct Write
    {
        std::vector<Change> changes;
        std::function<void(const WriteResult &)> done;
        WriteResult results;                    ///< one for each change, from the beginning
        std::vector<Item> items;                ///< empty until it has begun
        size_t at = 0;
        Request request;                        ///< of the one at `at`: to write it, and then to read it
        bool sent = false;                      ///< once at least
        bool reading = false;
        bool stopped = false;                   ///< nothing of it is sent any more
        Time given{};
        bool ended = false;
        When when = When::Always;

        /// To an Outdated list in flight: has the vehicle still the value that was shown, and has it not started since?
        struct First
        {
            std::optional<Value> has;           ///< said since it was asked
            std::optional<Time> booted;
            Request time;                       ///< `request` is the one for the value
        };
        std::optional<First> first;             ///< until it is known

        /// PX4: those that are not in `list`, by their names. All are read before anything is written
        struct Unlisted
        {
            Request request;
            std::optional<Param> has;
        };
        std::map<std::string, Unlisted> unlisted;

        /// Nothing is sent, because of the first change of this name
        void refuses(const std::string &name, Why why)
        {
            at = size_t(std::find_if(changes.begin(), changes.end(), [&](const Change &one) { return one.name == name; }) - changes.begin());
            ends(Written::How::NotSent, std::move(why));
        }
        /// What the vehicle says about the one at `at`, after it was sent. True: exactly our value
        bool hears(const Value &says)
        {
            const Item &item = items[at];
            if (says == item.value) {
                ends(Written::How::Written);
                return true;
            }
            if (reading) {
                const bool old = says == item.before;
                ends(old ? Written::How::OldValue : Written::How::OtherValue,
                     old ? Why(Reason::OldValue, "the vehicle still has the old value") : Why(Reason::OtherValue, "the vehicle has another value now"));
            }                                   // else it may be from before, or of another station
            return false;
        }

        /// The one at `at`. After anything but Written the others are not sent
        void ends(Written::How how, Why why = {})
        {
            results[at].how = how;
            results[at].why = std::move(why);
            request = {};
            sent = reading = false;
            ++at;
            ended = how != Written::How::Written || at == changes.size();
            if (stopped && !ended) {
                ends(Written::How::NotSent, Why(Reason::StoodStill, "the program stood still, and it is not written any more"));
            }
        }
    };
    /// The vehicle has confirmed our value. For a while another one may be a late answer from before: it does not count until
    /// the vehicle has been asked
    struct Settled { Time until; std::optional<Request> request; };

    /// A checkBeforeArm()
    struct Check
    {
        std::function<void(const ArmCheck &)> done;
        ArmCheck result;
        bool ended = false;

        List before;                            ///< `list` when it began
        std::vector<std::string> names;         ///< to ask for. Empty until it has begun
        std::map<std::string, ReadResult> answers;
        bool asks = false;
        size_t waits = 0;                       ///< for so many answers
        int question = 0;                       ///< counts them. An answer to an earlier one does not count
        int rounds = 0;                         ///< of questions since the list was read
        bool loading = false;                   ///< the list is read again
        int loads = 0;                          ///< how often it was
        std::optional<List> wrong;              ///< the list that did not go with the hash, until another one has come
        bool wasWrong = false;
    };

    Status status;
    State saidState = State::None;              ///< by onState()
    Why saidWhy;
    List list;
    /// `list` as it was when the vehicle was lost. What comes after that has been seen by nobody, whoever has the list read again:
    /// checkBeforeArm() compares with this one, until it has been able to say what is another one.
    /// Empty when the link was cut before a whole list had come for the first time: there is nothing to compare with
    std::optional<List> beforeLoss;
    Status ofList;                              ///< what `status` was when `list` came: known, count, missing and hash
    bool whole = false;                         ///< all have come for `list` once. A part that comes later is put into it
    bool ours = false;                          ///< `list` is of the vehicle that is there, and nobody doubts it
    std::string listUid, listFirmware;          ///< of that vehicle, or empty: it has not said it
    std::deque<Read> reads;
    std::deque<Write> writes;                   ///< the first one is being made
    std::map<std::string, Settled> settled;
    std::set<std::string> unsure;               ///< written, and nobody knows whether the vehicle has it: is asked when it can be
    std::vector<Changed> changes;               ///< not said yet
    std::deque<std::shared_ptr<Check>> checks;  ///< the first one is being made. Its reads have it too

    Identity identity;                          ///< whose they are
    std::string firmware;                       ///< of that vehicle
    bool otherFirmware = false;                 ///< it has come back with another one: what was read before is not of this one
    bool wasComplete = false;                   ///< until it was lost: read again when it is the same
    std::optional<uint16_t> countNow;           ///< the vehicle has said after the list that it has another number of them
    Why again;                          ///< why an Outdated list has to be read again, or empty
    bool againSame = false;                     ///< `again` is only that a PX4 was lost: its hash can say that `list` is still right
    Why byItself;                       ///< why the list is being read again without load(), or empty

    std::optional<Time> bootsSince;             ///< the vehicle is still starting
    bool duringBoot = false;                    ///< it was, since load(): values may have changed without a word

    // The load() that is going on
    Phase phase = Phase::Idle;
    int round = 0;
    bool px4 = false;
    List fresh;
    std::set<std::string> outside;              ///< PX4: said meanwhile, and not in its list
    std::set<uint16_t> have;                    ///< indexes
    std::optional<uint32_t> hash;
    bool hashChanged = false;
    bool hashBefore = false;                    ///< `hash` is from before the first one of the list: what changes after it shows
    bool unreadable = false;                    ///< one has come whose type is not known
    bool tooMany = false;
    Time lastNew;                               ///< index, or the beginning of the phase
    int listsMore = 0;                          ///< so often the same list was asked for again
    int listsCame = 0;                          ///< and has come, or a part of it
    int listsSilent = 0;                        ///< the last ones without any answer
    Time heard;                                 ///< when the last one with an index came, also when it is not new
    bool endCame = false;                       ///< the last one of the list, since it was asked for again
    std::optional<Time> pausedSince;            ///< two vehicles have the id
    Request request;                            ///< the one of the list, or of the check
    bool asked = false;                         ///< the check has an answer to wait for
    std::string checkName;
    std::optional<uint16_t> checked;            ///< how many there are, said after the list
    bool gapsDone = false;
    bool resumed = false;                       ///< it was cut, and some of `fresh` had come before
    bool away = false;                          ///< the vehicle is lost now
    int cuts = 0;                               ///< so often it was lost since load() without a whole list
    struct Gap : Request { Time first; };       ///< when it was asked for first
    std::map<uint16_t, Gap> gaps;
    std::optional<std::chrono::duration<double>> answerTime;        ///< PX4: how long the answer to a request for a missing one takes
    std::chrono::duration<double> answerSpread{};
    int notFirst = 0;                           ///< so many answers in a row came only after a second request

    /// How long one is waited for before it is lost. A PX4 answers at once and keeps no queue, so that the time says it. ArduPilot has a
    /// queue: a second request would only take another place in it
    std::chrono::milliseconds lostAfter(const Config &config, const Gap &gap) const
    {
        if (!answerTime || gap.refused > 0) {
            return config.readAgainAfter;
        }
        const auto soon = std::chrono::duration_cast<std::chrono::milliseconds>(*answerTime + 4 * answerSpread);
        return std::min(std::max(soon, config.soonestAgain) * (1 << std::clamp(gap.tries - 1, 0, 8)), config.readAgainAfter);
    }
    /// Not asked for again. The last answer is waited for as long as if there had been the whole time between the requests
    bool gaveUp(const Config &config, const Gap &gap, Time now) const
    {
        return gap.over(config.mostReads) && now - gap.sent >= config.readAgainAfter
            && (gap.refused > 0 || now - gap.first >= config.readAgainAfter * config.mostReads);
    }
    void answered(const Gap &gap, Time now)
    {
        if (!px4 || gap.tries == 0) {
            return;
        }
        if (gap.tries > 1) {                    // nobody knows to which request. Again and again: the link has become slower
            if (++notFirst >= 10) {
                answerTime.reset();
            }
            return;
        }
        notFirst = 0;
        const std::chrono::duration<double> took = now - gap.sent;
        if (!answerTime) {
            answerTime = took;
            answerSpread = took / 2;
        } else {                                // as TCP does (RFC 6298)
            const auto off = took > *answerTime ? took - *answerTime : *answerTime - took;
            answerSpread += (off - answerSpread) / 4;
            *answerTime += (took - *answerTime) / 8;
        }
    }
    Time began;                                 ///< the list
    Time listBegan;                             ///< `began` of `list`
    std::optional<Time> booted;                 ///< by our clock, said after a cut
    Request time;                               ///< to say it

    // The store
    From from = From::Vehicle;                  ///< what load() was asked for
    int storeTries = 0;                         ///< since then
    bool stored = false;                        ///< `fresh` is, or will be, from the store
    bool noLastHash = false;                    ///< PX4 was asked for it in vain
    bool storedWrong = false;                   ///< the vehicle has said something that does not go with it
    std::optional<ParamCache> own;              ///< the list from before the loss, to be used as one from the store is
    std::optional<ParamCache> cache;
    std::map<std::string, Request> uncovered;   ///< have not come yet
    bool keep = false;                          ///< a whole list has come, and has not been given to the store

    /// Requests about single ones, also writes, that the vehicle may still have before it
    size_t outstanding(const Config &config, Time now) const
    {
        const auto open = [&](const Request &one) { return !one.over(config.mostReads) || now - one.sent < config.readAgainAfter; };
        // Of a PX4 only those whose answer may still come: the others wait to be asked for again, and it knows nothing of them
        const auto openGap = [&](const Gap &one) { return px4 ? now - one.sent < lostAfter(config, one) : open(one); };
        return size_t(std::count_if(gaps.begin(), gaps.end(), [&](const auto &gap) { return openGap(gap.second); })
                      + std::count_if(uncovered.begin(), uncovered.end(), [](const auto &one) { return one.second.tries > 0; })
                      + std::count_if(reads.begin(), reads.end(), [&](const Read &read) { return read.request && !read.result; })
                      + std::count_if(settled.begin(), settled.end(), [](const auto &one) { return one.second.request && one.second.request->tries > 0; })
                      + (!writes.empty() && !writes.front().ended && writes.front().request.tries > 0)
                      + (writes.empty() || writes.front().ended ? 0 : std::count_if(writes.front().unlisted.begin(), writes.front().unlisted.end(),
                                                                                    [](const auto &one) { return one.second.request.tries > 0 && !one.second.has; })));
    }
    /// The one of the first write that is not in the list, was asked for and has not been answered, or null
    Write::Unlisted *asksUnlisted(const std::string &name)
    {
        if (writes.empty() || writes.front().ended) {
            return nullptr;
        }
        const auto found = writes.front().unlisted.find(name);
        return found == writes.front().unlisted.end() || found->second.request.tries == 0 || found->second.has ? nullptr : &found->second;
    }
    /// The one that is read before it is written, once the vehicle was asked
    Write *readsFirst(const std::string &name)
    {
        if (writes.empty() || writes.front().ended || !writes.front().first || writes.front().request.tries == 0
            || writes.front().changes.front().name != name) {
            return nullptr;
        }
        return &writes.front();
    }
    /// The write that has been sent and waits for what the vehicle says about this parameter, or null
    Write *waitsFor(const std::string &name)
    {
        if (writes.empty() || writes.front().ended || !writes.front().sent || writes.front().changes[writes.front().at].name != name) {
            return nullptr;
        }
        return &writes.front();
    }
    std::vector<uint16_t> missing() const
    {
        std::vector<uint16_t> indexes;
        for (uint16_t index = 0; index < status.count; ++index) {
            if (!have.contains(index)) {
                indexes.push_back(index);
            }
        }
        return indexes;
    }
    /// Why the list is not finished, also while it is read, or empty. Once or twice can happen
    Why cutOften() const { return cuts >= 3 ? kCutOften : Why(); }
    void ends(State state, Why why = {})
    {
        phase = Phase::Idle;
        if (from == From::CacheOnly && state == State::Incomplete) {
            fresh.clear();                      // nobody knows whether what is in the store is right
            have.clear();
            hash.reset();
        }
        if (state != State::Outdated) {         // else it is read again
            cuts = 0;
        }
        status.state = state;
        status.why = std::move(why);
        status.known = fresh.size();
        status.missing = missing();
        status.old.clear();
        status.hash = hash;
        status.fromCache = stored && !own && state == State::Complete;
        keep = (!stored || own) && state == State::Complete;        // the store may have an older one than `own`
        stored = false;
        gaps.clear();                           // else these two keep the places of read()
        uncovered.clear();
        own.reset();
        cache.reset();
        if (state == State::Incomplete && whole && ours) {
            for (const auto &[name, param] : list) {
                if (tooMany || !fresh.contains(name)) {
                    status.old.insert(name);
                }
            }
            if (!tooMany) {                     // else nobody knows what these names are
                for (const auto &[name, param] : fresh) {
                    list.insert_or_assign(name, param);
                }
            }
            fresh.clear();
            ofList.known = list.size();
            showsList();
        } else if (!fresh.empty()) {
            whole = ours = state != State::Incomplete;
            listUid = identity.uid;
            listFirmware = firmware;
            list = std::exchange(fresh, {});
            listBegan = began;
            ofList = status;
        }
    }
    /// It is of another vehicle or of another firmware
    void dropsList()
    {
        list.clear();
        beforeLoss.reset();
        ofList = {};
        whole = ours = false;
        listUid.clear();
        listFirmware.clear();
    }
    /// The vehicle whose parameters are read, or were read last, has said who it is
    void isKnown()
    {
        if (!whole || identity.uid.empty()) {
            return;
        }
        if (phase == Phase::Idle && ours) {     // it says so after its list has come
            listUid = identity.uid;
            listFirmware = firmware;
        } else if (!listUid.empty() && (listUid != identity.uid || listFirmware != firmware)) {
            dropsList();
        } else if (listUid == identity.uid) {
            ours = true;
        }
    }
    /// What has not ended yet: nothing more of it is sent
    void stopsWrites(Time before)
    {
        for (Write &write : writes) {
            if (write.given > before) {
                continue;                       // given since then, and only tick() has not come yet
            }
            if (!write.ended && !write.sent) {
                write.ends(Written::How::NotSent, Why(Reason::StoodStill, "the program stood still, and it is not written any more"));
            } else if (!write.ended) {
                write.stopped = true;
                if (!write.reading) {
                    write.reading = true;
                    write.request = {};
                }
            }
        }
    }
    void endsWrites(const Why &why)
    {
        for (Write &write : writes) {
            if (!write.ended) {
                if (write.sent && !write.items[write.at].unlisted) {
                    unsure.insert(write.changes[write.at].name);
                }
                write.ends(write.sent ? Written::How::Unknown : Written::How::NotSent, why);
            }
        }
    }
    /// `status` is the one of `list` again
    void showsList()
    {
        status.known = ofList.known;
        status.count = ofList.count;
        status.missing = ofList.missing;
        status.hash = ofList.hash;
    }
    void forgets()                              ///< whose they are. It is asked again
    {
        identity = {};
        firmware.clear();
        otherFirmware = false;
        wasComplete = false;
    }
    void beginRound(Time now)
    {
        ++round;
        phase = Phase::List;
        stored = false;
        begins(now);
    }
    /// From::CacheOnly
    void endsWithoutStore()
    {
        ends(State::Incomplete, Why(Reason::NotInStore, "the store has no list that is surely the one of the vehicle, and the whole one was not to be read"));
    }
    void beginStored(Time now)
    {
        ++storeTries;
        phase = Phase::Stored;
        stored = true;
        begins(now);
        asked = false;
        checked.reset();
        checkName = kHash;
    }
    void begins(Time now)
    {
        answerTime.reset();
        notFirst = listsMore = listsCame = listsSilent = 0;
        fresh.clear();
        outside.clear();
        have.clear();
        gaps.clear();
        uncovered.clear();
        cache.reset();
        hash.reset();
        hashChanged = hashBefore = unreadable = tooMany = gapsDone = resumed = storedWrong = noLastHash = false;
        status.count = 0;
        request = {now, 0};
        lastNew = now;
        began = now;
    }
    void beginCheck()
    {
        phase = Phase::Check;
        asked = noLastHash = false;
        request = {};
        checked.reset();
    }
};

Params::Params(Engine &engine, std::function<Time()> now) : Params(engine, Config(), std::move(now)) {}

Params::Params(Engine &engine, Config config, std::function<Time()> now) : _engine(engine), _config(config), _now(std::move(now))
{
    for (const uint32_t id : {uint32_t(MAVLINK_MSG_ID_PARAM_VALUE), uint32_t(MAVLINK_MSG_ID_PARAM_ERROR), uint32_t(MAVLINK_MSG_ID_AUTOPILOT_VERSION),
                              uint32_t(MAVLINK_MSG_ID_SYSTEM_TIME)}) {
        _listeners.push_back(_engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .messageId = id, .certain = true},
                                            [this](const mavlink_message_t &message, Engine::LinkId) { _received(message); }));
    }
    _listeners.push_back(_engine.listen({.componentId = MAV_COMP_ID_AUTOPILOT1, .messageId = uint32_t(MAVLINK_MSG_ID_HEARTBEAT), .certain = true},
                                        [this](const mavlink_message_t &message, Engine::LinkId) { _heartbeats[message.sysid] = _now(); }));
}

Params::~Params()
{
    for (const int listener : _listeners) {
        _engine.unlisten(listener);
    }
}

bool Params::_send(Request &request, const mavlink_message_t &message) { return request.send(_engine, _now(), message); }

Params::Table &Params::_table(uint8_t systemId)
{
    auto &table = _tables[systemId];
    if (!table) {
        table = std::make_unique<Table>();
    }
    return *table;
}

void Params::load(uint8_t systemId, From from)
{
    _table(systemId).cuts = 0;
    _load(systemId, from, {});
}

/// `byItself`: why, when nobody has asked for it
void Params::_load(uint8_t systemId, From from, Why byItself)
{
    Table &table = _table(systemId);
    table.from = from;
    table.storeTries = 0;
    table.stored = table.keep = false;
    table.gaps.clear();
    table.uncovered.clear();
    table.own.reset();
    table.cache.reset();
    table.byItself = std::move(byItself);
    table.fresh.clear();
    table.have.clear();
    table.hash.reset();
    table.round = 0;
    table.unsure.clear();
    table.pausedSince.reset();
    table.duringBoot = false;
    table.countNow.reset();
    table.again.clear();
    table.againSame = false;
    table.status = {};
    table.status.state = State::Loading;
    table.status.why = table.cutOften();
    table.phase = Table::Phase::Paused;         // tick() sees whether it can begin
}

Params::Status Params::status(uint8_t systemId) const
{
    const auto found = _tables.find(systemId);
    if (found == _tables.end()) {
        return {};
    }
    Status status = found->second->status;
    status.whole = found->second->whole;
    if (status.state != State::Incomplete) {
        status.old.clear();
    }
    if (status.state == State::Loading) {
        status.known = found->second->fresh.size();
    }
    if (status.state == State::Complete && found->second->bootsSince) {
        status.why = kStarting.then(": what it changes meanwhile may be missing");
    }
    return status;
}

Params::List Params::list(uint8_t systemId) const
{
    const auto found = _tables.find(systemId);
    return found == _tables.end() ? List() : found->second->list;
}

std::optional<Params::Param> Params::param(uint8_t systemId, const std::string &name) const
{
    const auto table = _tables.find(systemId);
    if (table == _tables.end()) {
        return {};
    }
    const auto found = table->second->list.find(name);
    return found == table->second->list.end() ? std::nullopt : std::optional(found->second);
}

void Params::read(uint8_t systemId, const std::string &name, std::function<void(const ReadResult &)> done)
{
    Table::Read read{name, std::move(done), {}, {}};
    if (name.empty() || name.size() > kNameLength) {
        read.result = ReadResult{{}, Why(Reason::WrongName, "no parameter can have this name")};
    }
    _table(systemId).reads.push_back(std::move(read));
}

/// In flight a list that was right before the vehicle was lost is not read again, and nobody reads one again that could not be
/// finished. One change must be possible all the same
bool Params::_mayReadFirst(uint8_t systemId, const Table &table, const std::vector<Change> &changes) const
{
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle || !table.whole || !table.ours || changes.size() != 1 || !changes.front().shown) {
        return false;
    }
    return table.status.state == State::Outdated ? bool(vehicle->baseMode & MAV_MODE_FLAG_SAFETY_ARMED)
        : table.status.state == State::Incomplete && table.phase == Table::Phase::Idle;     // else it is about to be read again
}

void Params::write(uint8_t systemId, std::vector<Change> changes, std::function<void(const WriteResult &)> done, When when)
{
    Table &table = _table(systemId);
    Table::Write write;
    for (const Change &change : changes) {
        write.results.push_back({change.name, Written::How::NotSent, {}});
    }
    write.changes = std::move(changes);
    write.done = std::move(done);
    write.when = when;
    if (write.changes.empty()) {
        write.ended = true;
    } else if (_mayReadFirst(systemId, table, write.changes)) {
        write.first.emplace();
    } else if (table.status.state != State::Complete) {
        const State state = table.status.state;
        const auto vehicle = _engine.vehicle(systemId);
        const bool stops = state == State::Loading && !table.byItself.empty() && vehicle
            && vehicle->baseMode & MAV_MODE_FLAG_SAFETY_ARMED;      // the next tick() will say so
        write.ends(Written::How::NotSent, state == State::None ? Why(Reason::NotRead, "the parameters of the vehicle have not been read")
                   : stops ? table.byItself.behind(kNotRight).then(kReadWhenDisarmed)
                   : state == State::Loading ? Why(Reason::BeingRead, "the parameters are being read") : state == State::Outdated ? table.status.why.behind(kNotRight)
                   : table.status.why.behind("the parameters are not all known: "));
    }
    write.given = _now();
    table.writes.push_back(std::move(write));
}

void Params::checkBeforeArm(uint8_t systemId, std::function<void(const ArmCheck &)> done)
{
    auto check = std::make_shared<Table::Check>();
    check->done = std::move(done);
    _table(systemId).checks.push_back(std::move(check));
}

void Params::_received(const mavlink_message_t &message)
{
    if (message.msgid == MAVLINK_MSG_ID_AUTOPILOT_VERSION) {
        _receivedVersion(message);
        return;
    }
    const auto found = _tables.find(message.sysid);
    if (found == _tables.end()) {
        return;
    }
    Table &table = *found->second;
    if (message.msgid == MAVLINK_MSG_ID_SYSTEM_TIME) {
        table.booted = _now() - std::chrono::milliseconds(mavlink_msg_system_time_get_time_boot_ms(&message));
        if (!table.writes.empty() && table.writes.front().first && table.writes.front().first->time.tries > 0) {
            table.writes.front().first->booted = table.booted;
        }
        return;
    }
    if (message.msgid == MAVLINK_MSG_ID_PARAM_ERROR) {
        mavlink_param_error_t values;
        mavlink_msg_param_error_decode(&message, &values);
        const Engine::Config &us = _engine.config();
        if (values.target_system != us.systemId || values.target_component != us.componentId) {
            return;
        }
        // Only by the name. PX4 fills either the name or the index and leaves the other as it finds it in the memory
        const std::string name = nameOf(values.param_id);
        if (const auto text = errorText(values.error)) {
            for (Table::Read &read : table.reads) {
                if (read.request && !read.result && read.name == name) {
                    read.result = ReadResult{{}, *text};
                }
            }
        }
        table.storedWrong = table.storedWrong || table.uncovered.contains(name);
        if (Table::Write *const write = table.readsFirst(name)) {
            if (const auto text = errorText(values.error)) {
                write->ends(Written::How::NotSent, *text);
            }
        }
        if (table.asksUnlisted(name)) {
            if (const auto text = errorText(values.error)) {
                table.writes.front().refuses(name, *text);
            }
        }
        if (Table::Write *const write = table.waitsFor(name)) {
            if (const auto text = refusalText(values.error)) {
                write->ends(Written::How::Refused, *text);
            }
        }
        return;
    }

    mavlink_param_value_t values;
    mavlink_msg_param_value_decode(&message, &values);
    const std::string name = nameOf(values.param_id);
    const uint32_t bits = _MAV_RETURN_uint32_t(&message, 0);        // param_value, never as a float
    const bool loading = table.phase == Table::Phase::List || table.phase == Table::Phase::Check || table.phase == Table::Phase::Gaps
        || table.phase == Table::Phase::Stored || table.phase == Table::Phase::Uncovered
        || (table.phase == Table::Phase::Cut && !table.identity.doubt);
    // With an index it is a late one of the list, which says how many there were
    if ((table.phase == Table::Phase::Check || table.phase == Table::Phase::Stored) && table.asked && name == table.checkName && values.param_index == kNoIndex) {
        table.checked = values.param_count;
    }
    const auto vehicle = _engine.vehicle(message.sysid);
    // ArduPilot repeats in the list, which has an index, how many there were when it began. PX4 counts anew every time
    const bool countsNow = values.param_index == kNoIndex || (vehicle && vehicle->autopilot == MAV_AUTOPILOT_PX4);
    if (table.status.state == State::Complete && countsNow && values.param_count != table.status.count) {
        table.countNow = values.param_count;
    }
    if (vehicle && vehicle->autopilot == MAV_AUTOPILOT_PX4 && name == kHash) {
        if (loading) {
            if (table.phase == Table::Phase::List && table.have.empty()) {
                table.hashBefore = true;        // PX4 sends it before the list. One that comes later proves nothing about what came before it
            } else {
                table.hashChanged = table.hashChanged || (table.hash && *table.hash != bits);
            }
            table.hash = bits;
        }
        for (Table::Read &read : table.reads) {
            if (read.request && !read.result && read.name == name) {
                read.result = ReadResult{Param{values.param_type, {int64_t(bits), true}}, {}};
            }
        }
        return;
    }
    const auto value = decodeParam(_encoding(message.sysid), values.param_type, bits);
    for (Table::Read &read : table.reads) {
        if (read.request && !read.result && read.name == name) {
            read.result = value ? ReadResult{Param{values.param_type, *value}, {}} : ReadResult{{}, Why(Reason::UnknownEncoding, "nobody can say what its number means")};
        }
    }
    std::optional<Param> param;
    if (value) {
        param = Param{values.param_type, *value};
    }
    if (const auto known = table.list.find(name); known != table.list.end() && param && !table.identity.doubt
        && (table.ours || !table.whole)) {      // else it is perhaps the list of another vehicle
        bool ours = false;
        bool late = false;                      // perhaps, and so it says nothing
        if (Table::Write *const write = table.waitsFor(name)) {
            if (write->hears(param->value.value)) {
                ours = true;
                if (table.beforeLoss) {         // whoever has written it knows it
                    table.beforeLoss->insert_or_assign(name, *param);
                }
                table.unsure.erase(name);
                table.settled[name] = {_now() + _config.lateAnswers, {}};
            }
        } else if (const auto settled = table.settled.find(name); settled != table.settled.end()) {
            auto &request = settled->second.request;
            const bool same = param->value.value == known->second.value.value;
            if (!(same && !table.unsure.contains(name)) && !(request && request->tries > 0)) {
                param = known->second;
                request = Request();
                late = true;
            } else {
                request.reset();
                table.unsure.erase(name);
            }
        }
        if (!ours && !loading && !(param->value.value == known->second.value.value)) {
            table.changes.push_back({message.sysid, name, known->second, *param});
        }
        known->second = *param;
        if (!late) {
            table.status.old.erase(name);
        }
        if (Table::Write *const write = table.readsFirst(name); write && !late) {
            write->first->has = param->value.value;
        }
    } else if (known == table.list.end() && !table.identity.doubt) {
        if (Table::Write *const write = table.waitsFor(name); write && param) {
            (void) write->hears(param->value.value);
        } else if (Table::Write::Unlisted *const asked = table.asksUnlisted(name)) {
            if (param) {
                asked->has = param;
            } else {
                table.writes.front().refuses(name, kUnknownEncoding);
            }
        }
    }
    if (!loading) {
        return;
    }
    if (table.stored && table.uncovered.erase(name) > 0 && values.param_index == kNoIndex) {
        table.storedWrong = true;               // PX4 knows it, but it is in its list no more
    } else if (vehicle && vehicle->autopilot == MAV_AUTOPILOT_PX4 && values.param_index == kNoIndex) {
        // Not in the list: somebody has asked for it by its name, or written it
        table.outside.insert(name);
        table.tooMany = table.tooMany || table.fresh.size() + table.outside.size() > _config.mostParams;
        return;
    }
    if (param && table.fresh.size() >= _config.mostParams && !table.fresh.contains(name)) {
        table.tooMany = true;
    } else if (param) {
        table.fresh[name] = *param;
    } else {
        table.unreadable = true;
    }
    if (values.param_index != kNoIndex) {
        table.status.count = values.param_count;
        table.heard = _now();
        table.endCame = table.endCame || values.param_index + 1 == values.param_count;
        if (table.have.insert(values.param_index).second) {
            table.lastNew = _now();
        }
        if (const auto gap = table.gaps.find(values.param_index); gap != table.gaps.end()) {
            table.answered(gap->second, _now());
            table.gaps.erase(gap);
        }
    }
}

void Params::_receivedVersion(const mavlink_message_t &message)
{
    if (const auto vehicle = _engine.vehicle(message.sysid)) {
        _capabilities[message.sysid] = {vehicle->autopilot, mavlink_msg_autopilot_version_get_capabilities(&message)};
    }
    const auto found = _tables.find(message.sysid);
    if (found == _tables.end() || found->second->status.state == State::None) {
        return;
    }
    Table &table = *found->second;
    const bool trusted = !table.identity.doubt;
    const bool same = table.identity.received(message);
    mavlink_autopilot_version_t values;
    mavlink_msg_autopilot_version_decode(&message, &values);
    if (trusted && !table.identity.doubt) {     // the firmware of the vehicle whose parameters these are, and of no other
        table.firmware = firmwareOf(values);
        table.isKnown();
    } else if (same && firmwareOf(values) != table.firmware) {
        table.otherFirmware = true;             // its list begins again, and then it is asked for its firmware again
        table.dropsList();
        if (table.phase == Table::Phase::Idle || table.phase == Table::Phase::Cut) {
            table.showsList();
        }
    }
    if (same && table.status.state == State::Complete) {        // before a tick() has seen that it is back
        table.wasComplete = true;
        table.status.state = State::Outdated;
        table.status.why = Why(Reason::WasLost, "the vehicle was lost, and its parameters may have changed meanwhile");
    }
    if (same && std::exchange(table.wasComplete, false) && table.status.state == State::Outdated) {
        table.again = Why(Reason::WasLost, "the vehicle was lost, and its parameters may have changed meanwhile");
        table.againSame = table.px4 && !table.otherFirmware;
    }
}

/// Asks the vehicle for its number when a list is read, and again when it comes back
void Params::_tickIdentity(uint8_t systemId, Table &table)
{
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle || table.status.state == State::None) {
        return;
    }
    if (vehicle->lost || vehicle->twoAddresses) {
        if (table.whole && !table.beforeLoss) {
            table.beforeLoss = table.list;
        }
        table.identity.lost();
        return;
    }
    if (table.identity.another) {
        if (table.status.state == State::Complete || table.status.state == State::Loading) {
            table.status.state = State::Outdated;       // seen for one tick, so that somebody can say it
            table.status.why = Why(Reason::AnotherVehicle, "another vehicle with this id has come");
            table.phase = Table::Phase::Idle;
            return;
        }
        table.endsWrites(Why(Reason::AnotherVehicle, "another vehicle with this id has come"));      // before the doubt ends: they were for the other one
        table.settled.clear();
        table.dropsList();
        table.forgets();                        // this one is the vehicle from now on
        return _load(systemId, From::Vehicle, Why(Reason::AnotherVehicle, "another vehicle with this id has come"));
    }
    // Not every PARAM_VALUE arrives while ArduPilot starts: what its calibration changes may be missing
    if (vehicle->status == MAV_STATE_BOOT) {
        table.bootsSince = table.bootsSince.value_or(_now());
        table.duringBoot = true;
    } else {
        table.bootsSince.reset();
        if (table.duringBoot && !table.identity.doubt && table.writes.empty()) {
            if (table.status.state != State::Complete && table.status.state != State::Outdated) {
                return _load(systemId, table.from, table.byItself);
            }
            table.duringBoot = false;
            table.status.state = State::Outdated;       // seen for one tick
            table.status.why = table.again = Why(Reason::Started, "the vehicle has started since the list was read");
            table.againSame = false;
            return;
        }
    }
    if (table.countNow && table.status.state == State::Complete) {
        table.status.state = State::Outdated;
        table.status.why = table.again = Why(Reason::OtherCount, "the vehicle has " + std::to_string(*table.countNow)
            + " parameters now, and not " + std::to_string(table.status.count) + " any more");
        table.phase = Table::Phase::Idle;
    } else if (!table.again.empty() && !table.identity.doubt) {
        const bool armed = vehicle->baseMode & MAV_MODE_FLAG_SAFETY_ARMED;
        if (!armed && table.writes.empty()) {
            std::optional<ParamCache> own;
            if (table.againSame) {
                own = ParamCache{table.identity.uid, table.firmware, px4Hash(table.list), table.list};
            }
            _load(systemId, From::Vehicle, table.again);        // not in flight: it takes the link for some time
            table.own = std::move(own);
            return;
        }
        table.status.why = table.again.then(armed ? kReadWhenDisarmed : "");
    }
    if (table.identity.doubt && table.status.state == State::Complete) {
        table.wasComplete = true;
        table.status.state = State::Outdated;
        table.status.why = Why(Reason::NotIdentified, "the vehicle was lost, and it is not known whether this is the same one");
    }
    table.identity.ask(_engine, _now(), systemId, _config.mostReads, _config.readAgainAfter);
}

ParamEncoding Params::_encoding(uint8_t systemId) const
{
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle) {
        return ParamEncoding::Unknown;
    }
    const auto said = _capabilities.find(systemId);
    // Not what another vehicle with this id has said
    const bool same = said != _capabilities.end() && said->second.first == vehicle->autopilot;
    return paramEncoding(vehicle->autopilot, same ? std::optional(said->second.second) : std::nullopt);
}

void Params::tick()
{
    std::vector<std::function<void()>> done;
    const auto saysState = [&](uint8_t systemId, Table &table) {
        if (table.status.state == table.saidState && table.status.why == table.saidWhy) {
            return;
        }
        table.saidState = table.status.state;
        table.saidWhy = table.status.why;
        done.push_back([this, change = StateChange{systemId, table.saidState, table.saidWhy}]() {
            if (_onState) {
                _onState(change);
            }
        });
    };
    // The computer slept, or something held this thread: what the vehicle may already have is read back, and nothing more is written
    const Time at = _now();
    const Time before = std::exchange(_ticked, at).value_or(at);
    const bool stoodStill = at - before >= _config.standstill;
    for (const auto &[systemId, table] : _tables) {
        if (stoodStill) {
            table->stopsWrites(before);
        }
        saysState(systemId, *table);            // of a message or of load(): it may be another one at the end of this tick()
        _tickIdentity(systemId, *table);
        _tickWrites(systemId, *table);
        _tickSettled(systemId, *table);
        _tickCheck(systemId, *table);
        _tickReads(systemId, *table);           // before the many of the list: somebody waits for it
        _tickLoad(systemId, *table);
        _tickStore(*table);
        saysState(systemId, *table);
        for (Changed &change : std::exchange(table->changes, {})) {
            done.push_back([this, change = std::move(change)]() {
                if (_onChanged) {
                    _onChanged(change);
                }
            });
        }
        std::erase_if(table->reads, [&](Table::Read &read) {
            if (!read.result) {
                return false;
            }
            done.push_back([call = std::move(read.done), result = std::move(*read.result)]() { call(result); });
            return true;
        });
        if (!table->checks.empty() && table->checks.front()->ended) {
            done.push_back([check = std::move(table->checks.front())]() { check->done(check->result); });
            table->checks.pop_front();
        }
        std::erase_if(table->writes, [&](Table::Write &write) {
            if (!write.ended) {
                return false;
            }
            done.push_back([call = std::move(write.done), results = std::move(write.results)]() { call(results); });
            return true;
        });
    }
    for (const auto &call : done) {             // may ask for the next one
        call();
    }
}

/// Everything that can be known before anything is sent. Not empty: why it cannot be made
Params::Why Params::_begin(uint8_t systemId, Table &table)
{
    Table::Write &write = table.writes.front();
    // Since it was asked for: the write before it has switched others on. What was read first is right all the same
    if (table.status.state == State::Outdated && !write.first) {
        return table.status.why.behind(kNotRight);
    }
    const ParamEncoding encoding = _encoding(systemId);
    std::set<std::string> names;
    std::vector<Table::Item> items;
    for (; write.at < write.changes.size(); ++write.at) {
        const Change &change = write.changes[write.at];
        const auto listed = table.list.find(change.name);
        const auto unlisted = write.unlisted.find(change.name);
        const bool isListed = listed != table.list.end();
        if (!isListed && (unlisted == write.unlisted.end() || !unlisted->second.has)) {
            return Why(Reason::NoSuchParameter, "the vehicle has no such parameter");
        }
        const Param &known = isListed ? listed->second : *unlisted->second.has;
        if (!names.insert(change.name).second) {
            return Why(Reason::Twice, "it is there twice");
        }
        if (encoding == ParamEncoding::Unknown) {
            return kUnknownEncoding;
        }
        const auto bits = encodeParam(encoding, known.type, change.value);
        const auto value = bits ? decodeParam(encoding, known.type, *bits) : std::nullopt;
        if (!value) {
            return Why(Reason::CannotHold, "the parameter cannot hold exactly this value");
        }
        if (change.shown) {                     // as the parameter holds it: 5 is also 5.0
            const auto shownBits = encodeParam(encoding, known.type, *change.shown);
            const auto shown = shownBits ? decodeParam(encoding, known.type, *shownBits) : std::nullopt;
            if (!shown || !(shown->value == known.value.value)) {
                return Why(Reason::OtherThanShown, "the vehicle has another value than the one that was shown");
            }
        }
        items.push_back({known.type, *bits, value->value, known.value.value, !isListed});
    }
    write.at = 0;
    write.items = std::move(items);
    for (size_t i = 0; i < write.items.size(); ++i) {
        write.results[i].unlisted = write.items[i].unlisted;
    }
    return {};
}

/// Of the first write. False: not known yet, or it has ended
bool Params::_readFirst(uint8_t systemId, Table &table)
{
    using How = Written::How;
    const Time now = _now();
    Table::Write &write = table.writes.front();
    Table::Write::First &first = *write.first;
    const std::string &name = write.changes.front().name;
    if (!table.list.contains(name)) {           // a PX4 may know it all the same: then it is only written with a list that is right
        const auto vehicle = _engine.vehicle(systemId);
        const bool px4 = vehicle && vehicle->autopilot == MAV_AUTOPILOT_PX4;
        write.ends(How::NotSent, Why(Reason::NoSuchParameter, px4 ? "there is no such parameter in the list of the vehicle" : "the vehicle has no such parameter"));
        return false;
    }
    if (first.booted && *first.booted > table.listBegan) {      // a late answer makes it later, never earlier
        write.ends(How::NotSent, Why(Reason::Started, "the vehicle has started since the list was read"));
        return false;
    }
    if (first.has && first.booted) {
        write.request = {};
        return true;
    }
    if (!first.booted && !first.time.waits(now, _config.readAgainAfter)) {
        if (first.time.over(_config.mostWriteReads)) {
            write.ends(How::NotSent, Why(Reason::StartUnknown, "it is not known whether the vehicle has started since the list was read: ").then(first.time.reason()));
            return false;
        }
        (void) _send(first.time, requestMessage(systemId, MAVLINK_MSG_ID_SYSTEM_TIME));
    }
    if (!first.has && !write.request.waits(now, _config.readAgainAfter)) {
        if (write.request.over(_config.mostWriteReads)) {
            write.ends(How::NotSent, saysWhy(write.request));
            return false;
        }
        if (write.request.tries > 0 || table.outstanding(_config, now) < _config.mostOutstanding) {
            (void) _send(write.request, requestRead(systemId, -1, name));
        }
    }
    return false;
}

Params::Why Params::_mayBeArmed(uint8_t systemId) const
{
    const auto vehicle = _engine.vehicle(systemId);
    const auto heartbeat = _heartbeats.find(systemId);
    if (heartbeat == _heartbeats.end() || _now() - heartbeat->second > _config.heartbeatAtMost) {
        return {Reason::MayBeArmed, "its last heartbeat is too old: it may be armed"};
    }
    return vehicle && vehicle->baseMode & MAV_MODE_FLAG_SAFETY_ARMED ? Why(Reason::Armed, "the vehicle is armed") : Why();
}

/// PX4 leaves out of its list what no module has used yet, but answers for it by its name. Of the first write. False: not all are
/// known yet, or it has ended
bool Params::_readUnlisted(uint8_t systemId, Table &table)
{
    const auto vehicle = _engine.vehicle(systemId);
    Table::Write &write = table.writes.front();
    if (!vehicle || vehicle->autopilot != MAV_AUTOPILOT_PX4 || write.first || table.status.state == State::Outdated) {
        return true;                            // _begin() says why
    }
    const Time now = _now();
    bool all = true;
    for (const Change &change : write.changes) {
        const std::string &name = change.name;
        // A name that is too long would be cut off, and be another one. A PX4 that is sent its hash does something else
        if (table.list.contains(name) || name.empty() || name.size() > kNameLength || name == kHash) {
            continue;
        }
        if (Why why = _mayBeArmed(systemId); !why.empty()) {
            write.refuses(name, why.then(". A parameter that is not in its list is only written when it is disarmed"));
            return false;
        }
        Table::Write::Unlisted &one = write.unlisted[name];
        if (one.has) {
            continue;
        }
        all = false;
        if (one.request.waits(now, _config.readAgainAfter)) {
            continue;
        }
        if (one.request.over(_config.mostWriteReads)) {
            write.refuses(name, saysWhy(one.request).then(", and the parameter is not in its list"));
            return false;
        }
        if (one.request.tries > 0 || table.outstanding(_config, now) < _config.mostOutstanding) {
            (void) _send(one.request, requestRead(systemId, -1, name));
        }
    }
    return all;
}

void Params::_tickWrites(uint8_t systemId, Table &table)
{
    using How = Written::How;
    const Time now = _now();
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle || vehicle->lost || vehicle->twoAddresses || table.identity.doubt) {
        return table.endsWrites(!vehicle ? Why(Reason::NoVehicle, "there is no such vehicle") : vehicle->lost ? Why(Reason::Lost, "the vehicle is lost")
                                : vehicle->twoAddresses ? Why(Reason::TwoAddresses, "the vehicle is heard at two addresses") : Why(Reason::NotIdentified, "it may be another vehicle now"));
    }
    const auto next = std::find_if(table.writes.begin(), table.writes.end(), [](const auto &write) { return !write.ended; });
    if (next != table.writes.begin()) {
        return;                                 // the ended ones go first
    }
    if (table.writes.empty()) {
        return;
    }
    Table::Write &write = *next;
    if (write.first && write.items.empty() && !_readFirst(systemId, table)) {
        return;
    }
    if (write.items.empty() && !_readUnlisted(systemId, table)) {
        return;
    }
    if (write.items.empty()) {
        if (Why why = _begin(systemId, table); !why.empty()) {
            return write.ends(How::NotSent, std::move(why));
        }
    }
    if (write.request.waits(now, _config.readAgainAfter)) {
        return;
    }
    if (write.request.tries == 0 && table.outstanding(_config, now) >= _config.mostOutstanding) {
        return;                                 // before the reads that wait too: they are ticked later
    }
    const std::string &name = write.changes[write.at].name;
    const Table::Item &item = write.items[write.at];
    if (!write.reading && write.request.over(_config.mostWrites)) {
        if (!write.sent) {
            return write.ends(How::NotSent, saysWhy(write.request));
        }
        write.reading = true;
        write.request = {};
    }
    if (write.reading && write.request.over(_config.mostWriteReads)) {
        if (!item.unlisted) {                   // else the list is as right as before
            table.unsure.insert(name);
        }
        return write.ends(How::Unknown, saysWhy(write.request).then(": it may have the old value or the new one"));
    }
    if (write.reading) {
        (void) _send(write.request, requestRead(systemId, -1, name));
        return;
    }
    const Why armed = write.when == When::OnlyDisarmed || item.unlisted ? _mayBeArmed(systemId) : Why();
    if (!armed.empty()) {
        if (!write.sent) {
            return write.ends(How::NotSent, armed);
        }
        write.reading = true;                   // it may have come: that is asked, and not sent again
        write.request = {};
        (void) _send(write.request, requestRead(systemId, -1, name));
        return;
    }
    table.settled.erase(name);
    if (_send(write.request, set(systemId, name, item.type, item.bits))) {
        write.sent = true;
    }
}

void Params::_tickSettled(uint8_t systemId, Table &table)
{
    const Time now = _now();
    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle || vehicle->lost || vehicle->twoAddresses || table.identity.doubt) {
        table.settled.clear();
        return;
    }
    if (table.status.state == State::Complete || !table.again.empty()) {        // in flight the list may have to wait, this one not
        for (const std::string &name : table.unsure) {
            if (auto &settled = table.settled[name]; !settled.request) {
                settled = {now, Request()};
            }
        }
    }
    std::erase_if(table.settled, [&](auto &one) {
        auto &request = one.second.request;
        if (!request) {
            return now >= one.second.until;
        }
        if (request->waits(now, _config.readAgainAfter)) {
            return false;
        }
        if (request->over(_config.mostReads)) {
            if (table.unsure.contains(one.first) && table.status.state == State::Complete) {
                table.status.state = State::Outdated;
                table.status.why = table.again = Why(Reason::WriteUnknown, "it is not known whether " + one.first
                    + " has been written: " + request->reason());
                table.againSame = false;
            }
            if (!table.again.empty()) {
                table.unsure.erase(one.first);          // the whole list will tell
            }
            return true;
        }
        if (request->tries == 0 && table.outstanding(_config, now) >= _config.mostOutstanding) {
            return false;
        }
        (void) _send(*request, requestRead(systemId, -1, one.first));
        return false;
    });
}

void Params::_tickReads(uint8_t systemId, Table &table)
{
    const Time now = _now();
    const auto vehicle = _engine.vehicle(systemId);
    for (Table::Read &read : table.reads) {
        if (read.result) {
            continue;
        }
        if (!vehicle || vehicle->lost) {
            read.result = ReadResult{{}, vehicle ? Why(Reason::Lost, "the vehicle is lost") : Why(Reason::NoVehicle, "there is no such vehicle")};
            continue;
        }
        if (read.request && read.request->waits(now, _config.readAgainAfter)) {
            continue;
        }
        if (read.request && read.request->over(_config.mostReads)) {
            read.result = ReadResult{{}, vehicle->twoAddresses ? Why(Reason::TwoAddresses, "the vehicle is heard at two addresses") : saysWhy(*read.request)};
            continue;
        }
        if (!read.request && table.outstanding(_config, now) >= _config.mostOutstanding) {
            continue;
        }
        if (!read.request) {
            read.request.emplace();
        }
        (void) _send(*read.request, requestRead(systemId, -1, read.name));
    }
}

void Params::_tickCheck(uint8_t systemId, Table &table)
{
    if (table.checks.empty()) {
        return;
    }
    const std::shared_ptr<Table::Check> held = table.checks.front();
    Table::Check &check = *held;
    ArmCheck &result = check.result;
    const auto ends = [&](Why why) {
        check.ended = true;
        result.ok = why.empty();
        if (result.ok) {
            table.beforeLoss.reset();           // all of it is said now
        }
        result.why = std::move(why);
        const bool whole = table.status.state == State::Complete;       // what is missing in another one may be there
        for (const auto &[name, before] : check.before) {
            const auto now = table.list.find(name);
            if (now == table.list.end()) {
                if (whole) {
                    result.changed.push_back({name, before, {}, true});
                }
            } else if (!(now->second.value.value == before.value.value)) {
                result.changed.push_back({name, before, now->second, !table.px4 || !itselfInPx4(name)});
            }
        }
        // A PX4 lists a parameter when something in it has looked for it, as its check of a plan does. No value is another one
        // by that, so nobody has to confirm it, unless it is an important one
        if (table.px4 && !check.before.empty()) {
            for (const auto &[name, now] : table.list) {
                if (!check.before.contains(name)) {
                    result.changed.push_back({name, {}, now, kImportantInPx4.contains(name)});
                }
            }
        }
        // ArduPilot: an important one that was not there when it began. The list was read again since
        for (const auto &names : kBeforeArm) {
            const auto absent = std::find(result.absent.begin(), result.absent.end(), names.front());
            const auto now = std::find_if(names.begin(), names.end(), [&](const auto &name) { return table.list.contains(name); });
            if (absent != result.absent.end() && now != names.end()) {
                result.absent.erase(absent);
                result.changed.push_back({*now, {}, table.list.at(*now), true});
            }
        }
        result.confirm = std::any_of(result.changed.begin(), result.changed.end(), [](const auto &one) { return one.confirm; });
        std::sort(result.changed.begin(), result.changed.end(), [](const auto &one, const auto &other) { return one.name < other.name; });
    };
    const auto notChecked = [&](const Why &why) {
        std::string names;
        for (const std::string &name : result.notChecked) {
            names += (names.empty() ? "" : ", ") + name;
        }
        ends(why.behind("could not be checked: " + names + ": "));
    };

    const auto vehicle = _engine.vehicle(systemId);
    if (!vehicle || vehicle->lost || vehicle->twoAddresses) {
        return ends(!vehicle ? Why(Reason::NoVehicle, "there is no such vehicle") : vehicle->lost ? Why(Reason::Lost, "the vehicle is lost") : Why(Reason::TwoAddresses, "the vehicle is heard at two addresses"));
    }
    if (!table.writes.empty()) {
        return ends(Why(Reason::BeingWritten, "parameters are being written"));
    }
    if (table.bootsSince) {
        return ends(kStarting);
    }
    if (table.status.state != State::Complete) {
        // It is right only when the list is, so it waits for one that is read again by itself. Not in flight
        const bool armed = vehicle->baseMode & MAV_MODE_FLAG_SAFETY_ARMED;
        const bool comes = !armed
            && (table.status.state == State::Loading || (table.status.state == State::Outdated && !table.again.empty()));
        if (comes && !check.loading && ++check.loads > _config.mostRounds) {
            return ends(Why(Reason::KeepsChanging, "the parameters keep changing"));
        }
        if (check.names.empty() || !comes) {
            if (check.wrong) {
                result.notChecked = {kHash};
                return notChecked(table.status.why);
            }
            return ends(table.status.state == State::None ? Why(Reason::NotRead, "the parameters of the vehicle have not been read")
                        : table.status.state == State::Loading ? Why(Reason::BeingRead, "the parameters are being read") : table.status.why);
        }
        check.loading = true;
        return;
    }
    if (std::exchange(check.loading, false)) {          // all questions again: these answers may be from before
        check.asks = false;
        check.rounds = 0;
        check.answers.clear();
        if (const auto wrong = std::exchange(check.wrong, {})) {
            for (const auto &[name, before] : *wrong) {
                if (const auto now = table.list.find(name); now != table.list.end() && !(now->second.value.value == before.value.value)) {
                    table.changes.push_back({systemId, name, before, now->second});
                }
            }
        }
    }
    const bool px4 = vehicle->autopilot == MAV_AUTOPILOT_PX4;
    if (check.names.empty()) {
        if (!px4 && vehicle->autopilot != MAV_AUTOPILOT_ARDUPILOTMEGA) {
            return ends(Why(Reason::NothingToCheck, "nobody knows which parameters of this autopilot are important"));
        }
        if (px4) {
            check.names = {kHash};
        }
        for (const auto &names : kBeforeArm) {
            const auto known = std::find_if(names.begin(), names.end(), [&](const auto &name) { return table.list.contains(name); });
            if (px4) {
                break;
            }
            (known != names.end() ? check.names : result.absent).push_back(known != names.end() ? *known : names.front());
        }
        if (check.names.empty()) {
            return ends(Why(Reason::NothingToCheck, "the vehicle has none of the parameters that are important before arming"));
        }
        const auto &before = table.beforeLoss ? *table.beforeLoss : table.list;
        for (const auto &names : kBeforeArm) {          // there now, or before the vehicle was lost, and not both times
            const auto in = [&](const auto &all) {
                return std::find_if(names.begin(), names.end(), [&](const auto &name) { return all.contains(name); });
            };
            if (px4 || !table.beforeLoss) {
                break;
            }
            if (in(before) != names.end() && in(table.list) == names.end()) {
                check.before[*in(before)] = before.at(*in(before));
            } else if (in(before) == names.end() && in(table.list) != names.end()) {
                result.absent.push_back(names.front());         // ends() sees that it is there
            }
        }
        for (const auto &[name, param] : before) {
            if (px4 || std::find(check.names.begin(), check.names.end(), name) != check.names.end()) {
                check.before[name] = param;             // the others of ArduPilot change by themselves, as its counters do
            }
        }
    }
    // A value that may be old, or one that nobody knows whether it was written: the vehicle is being asked
    if (std::any_of(table.settled.begin(), table.settled.end(), [](const auto &one) { return bool(one.second.request); })) {
        return;
    }
    if (!std::exchange(check.asks, true)) {
        ++check.rounds;
        ++check.question;
        check.waits = 0;
        for (const std::string &name : check.names) {
            if (check.answers.contains(name)) {
                continue;
            }
            ++check.waits;
            read(systemId, name, [held, name, question = check.question](const ReadResult &answer) {
                if (question == held->question) {
                    held->answers[name] = answer;
                    --held->waits;
                }
            });
        }
        return;
    }
    if (check.waits > 0) {
        return;
    }

    Why why;
    for (const std::string &name : check.names) {
        const ReadResult &answer = check.answers.at(name);
        if (!answer.param) {
            result.notChecked.push_back(name);
            why = answer.why;
        }
    }
    if (px4 && result.notChecked.empty()) {
        if (std::get<int64_t>(check.answers.at(kHash).param->value.value) == int64_t(px4Hash(table.list))) {
            return ends({});
        }
        if (check.wasWrong) {
            result.notChecked = {kHash};
            return notChecked(Why(Reason::OtherHash, "the vehicle has another hash than its list, also after the list was read again"));
        }
        check.wasWrong = true;
        check.wrong = table.list;
        table.status.state = State::Outdated;
        table.status.why = table.again = Why(Reason::OtherHash, "the vehicle has another hash than its list: something has changed, and nobody has heard of it");
        return;
    }
    if (!px4) {
        // The answer goes into the list too. When it has not, it was a late one from before a write: once more
        std::vector<std::string> late;
        for (const std::string &name : check.names) {
            const auto &param = check.answers.at(name).param;
            const auto has = table.list.find(name);
            if (param && (has == table.list.end() || !(has->second.value.value == param->value.value))) {
                late.push_back(name);
            }
        }
        if (!late.empty() && check.rounds < _config.mostRounds) {
            result.notChecked.clear();
            for (const std::string &name : late) {
                check.answers.erase(name);
            }
            check.asks = false;
            return;
        }
        for (const std::string &name : late) {
            result.notChecked.push_back(name);
            why = Why(Reason::KeepsChanging, "it keeps changing");
        }
    }
    if (!result.notChecked.empty()) {
        return notChecked(why);
    }
    ends({});
}

void Params::_tickLoad(uint8_t systemId, Table &table)
{
    using Phase = Table::Phase;
    const auto vehicle = _engine.vehicle(systemId);
    if (table.phase == Phase::Idle) {
        if (table.status.state == State::Complete && vehicle && vehicle->twoAddresses) {
            table.status.state = State::Outdated;
            table.status.why = Why(Reason::TwoAddresses, "the vehicle was heard at two addresses: it may be another one now");
        }
        return;
    }
    if (vehicle && vehicle->lost && (table.phase != Phase::Paused || !table.byItself.empty())) {
        const int cuts = table.cuts + !std::exchange(table.away, true);
        if (table.stored && table.phase != Phase::Cut) {
            table.begins(_now());               // the vehicle has said nothing of these: list() is the one from before
            table.showsList();
            table.status.state = State::Incomplete;
            table.status.why = Why(Reason::Lost, "the vehicle is lost");
            table.phase = Phase::Cut;
        }
        if (table.phase == Phase::Paused) {     // nothing has come, list() is the one from before and the status too
            table.showsList();
            table.status.state = State::Incomplete;
            table.status.why = Why(Reason::Lost, "the vehicle is lost");
            table.phase = Phase::Cut;
        } else if (table.phase != Phase::Cut) {
            List come = table.fresh;
            table.ends(State::Incomplete, Why(Reason::Lost, "the vehicle is lost"));
            table.fresh = std::move(come);
            table.phase = Phase::Cut;
        }
        table.cuts = cuts;
        if (cuts >= 3) {
            table.status.why = kCutOften.behind("the vehicle is lost: ");
        }
        table.booted.reset();
        table.time = {};
        return;
    }
    if (!vehicle || vehicle->lost) {
        return table.ends(State::Incomplete, vehicle ? Why(Reason::Lost, "the vehicle is lost") : Why(Reason::NoVehicle, "there is no such vehicle"));
    }
    table.away = false;
    const Time now = _now();
    if (vehicle->twoAddresses) {
        table.status.state = State::Loading;
        table.phase = Phase::Paused;
        table.fresh.clear();                    // nobody knows of which one they are
        table.have.clear();
        table.gaps.clear();                     // else these two keep the places of read()
        table.uncovered.clear();
        table.hash.reset();
        table.status.count = 0;
        table.status.missing.clear();
        table.status.hash.reset();
        if (!table.pausedSince) {
            table.pausedSince = now;
        }
        if (now - *table.pausedSince >= _config.pausedAtMost) {
            return table.ends(State::Incomplete, Why(Reason::TwoAddresses, "the vehicle is heard at two addresses"));
        }
        table.status.why = Why(Reason::TwoAddresses, "the vehicle is heard at two addresses: waiting until there is one");
        return;
    }
    if (table.phase == Phase::Cut && table.stored) {
        table.status.state = State::Loading;
        table.status.why = table.cutOften();
        table.phase = Phase::Paused;            // from the beginning: that is little
    }
    if (table.phase == Phase::Cut) {            // is it still the same start of the vehicle?
        if (!table.booted && table.time.tries < _config.mostReads && !table.time.waits(now, _config.readAgainAfter)) {
            (void) _send(table.time, requestMessage(systemId, MAVLINK_MSG_ID_SYSTEM_TIME));
        }
        const auto open = [&](const Request &one) { return one.tries < _config.mostReads || one.waits(now, _config.readAgainAfter); };
        if ((table.identity.doubt && !table.identity.answered && open(table.identity.request)) || (!table.identity.doubt && !table.booted && open(table.time))) {
            return;
        }
        table.status.state = State::Loading;
        table.status.why = table.cutOften();
        if (table.fresh.empty()) {
            table.phase = Phase::Paused;        // from the beginning, and what nobody could answer was no try
            table.round = std::max(0, table.round - 1);
        } else if (table.identity.doubt || table.otherFirmware || !table.booted || *table.booted > table.began) {   // a late answer makes it later, never earlier
            table.phase = Phase::Paused;        // from the beginning
        } else {
            table.phase = Phase::List;          // then the missing ones, each with all its tries
            table.request = {};
            table.gaps.clear();
            table.gapsDone = false;
            table.resumed = true;
            table.lastNew = now;
        }
    }
    if (!table.byItself.empty() && vehicle->baseMode & MAV_MODE_FLAG_SAFETY_ARMED) {
        // Not in flight: it takes the link for some time. What has come may be old when it lands, so then from the beginning
        table.phase = Phase::Paused;
        table.fresh.clear();
        table.have.clear();
        table.gaps.clear();
        table.uncovered.clear();                // else they keep the places of read() until it is disarmed
        table.round = 0;
        table.status.state = State::Outdated;
        table.showsList();
        table.status.why = table.byItself.then(kReadWhenDisarmed);
        return;
    }
    if (table.phase == Phase::Paused) {
        table.status.state = State::Loading;
        table.status.missing.clear();
        table.status.hash.reset();
        if (!table.writes.empty()) {
            return;                             // they were asked for first
        }
        if (table.bootsSince && now - *table.bootsSince < _config.bootAtMost) {
            table.status.why = kStarting;
            return;
        }
        table.status.why = table.cutOften();
        table.px4 = vehicle->autopilot == MAV_AUTOPILOT_PX4;
        if (_encoding(systemId) == ParamEncoding::Unknown) {
            return table.ends(State::Incomplete, kUnknownEncoding);
        }
        table.pausedSince.reset();
        if (table.round >= _config.mostRounds) {
            return table.ends(State::Incomplete, Why(Reason::Interrupted, "the list was interrupted too often"));
        }
        if (table.identity.doubt && !table.whole) {
            table.dropsList();                  // the values of the one that is there would go into it
        }
        table.ours = table.ours && !table.identity.doubt;
        table.forgets();
        if (table.px4 && (table.own || (_store.read && table.from != From::Vehicle)) && table.storeTries < _config.mostRounds) {
            table.beginStored(now);
            return;                             // the vehicle is asked for its number first
        }
        if (table.from == From::CacheOnly) {
            return table.endsWithoutStore();
        }
        table.beginRound(now);
    }
    if (table.stored) {
        if (!_tickStored(systemId, table)) {
            if (table.from == From::CacheOnly) {
                return table.endsWithoutStore();
            }
            table.beginRound(now);
        } else if (table.phase != Phase::Check) {
            return;
        }
    }

    if (table.tooMany) {
        return table.ends(State::Incomplete, Why(Reason::TooManyNames, "more names have come than a vehicle can have parameters"));
    }
    if (table.phase == Phase::List) {
        if (table.have.empty()) {
            if (table.request.waits(now, _config.listAgainAfter)) {
                return;
            }
            if (table.request.over(_config.mostListsUnanswered)) {
                return table.ends(State::Incomplete, saysWhy(table.request).then(": the request for the list"));
            }
            table.status.lists += _send(table.request, requestList(systemId));
            return;
        }
        // PX4 sends a value that has changed with its index too. A few of many are no list: asking for the whole one again is
        // far less than asking for each of the others
        const bool few = table.have.size() <= _config.mostOutstanding && table.have.size() < table.status.count;
        if (few && !table.request.over(_config.mostListsUnanswered)) {
            if (now - std::max(table.lastNew, table.request.sent) >= _config.listAgainAfter) {
                table.have.clear();             // else the new list seems to have reached the place of these
                table.fresh.clear();
                table.resumed = false;
                table.status.lists += _send(table.request, requestList(systemId));
            }
            return;
        }
        if (table.listsMore == 0) {
            if (!table.have.contains(uint16_t(table.status.count - 1)) && now - table.lastNew < _config.quietAfter) {
                return;
            }
        } else if (table.heard <= table.request.sent) {
            if (now - table.request.sent < _config.readAgainAfter) {
                return;
            }
        } else if (!table.endCame && now - table.heard < _config.quietAfter) {
            return;
        }
        // A PX4 sends its list much faster than it can be asked for each one, and most of what is missing comes with it. It sends
        // its hash before every list: what has changed since the first one shows. When a link loses so much, five requests are
        // not always enough for each of many: so it goes on until only few are missing. After a cut the whole one is read later
        // all the same
        const size_t missing = table.missing().size(), count = table.status.count;
        const bool many = table.listsMore == 0 ? missing * 5 > count : missing * 50 > count;
        if (table.listsMore > 0) {
            const bool came = table.heard > table.request.sent;
            table.listsCame += came;
            table.listsSilent = came ? 0 : table.listsSilent + 1;
        }
        if (table.px4 && !table.resumed && many && table.listsCame < _config.mostListsMore && table.listsSilent < _config.mostListsMore) {
            ++table.listsMore;
            table.endCame = false;
            table.status.lists += _send(table.request, requestList(systemId));
            return;
        }
        table.beginCheck();
    }

    if (table.phase == Phase::Gaps) {
        const std::vector<uint16_t> missing = table.missing();
        std::erase_if(table.gaps, [&](const auto &gap) { return gap.first >= table.status.count; });
        const size_t waiting = table.outstanding(_config, now);
        // Not every one of hundreds has to fail five times when the vehicle has fallen silent
        const bool silent = now - table.lastNew >= _config.readAgainAfter * _config.mostReads;
        size_t room = _config.mostOutstanding - std::min(waiting, _config.mostOutstanding);
        bool open = false;
        for (const uint16_t index : missing) {
            const auto gap = table.gaps.find(index);
            if (silent || (gap != table.gaps.end() && table.gaveUp(_config, gap->second, now))) {
                continue;
            }
            open = true;
            const bool isNew = gap == table.gaps.end();
            if (!isNew && (gap->second.over(_config.mostReads) || now - gap->second.sent < table.lostAfter(_config, gap->second))) {
                continue;
            }
            const bool takesRoom = isNew || table.px4;      // else it has kept its place
            if (takesRoom && room == 0) {
                continue;
            }
            room -= takesRoom;
            Table::Gap &one = table.gaps[index];
            if (isNew) {
                one.first = now;
            }
            table.status.reads += _send(one, requestRead(systemId, int16_t(index)));
        }
        if (open) {
            return;
        }
        table.gapsDone = true;
        table.beginCheck();
    }

    // ArduPilot repeats in the whole list how many there were when it began. Only a question after it tells how many there are
    if (!table.checked && (!table.asked || now - table.request.sent >= _config.readAgainAfter)) {
        if (!table.request.over(_config.mostReads)) {
            // Another one each time: the way of this one may be the trouble
            table.checkName = table.px4 || table.fresh.empty()
                ? kHash : std::next(table.fresh.begin(), long(size_t(table.request.tries) % table.fresh.size()))->first;
            table.asked = true;
            table.status.reads += _send(table.request, requestRead(systemId, -1, table.checkName));
            return;
        }
        if (table.stored) {
            return table.from == From::CacheOnly ? table.endsWithoutStore() : table.beginRound(now);
        }
        if (!table.px4 || table.request.refused > 0) {
            return table.ends(State::Incomplete, saysWhy(table.request).then(": it is not known whether these are all"));
        }
        table.checked = table.status.count;     // PX4 counts anew for every message of the list
        table.noLastHash = true;
    }
    if (!table.checked) {
        return;
    }
    const uint16_t count = *table.checked;
    const bool counted = count == table.status.count;
    table.status.count = count;
    if (table.stored) {
        for (uint16_t index = 0; index < count; ++index) {       // none is asked for by its index: it fits, or the whole list
            table.have.insert(index);
        }
    }
    if (table.unreadable) {
        return table.ends(State::Incomplete, Why(Reason::UnknownType, "there are parameters of a type that is not known"));
    }
    // Without the hash from before the list only our own shows whether a value has changed unseen. It is another one also when this
    // PX4 calls others volatile: then the list is read again, and the hash that has just come is the one from before
    const bool unproven = table.px4 && !table.stored && table.hash && !table.hashBefore && *table.hash != px4Hash(table.fresh);
    if (table.fresh.size() == count && !table.hashChanged && !unproven) {
        if (!table.resumed) {
            return table.ends(State::Complete, table.noLastHash
                ? Why(Reason::NotProven, "the last hash of the vehicle did not come: a value may have changed unseen while the list was read") : Why());
        }
        // What changed while it was cut was not heard. The hash of PX4 does not cover all of them, and ArduPilot has none
        table.again = Why(Reason::Cut, "the link was cut while the list was read, and what had come before may have changed meanwhile");
        return table.ends(State::Outdated, table.again);
    }
    if (table.fresh.size() > count || !counted || table.hashChanged || (table.fresh.size() == count && unproven) || table.missing().empty()) {
        if (table.from == From::CacheOnly) {
            return table.endsWithoutStore();
        }
        if (table.round >= _config.mostRounds) {
            return table.ends(State::Incomplete, Why(Reason::KeepsChanging, "the parameters kept changing while they were read"));
        }
        const auto last = table.hash;
        table.beginRound(now);
        table.hash = last;
        table.hashBefore = last.has_value();
        return;
    }
    if (table.gapsDone) {
        return table.ends(State::Incomplete, Why(Reason::SomeMissing, "some parameters did not come"));
    }
    table.phase = Phase::Gaps;
    table.lastNew = now;
}

bool Params::_tickStored(uint8_t systemId, Table &table)
{
    using Phase = Table::Phase;
    const Time now = _now();
    if (table.storedWrong) {
        return false;
    }
    if (table.phase == Phase::Stored) {
        if (!table.identity.answered) {
            return !table.identity.request.over(_config.mostReads) || table.identity.request.waits(now, _config.readAgainAfter);
        }
        if (!table.cache) {
            if (table.own) {
                table.cache = table.own;
            } else {
                const auto text = table.identity.uid.empty() ? std::nullopt : _store.read("px4-" + table.identity.uid);
                table.cache = text ? paramCacheFrom(*text) : std::nullopt;
            }
            // Only what gives this hash: then the names that it does not cover are the right ones too
            if (!table.cache || table.cache->vehicle != table.identity.uid || table.cache->firmware != table.firmware
                || px4Hash(table.cache->list) != table.cache->hash) {
                return false;
            }
            table.request = {};
        }
        if (!table.checked) {
            if (table.request.waits(now, _config.readAgainAfter)) {
                return true;
            }
            if (table.request.over(_config.mostReads)) {
                return false;
            }
            table.asked = true;
            table.status.reads += _send(table.request, requestRead(systemId, -1, kHash));
            return true;
        }
        if (table.hash != table.cache->hash || *table.checked != table.cache->list.size()) {
            return false;
        }
        table.status.count = *table.checked;
        table.fresh = std::move(table.cache->list);
        for (const auto &[name, param] : table.fresh) {
            if (px4Volatile().contains(name)) {
                table.uncovered[name] = {};
            }
        }
        table.phase = Phase::Uncovered;
    }
    if (table.phase == Phase::Uncovered) {
        for (auto &[name, request] : table.uncovered) {
            if (request.waits(now, _config.readAgainAfter)) {
                continue;
            }
            if (request.over(_config.mostReads)) {
                return false;
            }
            if (request.tries == 0 && table.outstanding(_config, now) >= _config.mostOutstanding) {
                continue;
            }
            table.status.reads += _send(request, requestRead(systemId, -1, name));
        }
        if (table.uncovered.empty()) {
            table.beginCheck();
        }
    }
    return true;
}

/// A whole list has come. It is kept only when it gives the hash of the vehicle: then it is right, and so are the names that
/// the hash does not cover
void Params::_tickStore(Table &table)
{
    if (!table.keep || table.status.state != State::Complete || table.identity.uid.empty()) {
        return;
    }
    table.keep = false;
    if (_store.write && table.status.hash == px4Hash(table.list)) {
        _store.write("px4-" + table.identity.uid, paramCacheText({table.identity.uid, table.firmware, *table.status.hash, table.list}));
    }
}

} // namespace dh
