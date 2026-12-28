#include "ParamValue.h"

#include <bit>
#include <cmath>
#include <limits>

namespace dh {

namespace {

struct Whole
{
    int64_t least;
    int64_t most;
    uint32_t mask;
};

template <typename T>
constexpr Whole wholeOf()
{
    return {std::numeric_limits<T>::min(), std::numeric_limits<T>::max(), uint32_t((uint64_t(1) << (8 * sizeof(T))) - 1)};
}

/// Empty: no whole number, or one that does not fit into the field
std::optional<Whole> whole(uint8_t type)
{
    switch (type) {
    case MAV_PARAM_TYPE_UINT8: return wholeOf<uint8_t>();
    case MAV_PARAM_TYPE_INT8: return wholeOf<int8_t>();
    case MAV_PARAM_TYPE_UINT16: return wholeOf<uint16_t>();
    case MAV_PARAM_TYPE_INT16: return wholeOf<int16_t>();
    case MAV_PARAM_TYPE_UINT32: return wholeOf<uint32_t>();
    case MAV_PARAM_TYPE_INT32: return wholeOf<int32_t>();
    default: return {};
    }
}

/// Empty: it is none, or none of this range
std::optional<int64_t> asWhole(float value, const Whole &range)
{
    const double wide = value;                  // holds every whole number of 32 bits
    if (!std::isfinite(wide) || wide != std::trunc(wide) || wide < double(range.least) || wide > double(range.most)) {
        return {};
    }
    return int64_t(wide);
}

constexpr int64_t kExactBelow = int64_t(1) << std::numeric_limits<float>::digits;

} // namespace

ParamEncoding paramEncoding(uint8_t autopilot, std::optional<uint64_t> capabilities)
{
    const bool bytes = capabilities && (*capabilities & MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_BYTEWISE);
    const bool cast = capabilities && (*capabilities & MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_C_CAST);
    switch (autopilot) {
    case MAV_AUTOPILOT_PX4: return cast ? ParamEncoding::Unknown : ParamEncoding::Bytes;
    case MAV_AUTOPILOT_ARDUPILOTMEGA: return bytes ? ParamEncoding::Unknown : ParamEncoding::Cast;
    default: return bytes == cast ? ParamEncoding::Unknown : bytes ? ParamEncoding::Bytes : ParamEncoding::Cast;
    }
}

std::optional<ParamValue> decodeParam(ParamEncoding encoding, uint8_t type, uint32_t bits)
{
    const auto range = whole(type);
    if (encoding == ParamEncoding::Unknown || (!range && type != MAV_PARAM_TYPE_REAL32)) {
        return {};
    }
    if (!range) {
        return ParamValue{std::bit_cast<float>(bits), true};
    }
    if (encoding == ParamEncoding::Bytes) {
        const int64_t number = bits & range->mask;
        return ParamValue{number > range->most ? number - int64_t(range->mask) - 1 : number, true};
    }
    const float value = std::bit_cast<float>(bits);
    const auto number = asWhole(value, *range);
    if (!number) {
        return ParamValue{value, false};
    }
    return ParamValue{*number, *number < kExactBelow && *number > -kExactBelow};
}

std::optional<uint32_t> encodeParam(ParamEncoding encoding, uint8_t type, const std::variant<int64_t, float> &value)
{
    const auto range = whole(type);
    if (encoding == ParamEncoding::Unknown || (!range && type != MAV_PARAM_TYPE_REAL32)) {
        return {};
    }
    const float *const real = std::get_if<float>(&value);
    if (!range && real) {
        return std::isfinite(*real) ? std::optional(std::bit_cast<uint32_t>(*real)) : std::nullopt;
    }
    const std::optional<int64_t> number = real ? asWhole(*real, *range) : std::get<int64_t>(value);
    if (!number || (range && (*number < range->least || *number > range->most))) {
        return {};
    }
    if (range && encoding == ParamEncoding::Bytes) {
        return uint32_t(*number) & range->mask;
    }
    if (*number > (int64_t(1) << 32) || *number < -(int64_t(1) << 32)) {        // the way back would not be defined at the edge
        return {};
    }
    const float sent = float(*number);
    return int64_t(sent) == *number ? std::optional(std::bit_cast<uint32_t>(sent)) : std::nullopt;
}

} // namespace dh
