#include "MarkFiles.h"

namespace dh {

struct MarkFiles::Lock {};
MarkFiles::MarkFiles(std::filesystem::path folder) : _folder(std::move(folder)) {}
MarkFiles::~MarkFiles() = default;
std::optional<MissionMarks> MarkFiles::load(const std::string &) { return {}; }
std::string MarkFiles::save(const std::string &, const MissionMarks &) { return {}; }
std::string MarkFiles::fileName(const std::string &) { return {}; }

} // namespace dh
