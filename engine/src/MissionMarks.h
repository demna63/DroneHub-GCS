#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "MissionItem.h"

namespace dh {

/// What is known about one part of the plan in a vehicle, beyond what can be read from it. It outlives the program: ArduPilot
/// keeps a mission that was uploaded only in part, and does not say so
struct MissionMark
{
    enum class State : uint8_t {
        None,           ///< nothing: a plan that is there is not verified
        Uploading,      ///< Something was sent, and it is not known what is there. Until a reading has shown that it is the old or the new one
        Untrusted,      ///< neither the old plan nor the new one is there. Only an upload that is confirmed ends that
        Verified,       ///< the plan with this `print` was confirmed
    };
    State state = State::None;
    std::optional<uint32_t> print;      ///< missionId() of the items as they were read. Uploading: of the old ones, when they were known
    bool wasVerified = false;           ///< Uploading: the old ones were
    MissionItems sent;                  ///< Uploading, or changesUnknown: the new ones, as the user counts
    std::vector<MissionDifference> changed;     ///< by the vehicle, to be shown until it is armed
    bool changesUnknown = false;        ///< it is uploaded, but could not be read afterwards
    bool recheckFailed = false;         ///< it could not be read before arming
};
using MissionMarks = std::array<MissionMark, kMissionParts.size()>;

/// Keeps the marks by the number of the hardware (Identity::uid). Missions itself touches no file
class MissionMarkStore
{
public:
    virtual ~MissionMarkStore() = default;
    /// Why nothing can be written at all, for example because another program uses it. Empty: it can
    virtual std::string problem() const = 0;
    /// Empty when there is none, or none that can be read
    virtual std::optional<MissionMarks> load(const std::string &uid) = 0;
    /// It is on the disk when this returns. Otherwise why not
    virtual std::string save(const std::string &uid, const MissionMarks &marks) = 0;
};

} // namespace dh
