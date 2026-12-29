#include <doctest.h>

#include <random>
#include <set>

#include "FakeMission.h"

using namespace fake;
using State = dh::Missions::State;
using Warning = dh::Missions::Warning;

namespace {

constexpr uint8_t kArduPilot = MAV_AUTOPILOT_ARDUPILOTMEGA, kPx4 = MAV_AUTOPILOT_PX4;
constexpr uint8_t kBoth[] = {kArduPilot, kPx4};

bool contains(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }
bool isItem(const mavlink_message_t &message, Part part, int seq)
{
    return message.msgid == MAVLINK_MSG_ID_MISSION_ITEM_INT && Part(mavlink_msg_mission_item_int_get_mission_type(&message)) == part
        && mavlink_msg_mission_item_int_get_seq(&message) == seq;
}
bool isList(const mavlink_message_t &message, Part part)
{
    return message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST_LIST && Part(mavlink_msg_mission_request_list_get_mission_type(&message)) == part;
}
bool isCount(const mavlink_message_t &message, Part part)
{
    return message.msgid == MAVLINK_MSG_ID_MISSION_COUNT && Part(mavlink_msg_mission_count_get_mission_type(&message)) == part;
}
/// The first so many of these get lost
template <typename Is>
std::function<int(const mavlink_message_t &)> loses(int first, Is is)
{
    return [first, is](const mavlink_message_t &message) mutable { return is(message) && first-- > 0 ? 0 : 1; };
}
int readsOf(const MissionWorld &world, Part part, int seq)
{
    return int(std::count(world.vehicle.reads.begin(), world.vehicle.reads.end(), std::pair(part, seq)));
}

/// Without the ones that a plan was not uploaded from here: no plan in these tests was
std::vector<Warning> warnings(const MissionWorld &world)
{
    std::vector<Warning> all = world.missions.warnings(1);
    std::erase_if(all, [](const Warning &one) { return one.kind == Warning::Kind::Unverified; });
    return all;
}

} // namespace

TEST_CASE("missions: all three parts are read, each item asked for once, and the vehicle is told that it was the end")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 12, 5, 3));
        CHECK(world.status().state == State::None);
        CHECK(world.missions.plan(1).mission.empty());
        world.missions.load(1);
        CHECK(world.status(Part::Rally).state == State::Loading);
        world.load();
        CHECK(world.allRight());
        CHECK(world.vehicle.lists == std::vector<Part>{Part::Mission, Part::Fence, Part::Rally});
        CHECK(world.vehicle.reads.size() == (autopilot == kArduPilot ? 21 : 20));
        CHECK(world.vehicle.acks == std::vector<std::pair<Part, int>>{{Part::Mission, 0}, {Part::Fence, 0}, {Part::Rally, 0}});
        CHECK(world.vehicle.brokenOff == 0);
        CHECK(world.status().lists == 1);
        CHECK(world.status().reads == (autopilot == kArduPilot ? 13 : 12));
        CHECK(world.status().why == "");
        CHECK(world.status().id == (autopilot == kPx4 ? std::optional<uint32_t>(1001) : std::nullopt));
        CHECK(world.missions.home(1).has_value() == (autopilot == kArduPilot));
        CHECK(warnings(world).empty());
        const auto all = world.missions.warnings(1);            // each part once: it was not uploaded from here
        REQUIRE(all.size() == 3);
        for (size_t i = 0; i < all.size(); ++i) {
            CHECK(all[i].kind == Warning::Kind::Unverified);
            CHECK(all[i].part == kParts[i]);
        }
        for (const auto &[at, message] : world.asked) {         // nothing that writes
            CHECK((message.msgid == MAVLINK_MSG_ID_TIMESYNC || message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST_LIST
                   || message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST_INT || message.msgid == MAVLINK_MSG_ID_MISSION_ACK));
        }
    }
}

TEST_CASE("missions: there is no plan in the vehicle: that is complete too")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world{MissionVehicle(autopilot)};
        world.load();
        CHECK(world.allRight());
        CHECK(world.status().count == 0);
        CHECK(world.vehicle.acks.size() == 3);
    }
    MissionWorld cleared{MissionVehicle(kArduPilot)};
    cleared.vehicle.has[Part::Mission].clear();                 // not even the home position
    cleared.load();
    CHECK(cleared.right());
    CHECK(!cleared.missions.home(1));
}

