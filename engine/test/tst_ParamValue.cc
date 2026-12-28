#include <doctest.h>

#include <bit>
#include <limits>

#include "ParamValue.h"

using dh::ParamEncoding;
using Value = std::variant<int64_t, float>;

namespace {
uint32_t bits(float value) { return std::bit_cast<uint32_t>(value); }
Value whole(int64_t value) { return value; }

void bothWays(ParamEncoding encoding, uint8_t type, const Value &value, uint32_t wire)
{
    CAPTURE(int(type));
    CAPTURE(wire);
    const auto read = dh::decodeParam(encoding, type, wire);
    REQUIRE(read);
    CHECK(read->value == value);
    CHECK(read->exact);
    const auto written = dh::encodeParam(encoding, type, value);
    REQUIRE(written);
    CHECK(*written == wire);
}
} // namespace

TEST_CASE("PX4: a whole number travels as its bytes, also one that a float cannot hold")
{
    for (const int32_t number : {0, 1, -1, 5200, -1062731519, -1234567891, std::numeric_limits<int32_t>::max(), std::numeric_limits<int32_t>::min()}) {
        bothWays(ParamEncoding::Bytes, MAV_PARAM_TYPE_INT32, whole(number), uint32_t(number));
    }
    bothWays(ParamEncoding::Bytes, MAV_PARAM_TYPE_UINT32, whole(4000000000), 4000000000u);
    bothWays(ParamEncoding::Bytes, MAV_PARAM_TYPE_INT8, whole(-1), 0x000000FF);
    bothWays(ParamEncoding::Bytes, MAV_PARAM_TYPE_REAL32, 0.0041f, bits(0.0041f));
}

TEST_CASE("PX4: whole numbers whose bytes look like a NaN do not change")
{
    for (const uint32_t wire : {0x7F800001u, 0x7FC00001u, 0xFF800001u, 0xFFFFFFFFu}) {       // signalling ones too
        bothWays(ParamEncoding::Bytes, MAV_PARAM_TYPE_INT32, whole(int32_t(wire)), wire);
    }
}

TEST_CASE("ArduPilot: a whole number travels as a float of the same value")
{
    bothWays(ParamEncoding::Cast, MAV_PARAM_TYPE_INT8, whole(-1), bits(-1.f));
    bothWays(ParamEncoding::Cast, MAV_PARAM_TYPE_INT16, whole(1910), bits(1910.f));
    bothWays(ParamEncoding::Cast, MAV_PARAM_TYPE_INT32, whole(123078), bits(123078.f));
    bothWays(ParamEncoding::Cast, MAV_PARAM_TYPE_INT32, whole((1 << 24) - 1), bits(16777215.f));
    bothWays(ParamEncoding::Cast, MAV_PARAM_TYPE_REAL32, -0.015f, bits(-0.015f));
}

TEST_CASE("ArduPilot: from 2^24 on nobody knows which whole number it was")
{
    const auto read = dh::decodeParam(ParamEncoding::Cast, MAV_PARAM_TYPE_INT32, bits(16777216.f));      // 16777217 looks the same
    REQUIRE(read);
    CHECK(read->value == whole(16777216));
    CHECK_FALSE(read->exact);
    CHECK_FALSE(dh::encodeParam(ParamEncoding::Cast, MAV_PARAM_TYPE_INT32, whole(16777217)));
    CHECK(dh::encodeParam(ParamEncoding::Cast, MAV_PARAM_TYPE_INT32, whole(16777218)) == bits(16777218.f));
}

TEST_CASE("ArduPilot: what no whole number can be is shown as it came, and not as exact")
{
    for (const float strange : {1.5f, 3e9f, std::numeric_limits<float>::infinity()}) {
        CAPTURE(strange);
        const auto read = dh::decodeParam(ParamEncoding::Cast, MAV_PARAM_TYPE_INT32, bits(strange));
        REQUIRE(read);
        CHECK(read->value == Value(strange));
        CHECK_FALSE(read->exact);
    }
}

