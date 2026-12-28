#pragma once

#include <cstdint>
#include <optional>
#include <variant>

#include "Messages.h"

namespace dh {

/// How a whole number travels in the float field of PARAM_VALUE and PARAM_SET. It depends on the autopilot, not on the message
enum class ParamEncoding {
    Unknown,
    Bytes,      ///< PX4: the bytes of the number stand in the place of the float
    Cast,       ///< ArduPilot: the number as a float
};

/// `capabilities`: of AUTOPILOT_VERSION, when it has come. Unknown also when they contradict what is known of the autopilot:
/// with the wrong one every whole number would be written as nonsense
ParamEncoding paramEncoding(uint8_t autopilot, std::optional<uint64_t> capabilities = {});

struct ParamValue
{
    std::variant<int64_t, float> value{int64_t(0)};
    /// False: the vehicle may have another number. From 2^24 on a float cannot hold every whole number, so it has been rounded
    bool exact = true;
};

/// type: MAV_PARAM_TYPE. bits: the four bytes of the field, never as a float: some whole numbers look like a NaN, and a copy
/// of one may come out changed. Empty: nobody can say what it means
std::optional<ParamValue> decodeParam(ParamEncoding encoding, uint8_t type, uint32_t bits);

/// Empty: the parameter cannot hold exactly this
std::optional<uint32_t> encodeParam(ParamEncoding encoding, uint8_t type, const std::variant<int64_t, float> &value);

} // namespace dh