TEST_CASE("missions: DO_JUMP has the number that the user reads, on both autopilots")
{
    for (const uint8_t autopilot : kBoth) {
        MissionWorld world(MissionVehicle(autopilot, 3));
        world.vehicle.has[Part::Mission].push_back({MAV_CMD_DO_JUMP, MAV_FRAME_MISSION, 1, {autopilot == kPx4 ? 1.f : 2.f, 5}, 0, 0, 0});
        world.load();
        REQUIRE(world.missions.plan(1).mission.size() == 4);
        CHECK(world.missions.plan(1).mission[3].params[0] == 2);
    }
}

TEST_CASE("missions: the number of items gets lost, or the question for it")
{
    for (const uint8_t autopilot : kBoth) {
        for (const bool question : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(question);
            MissionWorld world(MissionVehicle(autopilot, 5, 4, 2));
            if (question) {
                world.toVehicle = loses(1, [](const auto &message) { return isList(message, Part::Fence); });
            } else {
                world.toApp = loses(6, [](const auto &message) { return isCount(message, Part::Fence); });      // PX4 repeats it
            }
            world.load();
            CHECK(world.allRight());
            CHECK(world.status(Part::Mission).lists == 1);
            CHECK(world.status(Part::Fence).lists >= 2);
        }
    }
}

TEST_CASE("missions: an item gets lost, or the question for it: only this one is asked for again")
{
    for (const uint8_t autopilot : kBoth) {
        for (const bool question : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(question);
            MissionWorld world(MissionVehicle(autopilot, 8, 4, 2));
            if (question) {
                world.toVehicle = loses(3, [](const auto &message) {       // after 5 s without a question PX4 ends it
                    return message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST_INT && mavlink_msg_mission_request_int_get_mission_type(&message) == 0
                        && mavlink_msg_mission_request_int_get_seq(&message) == 3;
                });
            } else {
                world.toApp = loses(2, [](const auto &message) { return isItem(message, Part::Mission, 3); });
            }
            world.load();
            CHECK(world.allRight());
            CHECK(world.status().lists == 1);
            CHECK(world.status().reads == int(world.vehicle.has[Part::Mission].size()) + (question ? 3 : 2));
            CHECK(world.vehicle.brokenOff == 0);
        }
    }
}

TEST_CASE("missions: one item never comes: incomplete, with its number, and the other parts are read")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 8, 4, 2));
        world.toApp = loses(1000, [](const auto &message) { return isItem(message, Part::Mission, 3); });
        world.load();
        CHECK(world.status().state == State::Incomplete);
        CAPTURE(world.status().why);
        CHECK(contains(world.status().why, autopilot == kPx4 ? "#4" : "#3"));
        CHECK(readsOf(world, Part::Mission, 3) == 5);
        CHECK(readsOf(world, Part::Mission, 4) == 0);
        CHECK(world.missions.plan(1).mission.empty());          // never a part of one
        CHECK(world.right(Part::Fence));
        CHECK(world.right(Part::Rally));
    }
}

TEST_CASE("missions: what was read before stays when a new reading fails")
{
    MissionWorld world(MissionVehicle(kArduPilot, 4));
    world.load();
    const auto before = world.missions.plan(1).mission;
    REQUIRE(before.size() == 4);
    world.vehicle.has[Part::Mission].pop_back();
    world.toApp = loses(1000, [](const auto &message) { return isItem(message, Part::Mission, 2); });
    world.load();
    CHECK(world.status().state == State::Incomplete);
    CHECK(same(world.missions.plan(1).mission, before));
    world.toApp = [](const auto &) { return 1; };
    world.load();
    CHECK(world.allRight());
}

TEST_CASE("missions: the vehicle does not answer at all: seven questions for each part")
{
    MissionWorld world(MissionVehicle(kArduPilot, 4));
    world.vehicle.answers = false;
    world.load();
    for (const Part part : kParts) {
        CHECK(world.status(part).state == State::Incomplete);
        CHECK(world.status(part).lists == 7);
        CHECK(contains(world.status(part).why, "does not answer"));
    }
}