TEST_CASE("a parameter gets only what it can hold")
{
    for (const auto encoding : {ParamEncoding::Bytes, ParamEncoding::Cast}) {
        CAPTURE(int(encoding));
        CHECK_FALSE(dh::encodeParam(encoding, MAV_PARAM_TYPE_INT8, whole(128)));
        CHECK_FALSE(dh::encodeParam(encoding, MAV_PARAM_TYPE_INT16, whole(-32769)));
        CHECK_FALSE(dh::encodeParam(encoding, MAV_PARAM_TYPE_INT32, whole(int64_t(1) << 31)));
        CHECK_FALSE(dh::encodeParam(encoding, MAV_PARAM_TYPE_INT32, 1501.5f));
        CHECK(dh::encodeParam(encoding, MAV_PARAM_TYPE_INT16, 1501.f) == dh::encodeParam(encoding, MAV_PARAM_TYPE_INT16, whole(1501)));
        CHECK(dh::encodeParam(encoding, MAV_PARAM_TYPE_INT16, 1501.f));
        CHECK(dh::encodeParam(encoding, MAV_PARAM_TYPE_REAL32, whole(3)) == bits(3.f));
        CHECK_FALSE(dh::encodeParam(encoding, MAV_PARAM_TYPE_REAL32, whole(16777217)));
        CHECK_FALSE(dh::encodeParam(encoding, MAV_PARAM_TYPE_REAL32, std::numeric_limits<float>::quiet_NaN()));     // PX4 would take it
        CHECK_FALSE(dh::encodeParam(encoding, MAV_PARAM_TYPE_REAL32, std::numeric_limits<float>::infinity()));
        for (const uint8_t type : {MAV_PARAM_TYPE_INT64, MAV_PARAM_TYPE_REAL64}) {      // do not fit into the field
            CHECK_FALSE(dh::encodeParam(encoding, type, whole(1)));
            CHECK_FALSE(dh::decodeParam(encoding, type, 1));
        }
    }
}

TEST_CASE("the encoding is the one of the autopilot, and unknown when there is a doubt")
{
    constexpr uint64_t bytes = MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_BYTEWISE, cast = MAV_PROTOCOL_CAPABILITY_PARAM_ENCODE_C_CAST;
    CHECK(dh::paramEncoding(MAV_AUTOPILOT_PX4) == ParamEncoding::Bytes);
    CHECK(dh::paramEncoding(MAV_AUTOPILOT_PX4, bytes) == ParamEncoding::Bytes);
    CHECK(dh::paramEncoding(MAV_AUTOPILOT_ARDUPILOTMEGA) == ParamEncoding::Cast);
    CHECK(dh::paramEncoding(MAV_AUTOPILOT_ARDUPILOTMEGA, 0) == ParamEncoding::Cast);     // 4.7.3 names neither
    CHECK(dh::paramEncoding(MAV_AUTOPILOT_GENERIC) == ParamEncoding::Unknown);
    CHECK(dh::paramEncoding(MAV_AUTOPILOT_GENERIC, cast) == ParamEncoding::Cast);
    CHECK(dh::paramEncoding(MAV_AUTOPILOT_GENERIC, bytes) == ParamEncoding::Bytes);
    CHECK(dh::paramEncoding(MAV_AUTOPILOT_GENERIC, bytes | cast) == ParamEncoding::Unknown);
    CHECK(dh::paramEncoding(MAV_AUTOPILOT_PX4, cast) == ParamEncoding::Unknown);
    CHECK(dh::paramEncoding(MAV_AUTOPILOT_ARDUPILOTMEGA, bytes) == ParamEncoding::Unknown);
    CHECK_FALSE(dh::decodeParam(ParamEncoding::Unknown, MAV_PARAM_TYPE_INT32, 1));
    CHECK_FALSE(dh::encodeParam(ParamEncoding::Unknown, MAV_PARAM_TYPE_REAL32, 1.f));
}
