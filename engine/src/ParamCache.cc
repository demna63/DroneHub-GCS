#include "ParamCache.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cstdio>
#include <sstream>

namespace dh {

namespace {

const std::string kFirstLine = "DroneHub PX4 parameters 1";
const std::string kLastLine = "crc ";
constexpr size_t kMostParams = 10000;

/// As PX4 makes it: from zero, and nothing is turned round at the end
uint32_t crc32(uint32_t crc, const char *data, size_t size)
{
    for (size_t i = 0; i < size; ++i) {
        crc ^= uint8_t(data[i]);
        for (int bit = 0; bit < 8; ++bit) {
            crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0u);
        }
    }
    return crc;
}

/// PX4 has only int32 and float
uint32_t bitsOf(const ParamValue &value)
{
    const auto *const whole = std::get_if<int64_t>(&value.value);
    return whole ? uint32_t(*whole) : std::bit_cast<uint32_t>(std::get<float>(value.value));
}

std::string hex(uint32_t number)
{
    char text[9];
    (void) std::snprintf(text, sizeof(text), "%08x", unsigned(number));
    return text;
}

/// The whole text, and nothing else
std::optional<uint32_t> number(const std::string &text, int base)
{
    uint32_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    return error == std::errc() && end == text.data() + text.size() ? std::optional(value) : std::nullopt;
}

/// "name value" -> value
std::optional<std::string> after(const std::string &name, std::istream &lines)
{
    std::string line;
    return std::getline(lines, line) && line.starts_with(name + " ") ? std::optional(line.substr(name.size() + 1)) : std::nullopt;
}

} // namespace

const std::set<std::string> &px4Volatile()
{
    static const std::set<std::string> names{
        "CAL_ACC0_XOFF", "CAL_ACC0_XSCALE", "CAL_ACC0_YOFF", "CAL_ACC0_YSCALE", "CAL_ACC0_ZOFF", "CAL_ACC0_ZSCALE",
        "CAL_ACC1_XOFF", "CAL_ACC1_XSCALE", "CAL_ACC1_YOFF", "CAL_ACC1_YSCALE", "CAL_ACC1_ZOFF", "CAL_ACC1_ZSCALE",
        "CAL_ACC2_XOFF", "CAL_ACC2_XSCALE", "CAL_ACC2_YOFF", "CAL_ACC2_YSCALE", "CAL_ACC2_ZOFF", "CAL_ACC2_ZSCALE",
        "CAL_ACC3_XOFF", "CAL_ACC3_XSCALE", "CAL_ACC3_YOFF", "CAL_ACC3_YSCALE", "CAL_ACC3_ZOFF", "CAL_ACC3_ZSCALE",
        "CAL_BARO0_OFF", "CAL_BARO1_OFF", "CAL_BARO2_OFF", "CAL_BARO3_OFF", "CAL_GYRO0_XOFF", "CAL_GYRO0_YOFF",
        "CAL_GYRO0_ZOFF", "CAL_GYRO1_XOFF", "CAL_GYRO1_YOFF", "CAL_GYRO1_ZOFF", "CAL_GYRO2_XOFF", "CAL_GYRO2_YOFF",
        "CAL_GYRO2_ZOFF", "CAL_GYRO3_XOFF", "CAL_GYRO3_YOFF", "CAL_GYRO3_ZOFF", "CAL_MAG0_XCOMP", "CAL_MAG0_XODIAG",
        "CAL_MAG0_XOFF", "CAL_MAG0_XSCALE", "CAL_MAG0_YCOMP", "CAL_MAG0_YODIAG", "CAL_MAG0_YOFF", "CAL_MAG0_YSCALE",
        "CAL_MAG0_ZCOMP", "CAL_MAG0_ZODIAG", "CAL_MAG0_ZOFF", "CAL_MAG0_ZSCALE", "CAL_MAG1_XCOMP", "CAL_MAG1_XODIAG",
        "CAL_MAG1_XOFF", "CAL_MAG1_XSCALE", "CAL_MAG1_YCOMP", "CAL_MAG1_YODIAG", "CAL_MAG1_YOFF", "CAL_MAG1_YSCALE",
        "CAL_MAG1_ZCOMP", "CAL_MAG1_ZODIAG", "CAL_MAG1_ZOFF", "CAL_MAG1_ZSCALE", "CAL_MAG2_XCOMP", "CAL_MAG2_XODIAG",
        "CAL_MAG2_XOFF", "CAL_MAG2_XSCALE", "CAL_MAG2_YCOMP", "CAL_MAG2_YODIAG", "CAL_MAG2_YOFF", "CAL_MAG2_YSCALE",
        "CAL_MAG2_ZCOMP", "CAL_MAG2_ZODIAG", "CAL_MAG2_ZOFF", "CAL_MAG2_ZSCALE", "CAL_MAG3_XCOMP", "CAL_MAG3_XODIAG",
        "CAL_MAG3_XOFF", "CAL_MAG3_XSCALE", "CAL_MAG3_YCOMP", "CAL_MAG3_YODIAG", "CAL_MAG3_YOFF", "CAL_MAG3_YSCALE",
        "CAL_MAG3_ZCOMP", "CAL_MAG3_ZODIAG", "CAL_MAG3_ZOFF", "CAL_MAG3_ZSCALE", "COM_FLIGHT_UUID", "COM_MODE0_HASH",
        "COM_MODE1_HASH", "COM_MODE2_HASH", "COM_MODE3_HASH", "COM_MODE4_HASH", "COM_MODE5_HASH", "COM_MODE6_HASH",
        "COM_MODE7_HASH", "EKF2_MAG_DECL", "LND_FLIGHT_T_HI", "LND_FLIGHT_T_LO", "SENS_DPRES_OFF"
    };
    return names;
}

