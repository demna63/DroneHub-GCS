#pragma once

#include <optional>
#include <set>
#include <string>

#include "Params.h"

namespace dh {

/// All parameters that a PX4 has had, to be used again while its _HASH_CHECK is the same. ArduPilot has no such number
struct ParamCache
{
    std::string vehicle;            ///< the number of its hardware, as hexadecimal digits
    std::string firmware;           ///< version and git hash: a parameter may have another type in another one
    uint32_t hash = 0;
    Params::List list;
};

/// The parameters that PX4 calls volatile (its metadata, 1.18.0). Its hash does not cover them, and MAVLink does not say which
/// they are. Whether they are the ones of this vehicle shows in px4Hash(): with another set it is another number
const std::set<std::string> &px4Volatile();

/// What PX4 answers for _HASH_CHECK when it has these parameters
uint32_t px4Hash(const Params::List &list, const std::set<std::string> &notCovered = px4Volatile());

/// For a file. Empty from paramCacheFrom(): not whole, or not written by paramCacheText()
std::string paramCacheText(const ParamCache &cache);
std::optional<ParamCache> paramCacheFrom(const std::string &text);

} // namespace dh