TEST_CASE("missions: everything comes twice and out of order. PX4 is never asked for a number that it does not expect")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 30, 10, 5));
        std::mt19937 choose(3);
        world.toApp = [&](const auto &) { return 1 + int(choose() % 3 == 0); };
        world.order = [&](auto &coming) { std::shuffle(coming.begin(), coming.end(), choose); };
        world.load();
        CHECK(world.allRight());
        CHECK(world.vehicle.brokenOff == 0);
        CHECK(world.status().reads == int(world.vehicle.has[Part::Mission].size()));
        int next = 0;
        for (const auto &[part, seq] : world.vehicle.reads) {
            if (part == Part::Mission) {
                CHECK(seq == next++);
            }
        }
    }
}

TEST_CASE("missions: a bad link: a fifth is lost each way, a third comes twice, 0 to 0.4 s late. What is complete is right")
{
    int complete = 0;
    for (const uint8_t autopilot : kBoth) {
        for (unsigned seed = 1; seed <= 10; ++seed) {
            CAPTURE(int(autopilot));
            CAPTURE(seed);
            MissionWorld world(MissionVehicle(autopilot, 20, 6, 3));
            std::mt19937 choose(seed);
            world.toApp = world.toVehicle = [&](const auto &message) {
                world.each = std::chrono::milliseconds(100 * (choose() % 5));
                return message.msgid == MAVLINK_MSG_ID_HEARTBEAT ? 1 : choose() % 5 == 0 ? 0 : choose() % 3 == 0 ? 2 : 1;
            };
            world.load();
            for (const Part part : kParts) {
                CHECK(world.status(part).state != State::Loading);
                if (world.status(part).state == State::Complete) {
                    ++complete;
                    CHECK(world.right(part));
                } else {
                    CHECK(!world.status(part).why.empty());
                }
            }
        }
    }
    CHECK(complete >= 50);              // of 60
}

TEST_CASE("missions: PX4 breaks the reading off: it begins again after 0.3 s")
{
    MissionWorld world(MissionVehicle(kPx4, 8));
    bool once = true;
    world.meanwhile = [&]() {
        if (once && readsOf(world, Part::Mission, 4)) {
            once = false;
            mavlink_message_t late{};           // a copy of an old question of ours that was on its way for long
            (void) mavlink_msg_mission_request_int_pack(255, MAV_COMP_ID_MISSIONPLANNER, &late, 1, 1, 0, 0);
            world.vehicle.handle(whole(late));
        }
    };
    world.load();
    CHECK(!once);
    CHECK(world.vehicle.brokenOff >= 1);
    CHECK(world.allRight());
    CHECK(world.status().lists == 2);
}

TEST_CASE("missions: PX4 breaks the reading off, and the item that it had sent before comes after that: it begins again all the same")
{
    MissionWorld world(MissionVehicle(kPx4, 8));            // seen on PX4 1.18 with mission-reorder
    bool once = true, swapped = false;
    world.meanwhile = [&]() {
        if (once && readsOf(world, Part::Mission, 4)) {
            once = false;
            mavlink_message_t late{};
            (void) mavlink_msg_mission_request_int_pack(255, MAV_COMP_ID_MISSIONPLANNER, &late, 1, 1, 0, 0);
            world.vehicle.handle(whole(late));
        }
    };
    world.order = [&](std::vector<mavlink_message_t> &coming) {
        const auto error = std::find_if(coming.begin(), coming.end(), [](const auto &one) { return one.msgid == MAVLINK_MSG_ID_MISSION_ACK; });
        const auto item = std::find_if(coming.begin(), coming.end(), [](const auto &one) { return isItem(one, Part::Mission, 4); });
        if (error != coming.end() && item < error) {
            std::rotate(item, error, error + 1);
            swapped = true;
        }
    };
    world.load();
    CHECK(swapped);
    CHECK(world.vehicle.brokenOff >= 1);
    CHECK(world.allRight());
    CHECK(world.status().lists == 2);
}

