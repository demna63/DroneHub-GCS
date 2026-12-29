#include "MarkFiles.h"

#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace dh {

namespace {

constexpr int kVersion = 1;

std::string lastError()
{
#ifdef _WIN32
    return std::system_category().message(int(GetLastError()));
#else
    return std::generic_category().message(errno);
#endif
}

/// FNV-1a: against a damaged file, not against somebody
std::string checksum(const std::string &text)
{
    uint64_t sum = 14695981039346656037u;
    for (const char byte : text) {
        sum = (sum ^ uint8_t(byte)) * 1099511628211u;
    }
    char hex[17];
    (void) std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(sum));
    return hex;
}

/// As bits: JSON has no NaN, and nothing may be rounded
uint32_t bits(float value) { return std::bit_cast<uint32_t>(value); }
float number(const json &value) { return std::bit_cast<float>(value.get<uint32_t>()); }

json toJson(const MissionMark &mark)
{
    json sent = json::array(), changed = json::array();
    for (const MissionItem &item : mark.sent) {
        sent.push_back({item.command, item.frame, item.autocontinue, bits(item.params[0]), bits(item.params[1]), bits(item.params[2]),
                        bits(item.params[3]), item.x, item.y, bits(item.z)});
    }
    for (const MissionDifference &one : mark.changed) {
        changed.push_back({one.item, one.field, bits(one.sent), bits(one.has)});
    }
    return {{"state", int(mark.state)}, {"print", mark.print ? json(*mark.print) : json()}, {"was_verified", mark.wasVerified},
            {"sent", sent}, {"changed", changed}, {"changes_unknown", mark.changesUnknown}, {"recheck_failed", mark.recheckFailed}};
}

/// Throws when something is missing or of another type
MissionMark fromJson(const json &from)
{
    MissionMark mark;
    const int state = from.at("state").get<int>();
    if (state < 0 || state > int(MissionMark::State::Verified)) {
        throw std::out_of_range("state");
    }
    mark.state = MissionMark::State(state);
    if (!from.at("print").is_null()) {
        mark.print = from.at("print").get<uint32_t>();
    }
    mark.wasVerified = from.at("was_verified").get<bool>();
    mark.changesUnknown = from.at("changes_unknown").get<bool>();
    mark.recheckFailed = from.at("recheck_failed").get<bool>();
    for (const json &one : from.at("sent")) {
        MissionItem item;
        item.command = one.at(0).get<uint16_t>();
        item.frame = one.at(1).get<uint8_t>();
        item.autocontinue = one.at(2).get<uint8_t>();
        for (size_t i = 0; i < item.params.size(); ++i) {
            item.params[i] = number(one.at(3 + i));
        }
        item.x = one.at(7).get<int32_t>();
        item.y = one.at(8).get<int32_t>();
        item.z = number(one.at(9));
        mark.sent.push_back(item);
    }
    for (const json &one : from.at("changed")) {
        mark.changed.push_back({one.at(0).get<int>(), one.at(1).get<std::string>(), number(one.at(2)), number(one.at(3))});
    }
    return mark;
}

