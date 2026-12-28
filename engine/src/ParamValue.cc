#include "ParamValue.h"

namespace dh {

ParamEncoding paramEncoding(uint8_t, std::optional<uint64_t>)
{
    return ParamEncoding::Unknown;
}

std::optional<ParamValue> decodeParam(ParamEncoding, uint8_t, uint32_t)
{
    return {};
}

std::optional<uint32_t> encodeParam(ParamEncoding, uint8_t, const std::variant<int64_t, float> &)
{
    return {};
}

} // namespace dh