TEST_CASE("missions: PX4 breaks it off twice at the same item: an error, and not a third time")
{
    MissionWorld world(MissionVehicle(kPx4, 8, 4));
    world.toApp = [&](const auto &message) {
        if (isItem(message, Part::Mission, 5)) {
            world.back.emplace(world.now, world.vehicle.ack(Part::Mission, MAV_MISSION_ERROR));
            return 0;
        }
        return 1;
    };
    world.load();
    CHECK(world.status().state == State::Incomplete);
    CAPTURE(world.status().why);
    CHECK(contains(world.status().why, "#6"));
    CHECK(world.status().lists == 2);
    CHECK(world.right(Part::Fence));
}

TEST_CASE("missions: it is broken off twice at an item that has come before: that is no refusal of the item")
{
    MissionWorld world(MissionVehicle(kPx4, 12));           // seen on PX4 1.18 with mission-reorder
    std::vector<int> breaks{8, 5, 5};                       // the item of each reading that does not come
    int lists = 0;
    State state = State::Complete;
    SUBCASE("then the reading goes through") { lists = 4; }
    SUBCASE("it never goes through: not for ever") {
        breaks.resize(20, 5);
        lists = 11;
        state = State::Incomplete;
    }
    world.toApp = [&](const auto &message) {
        const size_t reading = size_t(world.status().lists) - 1;
        if (reading < breaks.size() && isItem(message, Part::Mission, breaks[reading])) {
            world.back.emplace(world.now, world.vehicle.ack(Part::Mission, MAV_MISSION_ERROR));
            return 0;
        }
        return 1;
    };
    world.load();
    CAPTURE(world.status().why);
    CHECK(world.status().state == state);
    CHECK(world.right(Part::Mission) == (state == State::Complete));
    CHECK(world.status().lists == lists);
}

TEST_CASE("missions: between two readings the plan becomes another one, and the vehicle refuses an item of that: what was with the old plan does not count")
{
    MissionWorld world(MissionVehicle(kPx4, 12));
    int first = 0;
    SUBCASE("the item of the old plan had come") { first = 8; }
    SUBCASE("the old plan was broken off at the same item") { first = 5; }
    world.toApp = [&](const auto &message) {
        const bool old = world.status().lists == 1;
        if (isItem(message, Part::Mission, old ? first : 5)) {
            if (old) {
                world.vehicle.has[Part::Mission] = waypoints(10, 60);
            }
            world.back.emplace(world.now, world.vehicle.ack(Part::Mission, MAV_MISSION_ERROR));
            return 0;
        }
        return 1;
    };
    world.load();
    CAPTURE(world.status().why);
    CHECK(world.status().state == State::Incomplete);
    CHECK(contains(world.status().why, "breaks it off at item #6"));
    CHECK(world.status().lists == 3);                       // the old one, and twice the new one
}

TEST_CASE("missions: it is broken off at another item every time: not for ever")
{
    MissionWorld world(MissionVehicle(kPx4, 30));
    int at = 0;
    world.toApp = [&](const auto &message) {
        if (isItem(message, Part::Mission, at)) {
            ++at;
            world.back.emplace(world.now, world.vehicle.ack(Part::Mission, MAV_MISSION_ERROR));
            return 0;
        }
        return 1;
    };
    world.load();
    CHECK(world.status().state == State::Incomplete);
    CHECK(world.status().lists == 11);
}

TEST_CASE("missions: the error is of an earlier transfer, and the number of items comes: it goes on")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 5));
        SUBCASE("before the number of items") {
            world.order = [&, once = true](auto &coming) mutable {
                if (std::exchange(once, false)) {
                    coming.insert(coming.begin(), world.vehicle.ack(Part::Mission, MAV_MISSION_ERROR));
                }
            };
        }
        SUBCASE("after it, and the item comes all the same") {
            world.order = [&, once = true](auto &coming) mutable {
                if (once && std::any_of(coming.begin(), coming.end(), [](const auto &message) { return isItem(message, Part::Mission, 2); })) {
                    once = false;
                    coming.insert(coming.begin(), world.vehicle.ack(Part::Mission, MAV_MISSION_ERROR));
                }
            };
        }
        world.load();
        CHECK(world.allRight());
        CHECK(world.status().lists == 1);
    }
}

