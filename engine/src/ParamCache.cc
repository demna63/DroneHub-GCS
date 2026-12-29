#include "ParamCache.h"

namespace dh {

const std::set<std::string> &px4Volatile()
{
    static const std::set<std::string> names;
    return names;
}

uint32_t px4Hash(const Params::List &, const std::set<std::string> &)
{
    return 0;
}

std::string paramCacheText(const ParamCache &)
{
    return {};
}

std::optional<ParamCache> paramCacheFrom(const std::string &)
{
    return {};
}

} // namespace dh