uint32_t px4Hash(const Params::List &list, const std::set<std::string> &notCovered)
{
    uint32_t crc = 0;
    for (const auto &[name, param] : list) {
        if (!notCovered.contains(name)) {
            const uint32_t bits = bitsOf(param.value);
            const char bytes[] = {char(bits), char(bits >> 8), char(bits >> 16), char(bits >> 24)};
            crc = crc32(crc32(crc, name.data(), name.size()), bytes, sizeof(bytes));
        }
    }
    return crc;
}

std::string paramCacheText(const ParamCache &cache)
{
    std::string text = kFirstLine + "\nvehicle " + cache.vehicle + "\nfirmware " + cache.firmware + "\nhash " + hex(cache.hash)
        + "\ncount " + std::to_string(cache.list.size()) + "\n";
    for (const auto &[name, param] : cache.list) {
        text += std::to_string(param.type) + " " + hex(bitsOf(param.value)) + " " + name + "\n";
    }
    return text + kLastLine + hex(crc32(0, text.data(), text.size())) + "\n";
}

std::optional<ParamCache> paramCacheFrom(const std::string &text)
{
    const size_t end = text.size() - std::min(text.size(), kLastLine.size() + 9);
    if (text.substr(end) != kLastLine + hex(crc32(0, text.data(), end)) + "\n") {
        return {};
    }
    std::istringstream lines(text.substr(0, end));
    std::string line;
    if (!std::getline(lines, line) || line != kFirstLine) {
        return {};
    }
    const auto vehicle = after("vehicle", lines), firmware = after("firmware", lines), hash = after("hash", lines), count = after("count", lines);
    const auto hashNumber = hash ? number(*hash, 16) : std::nullopt, countNumber = count ? number(*count, 10) : std::nullopt;
    if (!vehicle || !firmware || !hashNumber || !countNumber || *countNumber > kMostParams) {
        return {};
    }
    ParamCache cache{*vehicle, *firmware, *hashNumber, {}};
    while (std::getline(lines, line)) {
        const size_t first = line.find(' '), second = first == std::string::npos ? first : line.find(' ', first + 1);
        if (second == std::string::npos) {
            return {};
        }
        const auto type = number(line.substr(0, first), 10), bits = number(line.substr(first + 1, second - first - 1), 16);
        const auto value = type && *type <= 255 && bits ? decodeParam(ParamEncoding::Bytes, uint8_t(*type), *bits) : std::nullopt;
        if (!value) {
            return {};
        }
        cache.list[line.substr(second + 1)] = {uint8_t(*type), *value};
    }
    return cache.list.size() == *countNumber ? std::optional(std::move(cache)) : std::nullopt;
}

} // namespace dh