TEST_CASE("missions: ArduPilot refuses for 8 s, because somebody uploads: waited for")
{
    MissionWorld world(MissionVehicle(kArduPilot, 5, 4, 2));
    SUBCASE("from the beginning") { world.vehicle.busy = 8000; }
    SUBCASE("in the middle: the plan is read from the beginning, because it is another one now") {
        world.meanwhile = [&, once = true]() mutable {
            if (once && readsOf(world, Part::Mission, 2)) {
                once = false;
                world.vehicle.busy = 6000;
                world.vehicle.has[Part::Mission] = waypoints(6, 55);        // as many as before
            }
        };
    }
    world.load();
    CHECK(world.allRight());
}

TEST_CASE("missions: it is refused for ever: the answer of the vehicle is said")
{
    MissionWorld world(MissionVehicle(kArduPilot, 5));
    world.meanwhile = [&]() { world.vehicle.busy = 5000; };
    world.load();
    CHECK(world.status().state == State::Incomplete);
    CHECK(world.status().lists == 7);
    CAPTURE(world.status().why);
    CHECK(contains(world.status().why, "DENIED"));
}

TEST_CASE("missions: another number of items while it is read: from the beginning")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 8));
        bool once = true;
        SUBCASE("more") {
            world.meanwhile = [&]() {
                if (once && readsOf(world, Part::Mission, 4)) {
                    once = false;
                    world.vehicle.has[Part::Mission] = waypoints(12, 60);
                    world.back.emplace(world.now, world.vehicle.count(Part::Mission));
                }
            };
        }
        SUBCASE("fewer: ArduPilot says so when it is asked for one that is gone") {
            if (autopilot == kPx4) {
                continue;
            }
            world.meanwhile = [&]() {
                if (once && readsOf(world, Part::Mission, 4)) {
                    once = false;
                    world.vehicle.has[Part::Mission] = waypoints(3, 60);
                }
            };
        }
        world.load();
        CHECK(!once);
        CHECK(world.allRight());
        CHECK(world.status().lists >= 2);
    }
}

TEST_CASE("missions: PX4 has as many items as before, and another id: from the beginning")
{
    MissionWorld world(MissionVehicle(kPx4, 8));
    bool once = true;
    world.meanwhile = [&]() {
        if (once && readsOf(world, Part::Mission, 4)) {
            once = false;
            world.vehicle.has[Part::Mission] = waypoints(8, 60);
            world.vehicle.ids[Part::Mission] = 2002;
            world.back.emplace(world.now, world.vehicle.count(Part::Mission));
        }
    };
    world.load();
    CHECK(!once);
    CHECK(world.allRight());
    CHECK(world.status().id == 2002);
}

TEST_CASE("missions: what is for another station, of another part or of another vehicle does not count")
{
    MissionWorld world(MissionVehicle(kArduPilot, 5));
    MissionVehicle other(kArduPilot, 5);
    other.has[Part::Mission] = waypoints(6, 99);
    world.order = [&](auto &coming) {
        std::vector<mavlink_message_t> more;
        for (int seq = 0; seq < 6; ++seq) {
            other.systemId = 1;
            more.push_back(other.item(Part::Mission, seq, 240));
            other.has[Part::Fence] = other.has[Part::Mission];
            more.push_back(other.item(Part::Fence, seq));
            other.systemId = 2;
            more.push_back(other.item(Part::Mission, seq));
        }
        coming.insert(coming.begin(), more.begin(), more.end());
    };
    world.load();
    CHECK(world.right());
}

TEST_CASE("missions: without TIMESYNC the questions come after 1.5, 3, 6, 6 ... s, and as many as otherwise")
{
    MissionWorld world(MissionVehicle(kArduPilot, 2));
    world.vehicle.saysTime = false;
    SUBCASE("the number of items") {
        world.toApp = loses(1000, [](const auto &message) { return isCount(message, Part::Mission); });
        world.missions.load(1);
        world.run(45s);
        std::vector<int> times = world.times(MAVLINK_MSG_ID_MISSION_REQUEST_LIST);
        REQUIRE(times.size() >= 7);
        times.resize(7);
        CHECK(times == std::vector<int>{0, 1500, 4500, 10500, 16500, 22500, 28500});
        CHECK(world.status().lists == 7);
    }
    SUBCASE("an item") {
        world.toApp = loses(1000, [](const auto &message) { return isItem(message, Part::Mission, 0); });
        world.load();
        CHECK(world.times(MAVLINK_MSG_ID_MISSION_REQUEST_INT) == std::vector<int>{0, 1500, 4500, 10500, 16500});
    }
}