/// Empty when it is on the disk under this name
std::string writeWhole(const fs::path &path, const std::string &content)
{
    fs::path half = path;
    half += ".new";
#ifdef _WIN32
    const HANDLE file = CreateFileW(half.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return lastError();
    }
    DWORD written = 0;
    std::string why;
    if (!WriteFile(file, content.data(), DWORD(content.size()), &written, nullptr) || written != content.size() || !FlushFileBuffers(file)) {
        why = lastError();
    }
    CloseHandle(file);
    if (why.empty() && !MoveFileExW(half.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        why = lastError();
    }
    if (!why.empty()) {
        DeleteFileW(half.c_str());
    }
    return why;
#else
    const int file = ::open(half.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (file < 0) {
        return lastError();
    }
    std::string why;
    for (size_t at = 0; at < content.size() && why.empty();) {
        const ssize_t written = ::write(file, content.data() + at, content.size() - at);
        if (written >= 0) {
            at += size_t(written);
        } else if (errno != EINTR) {
            why = lastError();
        }
    }
#ifdef __APPLE__
    const bool synced = ::fcntl(file, F_FULLFSYNC) == 0 || ::fsync(file) == 0;       // fsync alone leaves it in the drive's memory
#else
    const bool synced = ::fsync(file) == 0;
#endif
    if (why.empty() && !synced) {
        why = lastError();
    }
    if (::close(file) != 0 && why.empty()) {
        why = lastError();
    }
    if (why.empty() && ::rename(half.c_str(), path.c_str()) != 0) {
        why = lastError();
    }
    if (!why.empty()) {
        (void) ::unlink(half.c_str());
        return why;
    }
    const int folder = ::open(path.parent_path().c_str(), O_RDONLY | O_CLOEXEC);        // the new name too
    if (folder < 0) {
        return lastError();
    }
    if (::fsync(folder) != 0) {
        why = lastError();
    }
    (void) ::close(folder);
    return why;
#endif
}

} // namespace

/// The system lets go of it when the program ends, also when it is killed. The file itself stays
struct MarkFiles::Lock
{
#ifdef _WIN32
    HANDLE file = INVALID_HANDLE_VALUE;
    ~Lock()
    {
        if (file != INVALID_HANDLE_VALUE) {
            CloseHandle(file);
        }
    }
#else
    int file = -1;
    ~Lock()
    {
        if (file >= 0) {
            (void) ::close(file);
        }
    }
#endif
    /// Empty when it is ours
    std::string take(const fs::path &path)
    {
        const char *const other = "another program uses this folder";
#ifdef _WIN32
        file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return lastError();
        }
        OVERLAPPED at{};
        if (!LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &at)) {
            return GetLastError() == ERROR_LOCK_VIOLATION ? other : lastError();
        }
#else
        file = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (file < 0) {
            return lastError();
        }
        if (::flock(file, LOCK_EX | LOCK_NB) != 0) {
            return errno == EWOULDBLOCK ? other : lastError();
        }
#endif
        return {};
    }
};

MarkFiles::MarkFiles(fs::path folder) : _folder(std::move(folder)), _lock(std::make_unique<Lock>())
{
    std::error_code error;
    fs::create_directories(_folder, error);
    _problem = error ? error.message() : _lock->take(_folder / "lock");
}

MarkFiles::~MarkFiles() = default;

std::string MarkFiles::fileName(const std::string &uid)
{
    const std::string number = uid.size() > 2 ? uid.substr(2) : std::string();
    std::string name = uid.rfind("2:", 0) == 0 ? "uid2-" : "uid1-";
    char hex[17];
    if (name == "uid2-") {
        for (const char byte : number) {
            (void) std::snprintf(hex, sizeof(hex), "%02x", unsigned(uint8_t(byte)));
            name += hex;
        }
    } else {
        (void) std::snprintf(hex, sizeof(hex), "%016llx", std::strtoull(number.c_str(), nullptr, 10));
        name += hex;
    }
    return name;
}

std::optional<MissionMarks> MarkFiles::load(const std::string &uid)
{
    std::ifstream file(_folder / fileName(uid), std::ios::binary);
    if (!file) {
        return {};
    }
    const std::string content{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const size_t end = content.find('\n');              // the first line is the checksum of the rest
    if (end == std::string::npos || content.substr(0, end) != checksum(content.substr(end + 1))) {
        return {};
    }
    try {
        const json from = json::parse(content.substr(end + 1));
        if (from.at("version") != kVersion || from.at("parts").size() != std::tuple_size_v<MissionMarks>) {
            return {};
        }
        MissionMarks marks;
        for (size_t i = 0; i < marks.size(); ++i) {
            marks[i] = fromJson(from.at("parts").at(i));
        }
        return marks;
    } catch (const std::exception &) {
        return {};
    }
}

std::string MarkFiles::save(const std::string &uid, const MissionMarks &marks)
{
    if (!_problem.empty()) {
        return _problem;
    }
    json parts = json::array();
    for (const MissionMark &mark : marks) {
        parts.push_back(toJson(mark));
    }
    const std::string body = json{{"version", kVersion}, {"parts", parts}}.dump() + "\n";
    return writeWhole(_folder / fileName(uid), checksum(body) + "\n" + body);
}

} // namespace dh
