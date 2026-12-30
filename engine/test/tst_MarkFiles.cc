#include <doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>

#include "Identity.h"
#include "MarkFiles.h"

namespace fs = std::filesystem;
using dh::MarkFiles;
using dh::MissionMark;
using dh::MissionMarks;

namespace {

/// A folder of its own, gone at the end
struct Folder
{
    fs::path path = fs::temp_directory_path() / ("dh-marks-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~Folder()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    std::vector<std::string> files() const
    {
        std::vector<std::string> names;
        for (const auto &one : fs::directory_iterator(path)) {
            names.push_back(one.path().filename().string());
        }
        std::sort(names.begin(), names.end());
        return names;
    }
};

/// As Identity writes it
std::string uid2(std::string bytes)
{
    bytes.resize(18);
    std::string text = "2-";
    for (const char byte : bytes) {
        text += dh::hexOf(uint8_t(byte));
    }
    return text;
}

MissionMarks marks()
{
    MissionMarks all;
    all[0].state = MissionMark::State::Uploading;
    all[0].print = 0xFFFFFFFFu;
    all[0].wasVerified = true;
    all[0].sent.push_back({16, 3, 0, {1.1f, 0, std::numeric_limits<float>::quiet_NaN(), -0.1f}, -426600001, 2147483647, 30.123456f});    // `= {{...}}`: GCC 13 with ASan is wrong about its bounds
    all[1].state = MissionMark::State::Verified;
    all[1].print = 0;
    all[1].changed = {{3, "param4", 90, std::numeric_limits<float>::quiet_NaN()}, {4, "z", 40.6f, 40}};
    all[1].changesUnknown = true;
    all[2].recheckFailed = true;
    return all;
}
bool sameNumber(float a, float b) { return a == b || (std::isnan(a) && std::isnan(b)); }

} // namespace

TEST_CASE("mark files: everything comes back exactly, also to the next program")
{
    Folder folder;
    const std::string uid = uid2("drone");
    {
        MarkFiles files(folder.path / "deeper");
        CHECK(files.problem() == "");
        CHECK(!files.load(uid));
        CHECK(files.save(uid, marks()) == "");
    }
    MarkFiles files(folder.path / "deeper");
    const auto has = files.load(uid);
    REQUIRE(has);
    const MissionMarks all = *has;
    CHECK(all[0].state == MissionMark::State::Uploading);
    CHECK(all[0].print == 0xFFFFFFFFu);
    CHECK(all[0].wasVerified);
    REQUIRE(all[0].sent.size() == 1);
    const dh::MissionItem &item = all[0].sent[0], wanted = marks()[0].sent[0];
    CHECK(item.command == 16);
    CHECK(int(item.frame) == 3);
    CHECK(int(item.autocontinue) == 0);
    for (size_t i = 0; i < 4; ++i) {
        CHECK(sameNumber(item.params[i], wanted.params[i]));
    }
    CHECK(item.x == -426600001);
    CHECK(item.y == 2147483647);
    CHECK(item.z == wanted.z);
    CHECK(all[1].state == MissionMark::State::Verified);
    CHECK(all[1].print == 0u);
    CHECK(all[1].changesUnknown);
    REQUIRE(all[1].changed.size() == 2);
    CHECK(all[1].changed[0].item == 3);
    CHECK(all[1].changed[0].field == "param4");
    CHECK(all[1].changed[0].sent == 90);
    CHECK(std::isnan(all[1].changed[0].has));
    CHECK(all[1].changed[1].sent == 40.6f);
    CHECK(all[2].state == MissionMark::State::None);
    CHECK(!all[2].print);
    CHECK(all[2].recheckFailed);
}

TEST_CASE("mark files: one file for each vehicle, whatever bytes are in its number")
{
    const std::string strange = uid2(std::string("\0/..\\\xff", 6));
    CHECK(MarkFiles::fileName(strange) == "uid2-002f2e2e5cff000000000000000000000000");
    CHECK(MarkFiles::fileName("1-4660") == "uid1-0000000000001234");
    CHECK(MarkFiles::fileName("1-18446744073709551615") == "uid1-ffffffffffffffff");

    Folder folder;
    MarkFiles files(folder.path);
    MissionMarks other;
    other[0].state = MissionMark::State::Untrusted;
    REQUIRE(files.save(strange, marks()) == "");
    REQUIRE(files.save("1-4660", other) == "");
    CHECK(files.load(strange)->at(0).state == MissionMark::State::Uploading);
    CHECK(files.load("1-4660")->at(0).state == MissionMark::State::Untrusted);
    CHECK(!files.load("1-4661"));
    const auto names = folder.files();                      // nothing half written stays
    CHECK(names == std::vector<std::string>{"lock", "uid1-0000000000001234", "uid2-002f2e2e5cff000000000000000000000000"});
}

TEST_CASE("mark files: one that is damaged, cut off or of another version is none")
{
    Folder folder;
    MarkFiles files(folder.path);
    REQUIRE(files.save("1-1", marks()) == "");
    const fs::path path = folder.path / MarkFiles::fileName("1-1");
    std::stringstream was;
    was << std::ifstream(path, std::ios::binary).rdbuf();
    const std::string whole = was.str();
    const auto put = [&](const std::string &content) { std::ofstream(path, std::ios::binary | std::ios::trunc) << content; };
    REQUIRE(files.load("1-1"));
    put("");
    CHECK(!files.load("1-1"));
    for (size_t length = 0; length + 1 < whole.size(); length += 7) {
        put(whole.substr(0, length));
        CHECK(!files.load("1-1"));
    }
    for (size_t at = 0; at + 1 < whole.size(); at += 5) {      // one byte is another one
        std::string damaged = whole;
        damaged[at] = damaged[at] == '7' ? '8' : '7';
        put(damaged);
        CHECK(!files.load("1-1"));
    }
    put("[]");
    CHECK(!files.load("1-1"));
    put("{\"version\":2}");
    CHECK(!files.load("1-1"));
    CHECK(files.save("1-1", marks()) == "");                    // and it can be written again
    CHECK(files.load("1-1"));
}

TEST_CASE("mark files: the folder belongs to one at a time")
{
    Folder folder;
    std::optional<MarkFiles> first(std::in_place, folder.path);
    REQUIRE(first->problem() == "");
    REQUIRE(first->save("1-1", marks()) == "");
    MarkFiles second(folder.path);
    CHECK(second.problem() != "");
    CHECK(second.save("1-1", {}) != "");
    CHECK(second.load("1-1"));                                  // reading does no harm
    first.reset();
    MarkFiles third(folder.path);
    CHECK(third.problem() == "");
    CHECK(third.load("1-1")->at(0).state == MissionMark::State::Uploading);
}

TEST_CASE("mark files: a folder that cannot be made")
{
    Folder folder;
    fs::create_directories(folder.path);
    std::ofstream(folder.path / "file") << "x";
    MarkFiles files(folder.path / "file" / "deeper");
    CHECK(files.problem() != "");
    CHECK(files.save("1-1", marks()) != "");
    CHECK(!files.load("1-1"));
}