TEST_CASE("missions: with TIMESYNC the questions come after 1.5 s on a fast link")
{
    MissionWorld world(MissionVehicle(kArduPilot, 2));
    world.toApp = loses(1000, [](const auto &message) { return isItem(message, Part::Mission, 0); });
    world.load();
    CHECK(world.times(MAVLINK_MSG_ID_MISSION_REQUEST_INT) == std::vector<int>{0, 1500, 3000, 4500, 6000});
}

TEST_CASE("missions: a round trip of 2 s: nothing is asked twice")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 6, 3, 2));
        world.each = 1000ms;
        world.load();
        CHECK(world.allRight());
        CHECK(world.vehicle.brokenOff == 0);
        CHECK(world.status().lists == 1);
        CHECK(world.status().reads == int(world.vehicle.has[Part::Mission].size()));
        CHECK(warnings(world).empty());
    }
}

TEST_CASE("missions: a round trip of more than 3 s: the user is told that the link is very slow")
{
    MissionWorld world(MissionVehicle(kArduPilot, 3));
    world.each = 2000ms;
    world.load();
    REQUIRE(warnings(world).size() == 1);
    CHECK(warnings(world)[0].kind == Warning::Kind::SlowLink);
    CHECK(!warnings(world)[0].text.empty());
}

TEST_CASE("missions: a waypoint in the fence that was read: the part comes back whole, with a warning until it is right")
{
    MissionWorld world(MissionVehicle(kPx4, 3, 4, 2));
    world.vehicle.has[Part::Fence].insert(world.vehicle.has[Part::Fence].begin() + 1, waypoint(7));
    world.load();
    CHECK(world.allRight());
    REQUIRE(warnings(world).size() == 1);
    Warning warning = warnings(world)[0];
    CHECK(warning.kind == Warning::Kind::ForeignItems);
    CHECK(warning.part == Part::Fence);
    CAPTURE(warning.text);
    CHECK(contains(warning.text, "#2"));
    CHECK(contains(warning.text, "16"));

    world.toApp = loses(1000, [](const auto &message) { return isItem(message, Part::Fence, 0); });
    world.load();                       // it cannot be read again: the warning stays
    CHECK(warnings(world).size() == 1);
    world.toApp = [](const auto &) { return 1; };
    world.vehicle.has[Part::Fence] = polygon(4);
    world.load();
    CHECK(warnings(world).empty());

    world.vehicle.has[Part::Rally][1] = waypoint(7);
    world.vehicle.has[Part::Mission][0] = rallyPoints(1)[0];
    world.load();
    CHECK(warnings(world).size() == 2);
}

TEST_CASE("missions: a MISSION_ITEM, whose position is rounded, is not taken")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 5));
        world.vehicle.oldForm = true;
        SUBCASE("then the right one comes") {
            world.meanwhile = [&]() { world.vehicle.oldForm = readsOf(world, Part::Mission, 0) < 2; };
            world.load();
            CHECK(world.allRight());
        }
        SUBCASE("nothing else comes: that is the error, and not that it does not answer") {
            world.load();
            CHECK(world.status().state == State::Incomplete);
            CHECK(contains(world.status().why, "MISSION_ITEM"));
            CHECK(!contains(world.status().why, "does not answer"));
            CHECK(readsOf(world, Part::Mission, 0) == 5);
        }
    }
}

TEST_CASE("missions: the vehicle is lost while it is read: said, and nothing more is asked")
{
    MissionWorld world(MissionVehicle(kArduPilot, 20));
    world.missions.load(1);
    world.run(1s);
    REQUIRE(world.loading());
    world.beats = false;
    world.vehicle.answers = false;
    world.run(6s);
    for (const Part part : kParts) {
        CHECK(world.status(part).state == State::Incomplete);
        CHECK(contains(world.status(part).why, "lost"));
    }
    const size_t asked = world.asked.size();
    world.run(20s);
    CHECK(world.asked.size() == asked);
}

TEST_CASE("missions: load() again while it is read: from the beginning, and right")
{
    for (const uint8_t autopilot : kBoth) {
        MissionWorld world(MissionVehicle(autopilot, 20, 4, 2));
        world.missions.load(1);
        world.run(1s);
        REQUIRE(world.loading());
        world.load();
        CHECK(world.allRight());
    }
}

TEST_CASE("missions: a vehicle that was never heard: incomplete, and it says so")
{
    MissionWorld world(MissionVehicle(kArduPilot, 2));
    world.missions.load(9);
    world.run(60s);
    CHECK(world.missions.status(9, Part::Mission).state == State::Incomplete);
    CHECK(!world.missions.status(9, Part::Mission).why.empty());
}

TEST_CASE("missions: one part alone: nothing is asked about the others, and what was known of them stays")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 6, 5, 3));
        const auto first = world.load({Part::Fence});
        REQUIRE(first.size() == 1);
        CHECK(first[0].part == Part::Fence);
        CHECK(first[0].status.state == State::Complete);
        CHECK(first[0].status.count == 5);
        CHECK(world.right(Part::Fence));
        CHECK(world.vehicle.lists == std::vector<Part>{Part::Fence});
        CHECK(world.vehicle.reads.size() == 5);
        CHECK(world.status(Part::Mission).state == State::None);
        CHECK(world.status(Part::Rally).state == State::None);

        world.load();
        REQUIRE(world.allRight());
        world.vehicle.lists.clear();
        const dh::MissionItems mission = world.missions.plan(1).mission;
        world.vehicle.has[Part::Mission].pop_back();
        world.vehicle.has[Part::Rally] = rallyPoints(1);
        REQUIRE(world.load({Part::Rally}).size() == 1);
        CHECK(world.right(Part::Rally));
        CHECK(world.vehicle.lists == std::vector<Part>{Part::Rally});
        CHECK(world.status().state == State::Complete);
        CHECK(world.status().lists == 1);
        CHECK(same(world.missions.plan(1).mission, mission));
    }
}

TEST_CASE("missions: several readings at the same time: one after the other, and each has its own answer, once")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 6, 5, 3));
        std::vector<std::string> answers;
        const auto notes = [&](const std::string &name) {
            return [&, name](const std::vector<dh::Missions::Loaded> &all) {
                std::string text = name + ":";
                for (const auto &one : all) {
                    text += std::string(" ") + dh::missionPartName(one.part) + (one.status.state == State::Complete ? "" : "?");
                }
                answers.push_back(text);
            };
        };
        world.missions.load(1, {Part::Mission}, notes("a"));
        world.step();
        world.missions.load(1, {Part::Rally, Part::Fence}, notes("b"));
        world.missions.load(1, {Part::Mission, Part::Mission}, notes("c"));
        world.missions.load(1);                     // all three: takes no answer away
        world.missions.load(1, {}, notes("d"));
        world.run(60s);
        CHECK(answers == std::vector<std::string>{"d:", "a: mission", "b: rally fence", "c: mission"});
        CHECK(world.allRight());
        CHECK(world.vehicle.lists == std::vector<Part>{Part::Mission, Part::Rally, Part::Fence, Part::Mission, Part::Mission, Part::Fence, Part::Rally});
        CHECK(world.vehicle.brokenOff == 0);
    }
}

TEST_CASE("missions: load() while one part is read: that one has its answer, and all three are read")
{
    MissionWorld world(MissionVehicle(kPx4, 20, 5, 3));
    int answers = 0;
    world.missions.load(1, {Part::Mission}, [&answers](const auto &all) { answers += int(all.size()); });
    world.run(1s);
    REQUIRE(!world.vehicle.reads.empty());
    world.load();
    world.run(10s);
    CHECK(answers == 1);
    CHECK(world.allRight());
    CHECK(world.vehicle.brokenOff == 0);
}

TEST_CASE("missions: some parts, and one of them cannot be read: said, and the others are read")
{
    MissionWorld world(MissionVehicle(kArduPilot, 6, 5, 3));
    world.toApp = [](const auto &message) { return isItem(message, Part::Fence, 2) ? 0 : 1; };
    const auto all = world.load({Part::Fence, Part::Rally});
    REQUIRE(all.size() == 2);
    CHECK(all[0].status.state == State::Incomplete);
    CHECK(contains(all[0].status.why, "#3"));
    CHECK(all[1].status.state == State::Complete);
    CHECK(world.status(Part::Mission).state == State::None);
}

TEST_CASE("missions: the vehicle is lost while one part is read: it is answered, and only this one is read when it is back")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 40, 5, 3));
        std::vector<dh::Missions::Loaded> answer;
        int answers = 0;
        world.missions.load(1, {Part::Mission}, [&](const auto &all) { answer = all; ++answers; });
        world.run(1s);
        REQUIRE(!world.vehicle.reads.empty());
        world.off(60s);
        REQUIRE(answers == 1);
        REQUIRE(answer.size() == 1);
        CHECK(answer[0].status.state == State::Incomplete);
        CHECK(!answer[0].status.why.empty());
        world.vehicle.lists.clear();
        world.run(60s);
        CHECK(world.right());
        CHECK(world.vehicle.lists == std::vector<Part>{Part::Mission});
        CHECK(answers == 1);
    }
}

TEST_CASE("missions: one part of a vehicle that was never heard, and no part at all: answered")
{
    MissionWorld world(MissionVehicle(kPx4, 6, 5, 3));
    std::vector<std::vector<dh::Missions::Loaded>> answers;
    world.missions.load(7, {Part::Rally}, [&answers](const auto &all) { answers.push_back(all); });
    world.run(1s);
    REQUIRE(answers.size() == 1);
    REQUIRE(answers[0].size() == 1);
    CHECK(answers[0][0].status.state == State::Incomplete);
    CHECK(!answers[0][0].status.why.empty());
    world.missions.load(1, {}, [&answers](const auto &all) { answers.push_back(all); });
    CHECK(answers.size() == 1);                     // from tick()
    world.run(1s);
    REQUIRE(answers.size() == 2);
    CHECK(answers[1].empty());
    CHECK(world.asked.empty());
}

TEST_CASE("missions: the progress of a reading goes up to 1 and never back, also when it begins again")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(MissionVehicle(autopilot, 20, 5, 0));
        CHECK(world.status().progress == 0);
        // Somebody breaks PX4 off in the middle; ArduPilot denies it for a while
        bool once = false;
        world.meanwhile = [&]() {
            if (!once && world.vehicle.reads.size() == 12) {
                once = true;
                if (autopilot == kPx4) {
                    world.wire->handler->received(Vehicle::bytes(world.vehicle.ack(Part::Mission, MAV_MISSION_OPERATION_CANCELLED)), 1);
                    world.vehicle.reboots();
                } else {
                    world.vehicle.busy = 2000;
                }
            }
        };
        world.missions.load(1, {Part::Mission, Part::Fence, Part::Rally}, {});
        std::map<Part, std::vector<double>> seen;
        for (int i = 0; i < 1200; ++i) {
            world.step();
            for (const Part part : kParts) {
                const auto status = world.status(part);
                seen[part].push_back(status.progress);
                CHECK((status.progress == 1) == (status.state == State::Complete));
            }
        }
        REQUIRE(once);
        REQUIRE(world.allRight());
        CHECK(std::count(world.vehicle.lists.begin(), world.vehicle.lists.end(), Part::Mission) > 1);
        for (const Part part : kParts) {
            CAPTURE(int(part));
            CHECK(std::is_sorted(seen[part].begin(), seen[part].end()));
            CHECK(seen[part].back() == 1);
        }
        const auto &mission = seen[Part::Mission];
        CHECK(std::set<double>(mission.begin(), mission.end()).size() > 10);
        const auto status = world.status();
        world.toApp = [](const auto &message) { return isItem(message, Part::Mission, 10) ? 0 : 1; };
        world.load({Part::Mission});
        CHECK(status.progress == 1);
        CHECK(world.status().progress == doctest::Approx(autopilot == kPx4 ? 10 / 20. : 10 / 21.));
    }
}
