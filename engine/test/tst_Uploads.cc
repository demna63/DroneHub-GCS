#include <doctest.h>

#include <random>
#include <set>

#include "FakeMission.h"

using namespace fake;
using dh::MissionItem;
using dh::MissionPlan;
using State = dh::Missions::State;
using Kind = dh::Missions::Warning::Kind;
using Uploaded = dh::Missions::Uploaded;
using How = Uploaded::How;
using Has = Uploaded::Has;
using Mark = dh::MissionMark::State;

namespace {

constexpr uint8_t kArduPilot = MAV_AUTOPILOT_ARDUPILOTMEGA, kPx4 = MAV_AUTOPILOT_PX4;
constexpr uint8_t kBoth[] = {kArduPilot, kPx4};

bool contains(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }
/// Another plan than the one in a MissionVehicle, in all parts
MissionPlan another(int mission = 12, int fence = 6, int rally = 2)
{
    MissionPlan plan{waypoints(mission, 50), polygon(fence), rallyPoints(rally)};
    for (MissionItem &item : plan.fence) {
        item.x += 500000;
    }
    for (MissionItem &item : plan.rally) {
        item.x += 500000;
    }
    return plan;
}
/// A vehicle with a plan of 8, 4 and 3 items
MissionVehicle with(uint8_t autopilot) { return MissionVehicle(autopilot, 8, 4, 3); }
/// Of the vehicle: an answer to an upload
bool isAnswer(const mavlink_message_t &message, Part part, int result = MAV_MISSION_ACCEPTED)
{
    return message.msgid == MAVLINK_MSG_ID_MISSION_ACK && Part(mavlink_msg_mission_ack_get_mission_type(&message)) == part
        && mavlink_msg_mission_ack_get_type(&message) == result;
}
bool isItem(const mavlink_message_t &message, Part part)
{
    return message.msgid == MAVLINK_MSG_ID_MISSION_ITEM_INT && Part(mavlink_msg_mission_item_int_get_mission_type(&message)) == part;
}
bool isItem(const mavlink_message_t &message, Part part, int seq) { return isItem(message, part) && mavlink_msg_mission_item_int_get_seq(&message) == seq; }
bool isRequest(const mavlink_message_t &message, Part part, int seq)
{
    return (message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST && Part(mavlink_msg_mission_request_get_mission_type(&message)) == part
            && mavlink_msg_mission_request_get_seq(&message) == seq)
        || (message.msgid == MAVLINK_MSG_ID_MISSION_REQUEST_INT && Part(mavlink_msg_mission_request_int_get_mission_type(&message)) == part
            && mavlink_msg_mission_request_int_get_seq(&message) == seq);
}
template <typename Is>
std::function<int(const mavlink_message_t &)> loses(int first, Is is)
{
    return [first, is](const mavlink_message_t &message) mutable { return is(message) && first-- > 0 ? 0 : 1; };
}
int sentOf(const MissionWorld &world, uint32_t id)
{
    return int(std::count_if(world.asked.begin(), world.asked.end(), [id](const auto &one) { return one.second.msgid == id; }));
}
/// Everything that writes a plan
int written(const MissionWorld &world) { return sentOf(world, MAVLINK_MSG_ID_MISSION_COUNT) + sentOf(world, MAVLINK_MSG_ID_MISSION_ITEM_INT) + sentOf(world, MAVLINK_MSG_ID_MISSION_CLEAR_ALL); }
int countsOf(const MissionWorld &world, Part part)
{
    return int(std::count_if(world.vehicle.counts.begin(), world.vehicle.counts.end(), [part](const auto &one) { return one.first == part; }));
}
bool allUploaded(const std::vector<Uploaded> &all)
{
    return all.size() == 3 && std::all_of(all.begin(), all.end(), [](const Uploaded &one) {
        return one.uploaded() && one.has == Has::New && one.why.empty() && !one.item;
    });
}
/// An upload of which the vehicle never gets the item: broken off in the middle, and the vehicle is gone
void cutAt(MissionWorld &world, const MissionPlan &plan, int seq, std::vector<Uploaded> *answer = nullptr)
{
    world.missions.upload(1, plan, MissionWorld::home(), [answer](const auto &all) {
        if (answer) {
            *answer = all;
        }
    });
    for (int i = 0; i < 600 && !(world.vehicle.items.size() && world.vehicle.items.back() == std::pair(Part::Mission, seq)); ++i) {
        world.step();
    }
    REQUIRE(!world.vehicle.items.empty());
    REQUIRE(world.vehicle.items.back() == std::pair(Part::Mission, seq));
}

} // namespace

TEST_CASE("uploads: all three parts, each item sent once, and read back")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        const MissionPlan plan = another();
        const auto answer = world.upload(plan);
        REQUIRE(allUploaded(answer));
        CHECK(answer[0].part == Part::Mission);
        CHECK(answer[2].part == Part::Rally);
        CHECK(answer[0].how == How::Uploaded);
        CHECK(world.vehicleHas(plan));
        CHECK(world.allRight());                        // plan() is what the vehicle has
        CHECK(world.vehicle.counts == std::vector<std::pair<Part, int>>{{Part::Mission, autopilot == kPx4 ? 12 : 13}, {Part::Fence, 6}, {Part::Rally, 2}});
        CHECK(world.vehicle.items.size() == (autopilot == kPx4 ? 20 : 21));
        CHECK(world.missions.warnings(1).empty());
        for (const auto &[at, message] : world.asked) {
            if (isItem(message, Part::Mission)) {
                CHECK(int(mavlink_msg_mission_item_int_get_current(&message)) == int(mavlink_msg_mission_item_int_get_seq(&message) == 0));
            }
        }
    }
}

TEST_CASE("uploads: the plan that was read from ArduPilot, with DO_JUMP, is uploaded again as it is")
{
    // ArduPilot gives a command without a position back with frame 0. It goes out with 2, there and to PX4
    MissionWorld world(with(kArduPilot));
    MissionPlan plan = another();
    plan.mission[4] = {MAV_CMD_DO_JUMP, MAV_FRAME_MISSION, 1, {2, 5}, 0, 0, 0};
    plan.mission[6] = {MAV_CMD_DO_CHANGE_SPEED, MAV_FRAME_MISSION, 1, {1, 7.5f, -1}, 0, 0, 0};
    REQUIRE(allUploaded(world.upload(plan)));
    const MissionPlan has = world.missions.plan(1);
    REQUIRE(has.mission.size() == 12);
    CHECK(int(has.mission[4].frame) == MAV_FRAME_GLOBAL);
    CHECK(has.mission[4].params[0] == 2);

    const auto again = world.upload(has);
    CHECK(allUploaded(again));
    REQUIRE(again.size() == 3);
    CHECK(again[0].how == How::Uploaded);               // nothing is changed
    CHECK(same(world.missions.plan(1), has));
    REQUIRE(world.vehicle.got[Part::Mission].size() == 13);
    CHECK(int(world.vehicle.got[Part::Mission][5].frame) == MAV_FRAME_MISSION);
    CHECK(int(world.vehicle.got[Part::Mission][7].frame) == MAV_FRAME_MISSION);
    CHECK(int(world.vehicle.got[Part::Mission][1].frame) == MAV_FRAME_GLOBAL_RELATIVE_ALT);

    MissionWorld px4(with(kPx4));
    CHECK(allUploaded(px4.upload(has)));                // the opaque_id is of what was sent, with 2
    REQUIRE(px4.vehicle.got[Part::Mission].size() == 12);
    CHECK(int(px4.vehicle.got[Part::Mission][4].frame) == MAV_FRAME_MISSION);
    CHECK(px4.vehicle.got[Part::Mission][4].params[0] == 1);
}

TEST_CASE("uploads: an empty plan erases, and clear() only what it is told")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        std::vector<Uploaded> answer;
        world.missions.clear(1, {Part::Fence}, [&](const auto &all) { answer = all; });
        world.run(20s);
        REQUIRE(answer.size() == 1);
        CHECK(answer[0].part == Part::Fence);
        CHECK(answer[0].uploaded());
        CHECK(world.vehicle.has[Part::Fence].empty());
        CHECK(world.right(Part::Fence));
        CHECK(world.vehicle.has[Part::Rally].size() == 3);
        CHECK(world.vehicle.counts == std::vector<std::pair<Part, int>>{{Part::Fence, 0}});

        CHECK(allUploaded(world.upload({})));
        CHECK(world.missions.plan(1).mission.empty());
        CHECK(world.vehicleHas({}));
        CHECK(world.missions.warnings(1).empty());
    }
}

TEST_CASE("uploads: PX4 proves it with the opaque_id. When it cannot be read afterwards it is uploaded, but the changes are unknown")
{
    Store store;
    MissionVehicle vehicle = with(kPx4);
    vehicle.changesValues = true;
    MissionWorld world(vehicle, &store);
    world.load();
    MissionPlan plan = another();
    plan.mission[0].command = MAV_CMD_NAV_TAKEOFF;
    plan.mission[0].params[0] = 15;
    world.toApp = [](const auto &message) { return isItem(message, Part::Mission) ? 0 : 1; };
    const auto answer = world.upload(plan);
    CHECK(allUploaded(answer));
    CHECK(world.warns(Kind::ChangesUnknown, Part::Mission));
    CHECK(!world.warns(Kind::Untrusted, Part::Mission));
    CHECK(!world.warns(Kind::ChangesUnknown, Part::Fence));
    CHECK(store.mark().state == Mark::Verified);

    SUBCASE("the next reading tells") { world.toApp = [](const auto &) { return 1; }; world.load(); }
    SUBCASE("also after a restart of the program") {
        MissionWorld next(world.vehicle, &store);
        next.run(3s);
        next.load();
        CHECK(!next.warns(Kind::ChangesUnknown, Part::Mission));
        CHECK(next.warns(Kind::Changed, Part::Mission));
        CHECK(!next.warns(Kind::Unverified, Part::Mission));
        return;
    }
    CHECK(!world.warns(Kind::ChangesUnknown, Part::Mission));
    CHECK(world.warns(Kind::Changed, Part::Mission));
    CHECK(!world.warns(Kind::Unverified, Part::Mission));
}

TEST_CASE("uploads: PX4 has confirmed the plan, then says another id, and cannot be read: not uploaded")
{
    Store store;
    MissionWorld world(with(kPx4), &store);
    world.load();
    const auto becomesAnother = [&world]() {
        world.vehicle.ids[Part::Mission] = 4712;
        world.vehicle.has[Part::Mission].back().z = 80;
    };
    const auto isCount = [](const mavlink_message_t &message) {
        return message.msgid == MAVLINK_MSG_ID_MISSION_COUNT && Part(mavlink_msg_mission_count_get_mission_type(&message)) == Part::Mission;
    };
    int counts = 0;
    SUBCASE("before it is read") {
        world.toApp = [&](const auto &message) {
            if (isAnswer(message, Part::Mission)) {
                becomesAnother();
            }
            return isItem(message, Part::Mission) ? 0 : 1;
        };
    }
    SUBCASE("while it is read") {
        world.toApp = [&](const auto &message) { return isCount(message) ? int(++counts == 1) : isItem(message, Part::Mission) ? 0 : 1; };
        world.meanwhile = [&]() {
            if (counts == 1 && world.vehicle.ids[Part::Mission] != 4712) {
                becomesAnother();
                world.wire->handler->received(Vehicle::bytes(world.vehicle.count(Part::Mission)), 1);
            }
        };
    }
    const auto answer = world.upload(another());
    REQUIRE(answer.size() == 3);
    CHECK(world.vehicle.ids[Part::Mission] == 4712);
    CHECK(!answer[0].uploaded());
    CHECK(answer[0].how == How::Unknown);
    CHECK(answer[0].has == Has::Unknown);
    CHECK(!answer[0].why.empty());
    CHECK(answer[1].uploaded());
    CHECK(store.mark().state == Mark::Uploading);
    CHECK(world.warns(Kind::Untrusted, Part::Mission));
    world.toApp = [](const auto &) { return 1; };
    CHECK(!world.check().ok);
}

TEST_CASE("uploads: PX4 has said ACCEPTED to an earlier plan: that does not count")
{
    MissionWorld world(with(kPx4));
    world.load();
    const MissionPlan plan = another();
    bool late = false;
    world.toApp = [&](const auto &message) { return isAnswer(message, Part::Mission) && mavlink_msg_mission_ack_get_opaque_id(&message) != 4711 ? 0 : 1; };
    world.toVehicle = [&](const auto &message) {        // the last item is lost for ever, and an old answer comes
        if (isItem(message, Part::Mission, 11)) {
            late = true;
            return 0;
        }
        return 1;
    };
    world.order = [&](auto &coming) {
        if (std::exchange(late, false)) {
            coming.push_back(world.vehicle.accepted(Part::Mission, 4711));
        }
    };
    const auto answer = world.upload(plan);
    REQUIRE(answer.size() == 3);
    CHECK(!answer[0].uploaded());
    CHECK(answer[0].has == Has::Old);
    CHECK(answer[1].uploaded());
    CHECK(answer[2].uploaded());
}

TEST_CASE("uploads: ArduPilot says ACCEPTED and has the old plan, with as many items: not uploaded")
{
    MissionWorld world(with(kArduPilot));
    world.load();
    world.vehicle.keepsOld = true;
    const auto answer = world.upload(another(8, 4, 3));
    REQUIRE(answer.size() == 3);
    for (const Uploaded &one : answer) {
        CHECK(one.how == How::Failed);
        CHECK(one.has == Has::Old);
        CHECK(!one.why.empty());
    }
    CHECK(world.missions.plan(1).mission[0].z == 30);
}

TEST_CASE("uploads: the last answer is lost")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        world.toApp = [](const auto &message) { return isAnswer(message, Part::Mission) ? 0 : 1; };
        const MissionPlan plan = another();
        SUBCASE("the vehicle has it: uploaded") {
            CHECK(allUploaded(world.upload(plan)));
        }
        SUBCASE("the vehicle has the old one: failed") {
            world.vehicle.keepsOld = true;
            const auto answer = world.upload(plan);
            REQUIRE(answer.size() == 3);
            CHECK(answer[0].how == How::Failed);
            CHECK(answer[0].has == Has::Old);
        }
        SUBCASE("and it cannot be read: unknown") {
            world.toApp = [](const auto &message) {
                return isAnswer(message, Part::Mission) || (message.msgid == MAVLINK_MSG_ID_MISSION_COUNT && mavlink_msg_mission_count_get_mission_type(&message) == 0) ? 0 : 1;
            };
            const auto answer = world.upload(plan);
            REQUIRE(answer.size() == 3);
            CHECK(answer[0].how == How::Unknown);
            CHECK(answer[0].has == Has::Unknown);
            CHECK(world.warns(Kind::Untrusted, Part::Mission));
            CHECK(answer[1].uploaded());
        }
    }
}

TEST_CASE("uploads: an ERROR to a copy comes before ACCEPTED: uploaded")
{
    for (const uint8_t autopilot : kBoth) {
        for (const int after : {3, 12}) {
            CAPTURE(int(autopilot));
            CAPTURE(after);
            MissionWorld world(with(autopilot));
            world.load();
            bool once = false;
            world.order = [&](auto &coming) {
                if (!once && int(world.vehicle.items.size()) >= after) {
                    once = true;
                    coming.insert(coming.begin(), world.vehicle.ack(Part::Mission, MAV_MISSION_ERROR));
                }
            };
            CHECK(allUploaded(world.upload(another())));
            CHECK(once);
            CHECK(countsOf(world, Part::Mission) == 1);
        }
    }
}

TEST_CASE("uploads: a round trip of 2 s, an ERROR to a copy, and the next question 2.3 s later: it goes on")
{
    MissionWorld world(with(kArduPilot));
    world.each = 1000ms;
    world.load();
    int errors = 0;
    world.order = [&](auto &coming) {
        const bool question = std::any_of(coming.begin(), coming.end(), [](const auto &message) { return isRequest(message, Part::Mission, 5); });
        if (question && ++errors == 1) {
            std::erase_if(coming, [](const auto &message) { return isRequest(message, Part::Mission, 5); });     // it comes again a second later
            coming.push_back(world.vehicle.ack(Part::Mission, MAV_MISSION_ERROR));
        }
    };
    CHECK(allUploaded(world.upload(another())));
    CHECK(errors >= 2);
    CHECK(countsOf(world, Part::Mission) == 1);
}

TEST_CASE("uploads: every message comes twice and out of order: INVALID_SEQUENCE and ERROR end nothing")
{
    for (const uint8_t autopilot : kBoth) {
        for (const unsigned seed : {1u, 2u, 3u, 4u}) {
            CAPTURE(int(autopilot));
            CAPTURE(seed);
            MissionWorld world(with(autopilot));
            world.load();
            std::mt19937 choose(seed);
            world.toApp = world.toVehicle = [&](const auto &) { return 1 + int(choose() % 2); };
            world.order = [&](auto &coming) { std::shuffle(coming.begin(), coming.end(), choose); };
            const MissionPlan plan = another();
            CHECK(allUploaded(world.upload(plan)));
            CHECK(world.vehicleHas(plan));
            CHECK(world.allRight());
        }
    }
}

TEST_CASE("uploads: a bad link: a fifth is lost each way, a third comes twice, 0 to 0.4 s late. What is said is true")
{
    int uploaded = 0;
    for (const uint8_t autopilot : kBoth) {
        for (unsigned seed = 0; seed < 12; ++seed) {
            CAPTURE(int(autopilot));
            CAPTURE(seed);
            MissionWorld world(with(autopilot));
            world.load();
            std::mt19937 choose(seed);
            world.toApp = world.toVehicle = [&](const auto &message) {
                return message.msgid == MAVLINK_MSG_ID_HEARTBEAT ? 1 : choose() % 5 == 0 ? 0 : 1 + int(choose() % 3 == 0);
            };
            world.each = std::chrono::milliseconds(100 * int(seed % 5));
            world.order = [&](auto &coming) { std::shuffle(coming.begin(), coming.end(), choose); };
            const MissionPlan plan = another();
            const auto answer = world.upload(plan);
            REQUIRE(answer.size() == 3);
            for (const Uploaded &one : answer) {
                MissionPlan part;
                part[one.part] = plan[one.part];
                const auto has = one.part == Part::Mission ? dh::missionFromVehicle(autopilot, world.vehicle.has[one.part]) : world.vehicle.has[one.part];
                const bool there = dh::compareMission(autopilot, one.part, plan[one.part], has).other.empty();
                CHECK((one.uploaded() == there || one.how == How::Unknown));
                uploaded += int(one.uploaded());
            }
        }
    }
    CHECK(uploaded >= 68);              // of 72
}

TEST_CASE("uploads: an item is refused: its number as the user counts, what is left, and the other parts are sent all the same")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        world.vehicle.refuses[{Part::Mission, autopilot == kPx4 ? 2 : 3}] = MAV_MISSION_UNSUPPORTED;
        const MissionPlan plan = another();
        const auto answer = world.upload(plan);
        REQUIRE(answer.size() == 3);
        CHECK(answer[0].how == How::Refused);
        CHECK(answer[0].item == 3);
        CAPTURE(answer[0].why);
        CHECK(contains(answer[0].why, "#3 "));
        CHECK(contains(answer[0].why, "UNSUPPORTED"));
        CHECK(answer[0].has == (autopilot == kPx4 ? Has::Old : Has::Mixed));
        CHECK(world.warns(Kind::Untrusted, Part::Mission) == (autopilot == kArduPilot));
        CHECK(answer[1].uploaded());
        CHECK(answer[2].uploaded());
        CHECK(world.right());                           // what is there was read
        CHECK(countsOf(world, Part::Mission) == 1);     // a refusal is not tried again
    }
}

TEST_CASE("uploads: one item never arrives: said, and the other parts are sent. MISSION_COUNT is not repeated once an item was asked for")
{
    for (const uint8_t autopilot : kBoth) {
        for (const Part part : kParts) {
            CAPTURE(int(autopilot));
            CAPTURE(int(part));
            MissionWorld world(with(autopilot));
            world.load();
            world.toVehicle = [&](const auto &message) { return isItem(message, part, 1) ? 0 : 1; };
            const auto answer = world.upload(another());
            REQUIRE(answer.size() == 3);
            for (const Uploaded &one : answer) {
                CHECK(one.uploaded() == (one.part != part));
                if (one.part == part) {
                    CHECK(one.how == How::Failed);
                    CHECK(one.has == (autopilot == kPx4 || part != Part::Rally ? Has::Old : Has::Mixed));
                    CHECK(!one.why.empty());
                }
            }
            CHECK(countsOf(world, part) == 1);
            const auto sent = std::count_if(world.asked.begin(), world.asked.end(), [&](const auto &one) { return isItem(one.second, part, 1); });
            CHECK(sent <= (autopilot == kPx4 ? 21 : 10));
            CHECK(sent >= 4);
        }
    }
}

TEST_CASE("uploads: the vehicle asks for the same item again and again: 10 times are the most, for PX4 21")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        world.toVehicle = [&](const auto &message) { return isItem(message, Part::Mission, 2) ? 0 : 1; };
        world.order = [&](auto &coming) {               // it never gives up
            if (!world.vehicle.items.empty() && world.vehicle.items.back() == std::pair(Part::Mission, 1)) {
                coming.push_back(world.vehicle.request(Part::Mission, 2));
            }
        };
        const auto answer = world.upload(another());
        REQUIRE(answer.size() == 3);
        CHECK(!answer[0].uploaded());
        CHECK(contains(answer[0].why, autopilot == kPx4 ? "#3" : "#2"));
        const auto sent = std::count_if(world.asked.begin(), world.asked.end(), [&](const auto &one) { return isItem(one.second, Part::Mission, 2); });
        CHECK(sent == (autopilot == kPx4 ? 21 : 10));
    }
}

TEST_CASE("uploads: ArduPilot takes the fence, and erases it 0.1 s later: not uploaded")
{
    MissionWorld world(with(kArduPilot));
    world.load();
    world.vehicle.erasesFence = true;
    const auto answer = world.upload(another());
    REQUIRE(answer.size() == 3);
    CHECK(answer[0].uploaded());
    CHECK(answer[1].how == How::Failed);
    CHECK(answer[1].has == Has::Empty);
    CHECK(answer[2].uploaded());
}

TEST_CASE("uploads: ArduPilot erases the fence 0.9 s after it has taken it: it is read only 1 s after that, and is not uploaded")
{
    MissionWorld world(with(kArduPilot));
    world.load();
    world.vehicle.erasesFence = true;
    world.vehicle.erasesAfter = 900;
    std::optional<MissionWorld::Time> taken;
    world.toApp = [&](const auto &message) {
        if (isAnswer(message, Part::Fence)) {
            taken = world.now;
        }
        return 1;
    };
    world.asked.clear();
    const auto answer = world.upload(another());
    REQUIRE(answer.size() == 3);
    CHECK(answer[1].how == How::Failed);
    CHECK(answer[1].has == Has::Empty);
    REQUIRE(taken);
    const auto list = std::find_if(world.asked.begin(), world.asked.end(), [](const auto &one) {
        return one.second.msgid == MAVLINK_MSG_ID_MISSION_REQUEST_LIST && Part(mavlink_msg_mission_request_list_get_mission_type(&one.second)) == Part::Fence;
    });
    REQUIRE(list != world.asked.end());
    CHECK(list->first - *taken >= 1s);
}

TEST_CASE("uploads: PX4 is busy and names another part in its ERROR: asked again")
{
    MissionWorld world(with(kPx4));
    world.load();
    int errors = 0;
    world.toVehicle = [&](const auto &message) {
        if (message.msgid == MAVLINK_MSG_ID_MISSION_COUNT && mavlink_msg_mission_count_get_mission_type(&message) == 1 && errors < 3) {
            ++errors;
            world.back.emplace(world.now, world.vehicle.ack(Part::Mission, MAV_MISSION_ERROR));
            return 0;
        }
        return 1;
    };
    CHECK(allUploaded(world.upload(another())));
    CHECK(errors == 3);
}

TEST_CASE("uploads: ArduPilot denies it for 8 s, because somebody else uploads: waited for")
{
    MissionWorld world(with(kArduPilot));
    world.load();
    world.vehicle.busy = 8000;
    CHECK(allUploaded(world.upload(another())));
}

TEST_CASE("uploads: no space: the old plan stays, and the reason is said")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        world.vehicle.room[Part::Fence] = 5;
        const auto answer = world.upload(another());
        REQUIRE(answer.size() == 3);
        CHECK(answer[1].how == How::Refused);
        CHECK(answer[1].has == Has::Old);
        CHECK(contains(answer[1].why, "NO_SPACE"));
        CHECK(!answer[1].item);
        CHECK(answer[0].uploaded());
        CHECK(answer[2].uploaded());
        CHECK(countsOf(world, Part::Fence) == 1);
        CHECK(!world.warns(Kind::Untrusted, Part::Fence));
    }
}

TEST_CASE("uploads: a late copy of MISSION_COUNT opens it again: answered with the same items for 10 s")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        const MissionPlan plan = another();
        REQUIRE(allUploaded(world.upload(plan)));
        mavlink_message_t count{};
        for (const auto &[at, message] : world.asked) {
            if (message.msgid == MAVLINK_MSG_ID_MISSION_COUNT && mavlink_msg_mission_count_get_mission_type(&message) == 2) {
                count = message;
            }
        }
        const size_t before = world.vehicle.items.size();
        SUBCASE("in time") {
            world.vehicle.handle(count);
            world.run(3s);
            CHECK(world.vehicle.items.size() == before + 2);
            CHECK(world.vehicleHas(plan));
            world.load();
            CHECK(world.allRight());
        }
        SUBCASE("not when it is armed") {
            world.vehicle.armed = true;
            world.run(1500ms);
            world.vehicle.handle(count);
            world.run(3s);
            CHECK(world.vehicle.items.size() == before);
        }
        SUBCASE("not for ever") {
            world.run(12s);
            world.vehicle.handle(count);
            world.run(3s);
            CHECK(world.vehicle.items.size() == before);
        }
    }
}

TEST_CASE("uploads: the vehicle does not answer: seven times MISSION_COUNT, and it is unknown")
{
    for (const uint8_t autopilot : kBoth) {
        MissionWorld world(with(autopilot));
        world.load();
        world.vehicle.answers = false;
        const auto answer = world.upload(another());
        REQUIRE(answer.size() == 3);
        CHECK(answer[0].how == How::Unknown);
        CHECK(contains(answer[0].why, "does not answer"));
        CHECK(sentOf(world, MAVLINK_MSG_ID_MISSION_COUNT) == 21);
        CHECK(sentOf(world, MAVLINK_MSG_ID_MISSION_ITEM_INT) == 0);
    }
}

TEST_CASE("uploads: something in the plan is wrong: nothing is sent, not even the parts that are right")
{
    for (const uint8_t autopilot : kBoth) {
        MissionWorld world(with(autopilot));
        world.load();
        MissionPlan plan = another();
        plan.fence[2] = waypoint(1);
        const auto answer = world.upload(plan);
        REQUIRE(answer.size() == 3);
        for (const Uploaded &one : answer) {
            CHECK(one.how == How::NotSent);
            CHECK(!one.why.empty());
        }
        CHECK(answer[1].item == 3);
        CHECK(contains(answer[1].why, "#3"));
        CHECK(written(world) == 0);
        CHECK(world.missions.plan(1).mission.size() == 8);
    }
}

TEST_CASE("uploads: more items than MISSION_COUNT can say: nothing is sent. 65536 would be 0, and that erases")
{
    for (const uint8_t autopilot : kBoth) {
        for (const Part part : kParts) {
            CAPTURE(int(autopilot));
            CAPTURE(int(part));
            MissionWorld world(with(autopilot));
            world.load();
            const auto had = world.vehicle.has[part].size();
            MissionPlan plan = another();
            const MissionItem one = part == Part::Fence ? MissionItem{MAV_CMD_NAV_FENCE_CIRCLE_INCLUSION, MAV_FRAME_GLOBAL, 1, {50}, 426600000, 446400000, 0} : plan[part][0];
            const size_t most = homeIsItem0(autopilot, part) ? 65534 : 65535;
            plan[part].assign(most, one);
            CHECK(dh::missionProblem(autopilot, plan) == "");
            plan[part].push_back(one);
            const auto answer = world.upload(plan);
            REQUIRE(answer.size() == 3);
            for (const Uploaded &each : answer) {
                CHECK(each.how == How::NotSent);
                CHECK(!each.why.empty());
            }
            CHECK(answer[size_t(part)].item == int(most) + 1);
            CHECK(contains(answer[size_t(part)].why, std::to_string(most)));
            CHECK(written(world) == 0);
            CHECK(world.vehicle.has[part].size() == had);
        }
    }
}

TEST_CASE("uploads: the vehicle has changed values: uploaded, and plan() has its values and not ours. Shown until it is armed")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        Store store;
        MissionVehicle vehicle = with(autopilot);
        vehicle.changesValues = true;
        MissionWorld world(vehicle, &store);
        world.load();
        MissionPlan plan = another();
        plan.mission[0].command = MAV_CMD_NAV_TAKEOFF;
        plan.mission[0].params[0] = 15;
        plan.mission[3].params[3] = 90;
        const auto answer = world.upload(plan);
        REQUIRE(allUploaded(answer));
        CHECK(answer[0].how == How::Changed);
        REQUIRE(answer[0].changed.size() == 1);
        const dh::MissionDifference &one = answer[0].changed[0];
        CHECK(one.item == (autopilot == kPx4 ? 1 : 4));
        CHECK(one.field == (autopilot == kPx4 ? "param1" : "param4"));
        CHECK(one.sent == (autopilot == kPx4 ? 15 : 90));
        CHECK(one.has == 0);
        CHECK(answer[1].how == How::Uploaded);
        CHECK(world.missions.plan(1).mission[size_t(one.item - 1)].params[autopilot == kPx4 ? 0 : 3] == 0);
        CHECK(world.warns(Kind::Changed, Part::Mission));
        world.load();
        CHECK(world.warns(Kind::Changed, Part::Mission));

        MissionWorld next(world.vehicle, &store);               // the program was started again: the same list
        next.load();
        CHECK(next.warns(Kind::Changed, Part::Mission));
        CHECK(store.mark().changed.size() == 1);
        next.vehicle.armed = true;
        next.run(2s);
        CHECK(!next.warns(Kind::Changed, Part::Mission));
        CHECK(store.mark().changed.empty());
        CHECK(!next.warns(Kind::Unverified, Part::Mission));
    }
}

TEST_CASE("uploads: a vehicle that is armed, or may be, gets nothing, in any mode")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        const MissionPlan before = world.missions.plan(1);
        SUBCASE("armed") {
            world.vehicle.armed = true;
            for (const uint32_t mode : {3u, 4u, 0x04040000u}) {
                world.vehicle.mode = mode;
                world.run(1500ms);
                const auto answer = world.upload(another());
                REQUIRE(answer.size() == 3);
                for (const Uploaded &one : answer) {
                    CHECK(one.how == How::NotSent);
                    CHECK(contains(one.why, "armed"));
                }
                std::vector<Uploaded> cleared;
                world.missions.clear(1, {Part::Mission}, [&](const auto &all) { cleared = all; });
                world.run(5s);
                REQUIRE(cleared.size() == 1);
                CHECK(cleared[0].how == How::NotSent);
            }
        }
        SUBCASE("its last heartbeat is older than 3 s") {
            world.beats = false;
            world.run(3200ms);
            REQUIRE(!world.engine.vehicle(1)->lost);
            const auto answer = world.upload(another());
            REQUIRE(answer.size() == 3);
            CHECK(answer[0].how == How::NotSent);
        }
        CHECK(written(world) == 0);
        CHECK(same(world.missions.plan(1), before));
    }
}

TEST_CASE("uploads: it is armed in the middle: nothing more is sent, and it is unknown what is there")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        std::optional<size_t> atArming;
        world.meanwhile = [&]() {
            if (!atArming && world.vehicle.items.size() == 3) {
                world.vehicle.armed = true;
                world.wire->handler->received(world.vehicle.heartbeat(), 1);
                atArming = world.vehicle.items.size();
            }
        };
        const auto answer = world.upload(another());
        REQUIRE(answer.size() == 3);
        REQUIRE(atArming);
        CHECK(world.vehicle.items.size() == *atArming);
        CHECK(answer[0].how == How::Unknown);
        CHECK(contains(answer[0].why, "armed"));
        CHECK(answer[1].how == How::NotSent);
        CHECK(answer[2].how == How::NotSent);
        CHECK(world.warns(Kind::Untrusted, Part::Mission));
        CHECK(!world.warns(Kind::Untrusted, Part::Fence));
        world.run(15s);
        CHECK(world.vehicle.items.size() == *atArming);
        CHECK(world.vehicle.counts.size() == 1);
        CHECK(world.warns(Kind::Untrusted, Part::Mission));

        world.vehicle.armed = false;                    // now it is read, and only read
        world.run(30s);
        CHECK(world.vehicle.counts.size() == 1);
        CHECK(world.warns(Kind::Untrusted, Part::Mission) == (autopilot == kArduPilot));
    }
}

TEST_CASE("uploads: the link is cut in the middle: unknown. When it is back it is only read, and that tells what is there")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        Store store;
        MissionWorld world(with(autopilot), &store);
        world.load();
        std::vector<Uploaded> answer;
        cutAt(world, another(), 4, &answer);
        world.vehicle.reboots();
        world.off(12s);
        REQUIRE(answer.size() == 3);
        CHECK(answer[0].how == How::Unknown);
        CHECK(answer[0].has == Has::Unknown);
        CHECK(answer[1].how == How::NotSent);
        CHECK(world.warns(Kind::Untrusted, Part::Mission));
        CHECK(store.mark().state == Mark::Uploading);
        const int before = written(world);
        world.run(40s);
        CHECK(written(world) == before);
        CHECK(world.allRight());
        CHECK(world.warns(Kind::Untrusted, Part::Mission) == (autopilot == kArduPilot));

        if (autopilot == kArduPilot) {                  // it stays, whatever happens but an upload that is confirmed
            CHECK(store.mark().state == Mark::Untrusted);
            world.load();
            world.off(6s);
            world.run(20s);
            world.vehicle.reboots();
            world.vehicle.armed = true;
            world.run(3s);
            world.vehicle.armed = false;
            world.run(3s);
            world.load();
            CHECK(world.warns(Kind::Untrusted, Part::Mission));
            CHECK(!world.warns(Kind::Unverified, Part::Mission));       // the stronger one is enough
            world.vehicle.refuses[{Part::Mission, 0}] = MAV_MISSION_UNSUPPORTED;
            CHECK(!world.upload(another()).at(0).uploaded());
            CHECK(world.warns(Kind::Untrusted, Part::Mission));
            world.vehicle.refuses.clear();
        }
        CHECK(allUploaded(world.upload(another())));
        CHECK(!world.warns(Kind::Untrusted, Part::Mission));
        CHECK(store.mark().state == Mark::Verified);
    }
}

TEST_CASE("uploads: cut after the last item: the whole new plan is there, and that is found out")
{
    MissionWorld world(with(kArduPilot));
    world.load();
    const MissionPlan plan = another();
    std::vector<Uploaded> answer;
    cutAt(world, plan, 12, &answer);
    world.off(12s);
    REQUIRE(answer.size() == 3);
    CHECK(answer[0].how == How::Unknown);
    CHECK(world.warns(Kind::Untrusted, Part::Mission));
    world.run(40s);
    CHECK(!world.warns(Kind::Untrusted, Part::Mission));
    CHECK(!world.warns(Kind::Unverified, Part::Mission));
}

TEST_CASE("uploads: another vehicle comes back with the id: what is open is not decided by its plan")
{
    Store store;
    MissionWorld world(with(kArduPilot), &store);
    world.load();
    const MissionPlan plan = another();
    cutAt(world, plan, 4);
    world.beats = world.vehicle.answers = false;
    world.run(12s);
    world.vehicle = with(kArduPilot);                   // it has a plan that is like the old one, whole
    world.vehicle.uid = "the other";
    world.beats = true;
    world.run(40s);
    world.load();
    CHECK(!world.warns(Kind::Untrusted, Part::Mission));
    CHECK(world.warns(Kind::Unverified, Part::Mission));
    REQUIRE(store.kept.size() >= 1);
    const bool waits = std::any_of(store.kept.begin(), store.kept.end(), [](const auto &one) { return one.second[0].state == Mark::Uploading; });
    CHECK(waits);                                       // the first one is still to be read
}

TEST_CASE("uploads: the mark is on the disk before the first message. When that fails nothing is sent")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        Store store;
        MissionWorld world(with(autopilot), &store);
        world.load();
        const MissionPlan plan = another();
        SUBCASE("it is written") {
            int marked = 0;
            store.saved = [&](const dh::MissionMarks &marks) {
                for (const Part part : kParts) {
                    if (marks[size_t(part)].state == Mark::Uploading) {
                        ++marked;
                        CHECK(countsOf(world, part) == 0);
                        CHECK(same(marks[size_t(part)].sent, plan[part]));
                        CHECK(marks[size_t(part)].print);
                    }
                }
            };
            CHECK(allUploaded(world.upload(plan)));
            CHECK(marked == 3);
            for (const Part part : kParts) {
                CHECK(store.mark(part).state == Mark::Verified);
            }
        }
        SUBCASE("the disk is full") {
            store.fails = "no space left on device";
            const auto answer = world.upload(plan);
            REQUIRE(answer.size() == 3);
            for (const Uploaded &one : answer) {
                CHECK(one.how == How::NotSent);
                CHECK(contains(one.why, "no space left on device"));
            }
            CHECK(written(world) == 0);
        }
        SUBCASE("another program has it: nothing is uploaded, and reading goes on") {
            store.wrong = "another program uses it";
            const auto answer = world.upload(plan);
            REQUIRE(answer.size() == 3);
            CHECK(answer[0].how == How::NotSent);
            CHECK(contains(answer[0].why, "another program uses it"));
            CHECK(written(world) == 0);
            CHECK(store.saves == 0);
            world.load();
            CHECK(world.allRight());
        }
    }
}

TEST_CASE("uploads: the program has ended in the middle. The next one reads, and knows what is there")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        Store store;
        MissionVehicle vehicle = with(autopilot);
        vehicle.changesValues = true;
        std::optional<MissionWorld> world(std::in_place, vehicle, &store);
        world->load();
        MissionPlan plan = another();
        plan.mission[2].params[3] = 45;                 // ArduPilot will change it
        const int last = autopilot == kPx4 ? 11 : 12;
        bool untrusted = false;
        SUBCASE("in the middle") { cutAt(*world, plan, 4); untrusted = autopilot == kArduPilot; }
        SUBCASE("after the last item") { cutAt(*world, plan, last); }
        vehicle = world->vehicle;
        vehicle.reboots();
        world.reset();
        REQUIRE(store.mark().state == Mark::Uploading);

        MissionWorld next(vehicle, &store);
        next.load();
        next.run(3s);
        CHECK(next.warns(Kind::Untrusted, Part::Mission) == untrusted);
        CHECK(store.mark().state != Mark::Uploading);
        CHECK(written(next) == 0);
        MissionWorld third(vehicle, &store);
        third.load();
        third.run(3s);
        CHECK(third.warns(Kind::Untrusted, Part::Mission) == untrusted);
        MissionVehicle other = vehicle;                 // it is not about another vehicle
        other.uid = "the other";
        MissionWorld fourth(other, &store);
        fourth.load();
        fourth.run(3s);
        CHECK(!fourth.warns(Kind::Untrusted, Part::Mission));
        CHECK(fourth.warns(Kind::Unverified, Part::Mission));
    }
}

TEST_CASE("uploads: a plan that is not from here is not verified")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        Store store;
        MissionWorld world(with(autopilot), &store);
        world.load();
        for (const Part part : kParts) {
            CHECK(world.warns(Kind::Unverified, part));
        }
        const MissionPlan plan = another();
        REQUIRE(allUploaded(world.upload(plan)));
        CHECK(world.missions.warnings(1).empty());

        MissionWorld next(world.vehicle, &store);
        next.load();
        next.run(3s);
        CHECK(next.missions.warnings(1).empty());
        next.vehicle.has[Part::Mission].back().z = 80;                  // another station, as many items
        next.vehicle.ids[Part::Mission] = 4712;
        next.load();
        CHECK(next.warns(Kind::Unverified, Part::Mission));
        CHECK(!next.warns(Kind::Unverified, Part::Fence));
    }
    Store store;
    MissionWorld empty(MissionVehicle(kPx4), &store);
    empty.load();
    CHECK(empty.missions.warnings(1).empty());
}

TEST_CASE("uploads: a vehicle without a number: nothing goes to the disk, and the next program does not know its plan")
{
    for (const bool answers : {true, false}) {
        CAPTURE(answers);
        Store store;
        MissionVehicle vehicle = with(kArduPilot);
        vehicle.uid = answers ? std::optional<std::string>("") : std::nullopt;
        MissionWorld world(vehicle, &store);
        world.load();
        CHECK(allUploaded(world.upload(another())));
        CHECK(world.missions.warnings(1).empty());
        CHECK(store.kept.empty());
        MissionWorld next(world.vehicle, &store);
        next.load();
        CHECK(next.warns(Kind::Unverified, Part::Mission));
    }
}

TEST_CASE("uploads: before arming ArduPilot is read again")
{
    Store store;
    MissionWorld world(with(kArduPilot), &store);
    world.load();
    REQUIRE(allUploaded(world.upload(another())));
    const auto arm = [&]() {
        world.vehicle.armed = true;
        world.run(2s);
        world.vehicle.armed = false;
        world.run(2s);
    };
    SUBCASE("the same plan") {
        const size_t lists = world.vehicle.lists.size();
        const auto checked = world.check();
        CHECK(checked.ok);
        CHECK(checked.why == "");
        CHECK(world.vehicle.lists.size() == lists + 3);
        arm();
        CHECK(world.missions.warnings(1).empty());
    }
    SUBCASE("another one with as many items") {
        world.vehicle.has[Part::Mission].back().z = 80;
        world.run(31s);                 // within half a minute of the reading it is only counted, and this is not seen (#137)
        const auto checked = world.check();
        CHECK(!checked.ok);
        CHECK(contains(checked.why, "mission"));
        CHECK(world.warns(Kind::Unverified, Part::Mission));
        CHECK(world.missions.plan(1).mission.back().z == 80);
    }
    SUBCASE("it does not answer: that stays, armed or not, and in the next program") {
        world.vehicle.answers = false;
        CHECK(!world.check().ok);
        world.vehicle.answers = true;
        CHECK(world.warns(Kind::RecheckFailed, Part::Mission));
        arm();
        world.load();
        CHECK(world.warns(Kind::RecheckFailed, Part::Mission));
        MissionWorld next(world.vehicle, &store);
        next.load();
        next.run(3s);
        CHECK(next.warns(Kind::RecheckFailed, Part::Mission));
        CHECK(next.check().ok);
        CHECK(next.missions.warnings(1).empty());
    }
    SUBCASE("armed without it, for example with the remote control") {
        arm();
        for (const Part part : kParts) {
            CHECK(world.warns(Kind::RecheckFailed, part));
        }
        CHECK(world.check().ok);
        CHECK(!world.warns(Kind::RecheckFailed, Part::Mission));
    }
    SUBCASE("more than 30 s before") {
        REQUIRE(world.check().ok);
        world.run(31s);
        arm();
        CHECK(world.warns(Kind::RecheckFailed, Part::Mission));
    }
    SUBCASE("before the link was cut") {
        REQUIRE(world.check().ok);
        world.off(5s);
        world.run(2s);
        arm();
        CHECK(world.warns(Kind::RecheckFailed, Part::Mission));
    }
}

TEST_CASE("uploads: before arming PX4 is not read when its ids are the right ones")
{
    MissionWorld world(with(kPx4));
    world.vehicle.saysCurrent = true;
    world.load();
    REQUIRE(allUploaded(world.upload(another())));
    world.run(2s);
    const size_t lists = world.vehicle.lists.size();
    CHECK(world.check().ok);
    CHECK(world.vehicle.lists.size() == lists);
    SUBCASE("another station has changed it") {
        world.vehicle.has[Part::Rally].pop_back();
        world.vehicle.ids[Part::Rally] = 4712;
        world.run(2s);
        CHECK(!world.check().ok);
        CHECK(world.warns(Kind::Unverified, Part::Rally));
    }
    SUBCASE("it has not said them for more than 3 s: read") {
        world.vehicle.saysCurrent = false;
        world.run(4s);
        CHECK(world.check().ok);
        CHECK(world.vehicle.lists.size() == lists + 3);
    }
    SUBCASE("armed without it: there is nothing to warn of") {
        world.vehicle.armed = true;
        world.run(2s);
        CHECK(world.missions.warnings(1).empty());
    }
}

TEST_CASE("uploads: a part that was uploaded from here is gone: not good before arming, until it is uploaded again or the user says that it is right")
{
    for (const uint8_t autopilot : kBoth) {
        for (const Part part : kParts) {
            CAPTURE(int(autopilot));
            CAPTURE(int(part));
            const MissionPlan plan = another();
            MissionPlan without = plan;
            without[part].clear();
            // Another station has erased it, or the vehicle has lost it
            const auto vanishes = [part](MissionWorld &world) {
                world.vehicle.has[part].resize(!world.vehicle.px4() && part == Part::Mission ? 1 : 0);
                world.vehicle.ids[part] = 0;
                world.run(2s);
            };
            const auto isGone = [part](MissionWorld &world) {
                const auto checked = world.check();
                CHECK(!checked.ok);
                CHECK(contains(checked.why, dh::missionPartName(part)));
                for (const Part one : kParts) {
                    CHECK(world.warns(Kind::Gone, one) == (one == part));
                }
            };
            Store store;
            MissionVehicle vehicle = with(autopilot);
            vehicle.saysCurrent = true;
            MissionWorld world(vehicle, &store);
            world.load();
            REQUIRE(allUploaded(world.upload(plan)));
            REQUIRE(world.check().ok);
            CHECK(!world.missions.confirmGone(1, part).empty());        // it is there
            vanishes(world);
            isGone(world);
            isGone(world);                                              // it does not wear off
            world.vehicle.armed = true;
            world.run(2s);
            world.vehicle.armed = false;
            world.run(2s);
            isGone(world);
            for (const bool uploads : {true, false}) {
                CAPTURE(uploads);
                Store same = store;
                MissionWorld next(world.vehicle, &same);                // the next program
                next.run(3s);
                next.load();
                isGone(next);
                if (uploads) {
                    CHECK(allUploaded(next.upload(plan)));
                } else {
                    CHECK(next.missions.confirmGone(1, part) == "");
                }
                CHECK(next.missions.warnings(1).empty());
                CHECK(next.check().ok);
                MissionWorld third(next.vehicle, &same);
                third.run(3s);
                third.load();
                CHECK(third.check().ok);
                if (!uploads) {                                         // that nothing is there is right, and not anything else
                    third.vehicle.has[part] = world.vehicle.px4() || part != Part::Mission ? plan[part] : dh::missionToVehicle(autopilot, plan[part], MissionWorld::home());
                    third.vehicle.ids[part] = 4712;
                    third.run(2s);
                    CHECK(!third.check().ok);
                    CHECK(third.warns(Kind::Unverified, part));
                }
            }
            // An upload that is broken off does not make it good
            world.vehicle.refuses[{part, 1}] = MAV_MISSION_UNSUPPORTED;
            CHECK(!allUploaded(world.upload(plan)));
            CHECK(!world.check().ok);
        }
    }
}

TEST_CASE("uploads: a part is gone, and the upload that should bring it back is cut off: still not good")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        REQUIRE(allUploaded(world.upload(another())));
        world.vehicle.has[Part::Mission].resize(world.vehicle.px4() ? 0 : 1);
        world.vehicle.ids[Part::Mission] = 0;
        world.load();
        world.vehicle.items.clear();
        cutAt(world, another(), 0);
        world.vehicle.reboots();
        world.vehicle.has[Part::Mission].resize(world.vehicle.px4() ? 0 : 1);
        world.off(20s);
        world.run(60s);
        REQUIRE(world.status().state == State::Complete);
        REQUIRE(world.missions.plan(1).mission.empty());
        CHECK(!world.check().ok);
    }
}

TEST_CASE("uploads: what could not be written down does not count either after another vehicle was there")
{
    for (const uint8_t autopilot : kBoth) {
        for (const bool confirms : {true, false}) {
            CAPTURE(int(autopilot));
            CAPTURE(confirms);
            Store store;
            MissionWorld world(with(autopilot), &store);
            world.load();
            REQUIRE(allUploaded(world.upload(another())));
            const auto comes = [&world](const MissionVehicle &vehicle) {
                world.beats = world.vehicle.answers = false;
                world.run(12s);
                world.vehicle = vehicle;
                world.beats = world.vehicle.answers = true;
                world.run(40s);
                world.load();
            };
            if (confirms) {
                world.vehicle.has[Part::Mission].resize(world.vehicle.px4() ? 0 : 1);
                world.vehicle.ids[Part::Mission] = 0;
                world.load();
                REQUIRE(world.warns(Kind::Gone, Part::Mission));
            }
            store.fails = "no space left on device";
            if (confirms) {
                CHECK(contains(world.missions.confirmGone(1, Part::Mission), "no space left on device"));
            } else {
                for (const Uploaded &one : world.upload(another())) {
                    CHECK(one.how == How::NotSent);
                }
            }
            CHECK(world.warns(Kind::Gone, Part::Mission) == confirms);
            const MissionVehicle first = world.vehicle;
            MissionVehicle other = with(autopilot);
            other.uid = "the other";
            comes(other);
            REQUIRE(world.warns(Kind::Unverified, Part::Mission));      // it is known that this is another one
            comes(first);
            CHECK(world.warns(Kind::Gone, Part::Mission) == confirms);
            CHECK(world.check().ok == !confirms);
            for (const Part part : kParts) {
                CHECK(!world.warns(Kind::Untrusted, part));
            }
            if (confirms) {                                             // there is room again
                store.fails.clear();
                CHECK(world.missions.confirmGone(1, Part::Mission) == "");
                comes(other);
                comes(first);
                CHECK(world.check().ok);
            }
        }
    }
}

TEST_CASE("uploads: a part was uploaded and could not be read afterwards, and then it is gone")
{
    for (const Part part : kParts) {
        for (const bool restarts : {false, true}) {
            CAPTURE(int(part));
            CAPTURE(restarts);
            Store store;
            MissionWorld world(with(kPx4), &store);                     // only PX4 proves an upload without a reading
            world.load();
            world.toApp = [part](const auto &message) { return isItem(message, part) ? 0 : 1; };
            REQUIRE(allUploaded(world.upload(another())));
            REQUIRE(world.warns(Kind::ChangesUnknown, part));
            CHECK(!world.warns(Kind::Gone, part));                      // it was not read: nobody knows
            world.vehicle.has[part].clear();
            world.vehicle.ids[part] = 0;
            world.toApp = [](const auto &) { return 1; };
            MissionWorld next(world.vehicle, &store);
            next.run(3s);
            MissionWorld &now = restarts ? next : world;
            now.load();
            CHECK(now.warns(Kind::Gone, part));
            const auto checked = now.check();
            CHECK(!checked.ok);
            CHECK(contains(checked.why, dh::missionPartName(part)));
            CHECK(now.missions.confirmGone(1, part) == "");
            CHECK(!now.warns(Kind::Gone, part));
            CHECK(now.check().ok);
        }
    }
}

TEST_CASE("uploads: what was erased from here is not gone")
{
    for (const uint8_t autopilot : kBoth) {
        for (const bool clears : {true, false}) {
            CAPTURE(int(autopilot));
            CAPTURE(clears);
            Store store;
            MissionVehicle vehicle = with(autopilot);
            vehicle.saysCurrent = true;
            MissionWorld world(vehicle, &store);
            world.load();
            REQUIRE(allUploaded(world.upload(another())));
            if (clears) {
                world.missions.clear(1, {Part::Mission, Part::Fence, Part::Rally}, {});
                world.run(20s);
            } else {
                CHECK(allUploaded(world.upload({})));
            }
            CHECK(world.missions.warnings(1).empty());
            CHECK(world.check().ok);
            MissionWorld next(world.vehicle, &store);
            next.run(3s);
            next.load();
            CHECK(next.missions.warnings(1).empty());
            CHECK(next.check().ok);
        }
    }
}

TEST_CASE("uploads: before arming a PX4 that says no ids is read again: 0 is not the same plan")
{
    MissionWorld world(with(kPx4));
    world.vehicle.saysCurrent = true;
    world.vehicle.saysIds = false;
    world.load();
    REQUIRE(allUploaded(world.upload(another())));
    world.run(2s);
    const size_t lists = world.vehicle.lists.size();
    CHECK(world.check().ok);
    CHECK(world.vehicle.lists.size() == lists + 3);
    for (const Part part : kParts) {
        CAPTURE(int(part));
        MissionWorld other(with(kPx4));
        other.vehicle.saysCurrent = true;
        other.vehicle.saysIds = false;
        other.load();
        REQUIRE(allUploaded(other.upload(another())));
        other.vehicle.has[part].back().x += 100000;             // another station, as many items
        other.run(2s);
        CHECK(!other.check().ok);
        CHECK(other.warns(Kind::Unverified, part));
    }
}

TEST_CASE("uploads: ArduPilot goes on at the number of the old mission, unless MIS_RESTART is 1")
{
    MissionWorld world(with(kArduPilot));
    world.vehicle.current = 3;
    world.load();
    CHECK(!world.missions.current(1));                  // it does not say it by itself
    SUBCASE("0") {
        REQUIRE(allUploaded(world.upload(another())));
        world.run(4s);
        CHECK(world.warns(Kind::StartsInTheMiddle, Part::Mission));
        REQUIRE(world.missions.current(1));
        CHECK(world.missions.current(1)->item == 3);
        CHECK(world.missions.current(1)->total == 12);
        world.vehicle.current = 1;
        world.run(2s);
        CHECK(!world.warns(Kind::StartsInTheMiddle, Part::Mission));
    }
    SUBCASE("1") {
        world.vehicle.restart = 1;
        REQUIRE(allUploaded(world.upload(another())));
        world.run(4s);
        CHECK(!world.warns(Kind::StartsInTheMiddle, Part::Mission));
    }
    SUBCASE("it is not known") {
        world.vehicle.restart.reset();
        REQUIRE(allUploaded(world.upload(another())));
        world.run(4s);
        CHECK(world.warns(Kind::StartsInTheMiddle, Part::Mission));
    }
    SUBCASE("it has not begun") {
        world.vehicle.current = 0;
        REQUIRE(allUploaded(world.upload(another())));
        world.run(4s);
        CHECK(!world.warns(Kind::StartsInTheMiddle, Part::Mission));
    }
}

TEST_CASE("uploads: one at a time: a second one is not sent, a reading waits")
{
    MissionWorld world(with(kArduPilot));
    world.load();
    std::vector<Uploaded> first, second;
    const MissionPlan plan = another();
    world.missions.upload(1, plan, MissionWorld::home(), [&](const auto &all) { first = all; });
    world.missions.upload(1, another(3), MissionWorld::home(), [&](const auto &all) { second = all; });
    CHECK(second.empty());                              // from tick()
    world.run(500ms);
    REQUIRE(second.size() == 3);
    CHECK(second[0].how == How::NotSent);
    world.missions.load(1);
    world.run(60s);
    CHECK(allUploaded(first));
    CHECK(world.vehicleHas(plan));
    CHECK(world.allRight());
}

TEST_CASE("uploads: a vehicle that was never heard")
{
    MissionWorld world(with(kArduPilot));
    std::vector<Uploaded> answer;
    std::optional<dh::Missions::Checked> checked;
    world.missions.upload(9, another(), MissionWorld::home(), [&](const auto &all) { answer = all; });
    world.missions.checkBeforeArm(9, [&](const auto &one) { checked = one; });
    world.run(30s);
    REQUIRE(answer.size() == 3);
    CHECK(answer[0].how == How::NotSent);
    REQUIRE(checked);
    CHECK(!checked->ok);
}

TEST_CASE("uploads: it comes back and does not say its number any more: nothing is sent, because nobody knows whose the mark would be")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        Store store;
        MissionWorld world(with(autopilot), &store);
        world.load();
        REQUIRE(allUploaded(world.upload(another())));
        world.vehicle.uid.reset();
        world.off(12s);
        world.run(10s);
        const int before = written(world);
        const auto answer = world.upload(another(5));
        REQUIRE(answer.size() == 3);
        for (const Uploaded &one : answer) {
            CHECK(one.how == How::NotSent);
            CHECK(contains(one.why, "same vehicle"));
        }
        CHECK(written(world) == before);
        world.vehicle.uid = "drone";                    // it does again after the next loss
        world.off(12s);
        world.run(3s);
        CHECK(allUploaded(world.upload(another(5))));
    }
}

TEST_CASE("uploads: it was lost before it had said its number: what is on the disk about it is known all the same")
{
    Store store;
    {
        MissionWorld before(with(kArduPilot), &store);
        before.load();
        before.vehicle.refuses[{Part::Mission, 3}] = MAV_MISSION_UNSUPPORTED;
        REQUIRE(before.upload(another()).at(0).has == Has::Mixed);
    }
    REQUIRE(store.mark().state == Mark::Untrusted);
    MissionVehicle vehicle = with(kArduPilot);
    vehicle.uid.reset();                                // the question or the answer is lost
    MissionWorld world(vehicle, &store);
    world.load();
    CHECK(!world.warns(Kind::Untrusted, Part::Mission));
    world.vehicle.uid = "drone";
    world.off(6s);
    world.run(5s);
    CHECK(world.warns(Kind::Untrusted, Part::Mission));
    CHECK(allUploaded(world.upload(another())));
    CHECK(store.mark().state == Mark::Verified);
}

TEST_CASE("uploads: after one that has failed late questions get no answer")
{
    MissionWorld world(with(kArduPilot));
    world.load();
    world.vehicle.keepsOld = true;
    REQUIRE(world.upload(another()).at(2).how == How::Failed);
    mavlink_message_t count{};
    for (const auto &[at, message] : world.asked) {
        if (message.msgid == MAVLINK_MSG_ID_MISSION_COUNT) {
            count = message;
        }
    }
    const size_t before = world.vehicle.items.size();
    world.vehicle.handle(count);
    world.run(3s);
    CHECK(world.vehicle.items.size() == before);
}

// Whose plan is it: #203, and what the review of #196 has found

TEST_CASE("missions: another vehicle comes back with the id: the plan of the first one is not shown as its own")
{
    for (const bool numbers : {true, false}) {              // without them: nobody can say that it is another one
        CAPTURE(numbers);
        Store store;
        MissionWorld world(with(kArduPilot), numbers ? &store : nullptr);
        world.load();
        REQUIRE(world.status().state == State::Complete);
        const uint8_t one = kArduPilot;
        world.beats = world.vehicle.answers = false;
        world.run(5s);
        for (const Part part : kParts) {
            CHECK(world.status(part).state == State::Outdated);
            CHECK(contains(world.status(part).why, "lost"));
        }
        world.vehicle = MissionVehicle(one, 5, 0, 1);
        world.vehicle.uid = "the other";
        world.beats = true;
        for (int i = 0; i < 300; ++i) {
            world.step();
            for (const Part part : kParts) {
                CHECK((world.status(part).state != State::Complete || world.missions.plan(1)[part].size() == (part == Part::Mission ? 5 : part == Part::Fence ? 0 : 1)));
            }
        }
        for (const Part part : kParts) {                    // it was read by itself
            CHECK(world.status(part).state == State::Complete);
        }
    }
}

TEST_CASE("missions: another vehicle comes back armed: the plan of the first one is gone, and nothing is asked for until it is disarmed")
{
    Store store;
    MissionWorld world(with(kArduPilot), &store);
    world.load();
    world.beats = world.vehicle.answers = false;
    world.run(5s);
    world.vehicle = MissionVehicle(kArduPilot, 5, 0, 1);
    world.vehicle.uid = "the other";
    world.vehicle.armed = true;
    world.beats = true;
    world.run(20s);
    CHECK(world.vehicle.lists.empty());
    CHECK(world.status().state == State::Outdated);
    CHECK(contains(world.status().why, "another vehicle"));
    CHECK(world.missions.plan(1).mission.empty());
    CHECK_FALSE(world.missions.home(1));
    world.vehicle.armed = false;
    world.run(20s);
    CHECK(world.status().state == State::Complete);
    CHECK(world.missions.plan(1).mission.size() == 5);
}

TEST_CASE("missions: the same vehicle comes back: outdated, and read again. Armed: only outdated until it is disarmed, unless somebody asks")
{
    for (const uint8_t autopilot : kBoth) {
        for (const bool armed : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(armed);
            Store store;
            MissionWorld world(with(autopilot), &store);
            world.load();
            world.beats = world.vehicle.answers = false;
            world.run(5s);
            CHECK(world.status().state == State::Outdated);
            CHECK(world.missions.plan(1).mission.size() == 8);          // the last one that is known
            world.vehicle.answers = world.beats = true;
            world.vehicle.lists.clear();
            if (armed) {
                world.vehicle.armed = true;
                world.run(20s);
                CHECK(world.vehicle.lists.empty());
                CHECK(world.status().state == State::Outdated);
                if (autopilot == kPx4) {                    // one way for each
                    world.missions.load(1);
                } else {
                    world.vehicle.armed = false;
                }
            }
            world.run(20s);
            CHECK(world.status().state == State::Complete);
            CHECK(world.vehicle.lists.size() == 3);
        }
    }
}

TEST_CASE("missions: lost while it is read: read again from the beginning when it is back, and not while it is armed")
{
    for (const uint8_t autopilot : kBoth) {
        for (const bool armed : {false, true}) {
            CAPTURE(int(autopilot));
            CAPTURE(armed);
            MissionWorld world(with(autopilot));
            world.missions.load(1);
            for (int i = 0; i < 100 && world.vehicle.reads.size() < 3; ++i) {
                world.step();
            }
            world.beats = world.vehicle.answers = false;
            world.run(5s);
            CHECK(world.status().state == State::Incomplete);
            world.vehicle.answers = world.beats = true;
            world.vehicle.lists.clear();
            if (armed) {
                world.vehicle.armed = true;
                world.run(20s);
                CHECK(world.vehicle.lists.empty());
                CHECK(world.status().state == State::Incomplete);
                world.vehicle.armed = false;
            }
            world.run(20s);
            CHECK(world.status().state == State::Complete);
        }
    }
}

TEST_CASE("uploads: another vehicle has come back: what is there is not judged by the plan of the first one")
{
    MissionWorld world(with(kArduPilot));                   // without numbers
    world.load();
    world.beats = world.vehicle.answers = false;
    world.run(5s);
    world.vehicle = MissionVehicle(kArduPilot, 5, 0, 1);
    world.vehicle.refuses[{Part::Mission, 0}] = MAV_MISSION_DENIED;
    world.vehicle.lists.clear();
    world.beats = true;
    world.step();
    const auto answer = world.upload(another());            // before it was read again
    REQUIRE(answer.size() == 3);
    CHECK(answer[0].has != Has::Old);
    CHECK(answer[0].has != Has::New);
}

TEST_CASE("missions: heard at two addresses: a transfer ends at once, and does not go on with the other vehicle")
{
    enum What { Loads, Uploads, Checks };
    for (const uint8_t autopilot : kBoth) {
        for (const What what : {Loads, Uploads, Checks}) {
            CAPTURE(int(autopilot));
            CAPTURE(int(what));
            MissionWorld world(MissionVehicle(autopilot, 30, 4, 3));
            world.second = MissionVehicle(autopilot, 30, 0, 0);
            std::optional<std::vector<Uploaded>> uploaded;
            std::optional<dh::Missions::Checked> checked;
            if (what == Loads) {
                world.missions.load(1);
            } else if (what == Uploads) {
                world.missions.upload(1, another(40), MissionWorld::home(), [&](const auto &all) { uploaded = all; });
            } else {
                world.missions.checkBeforeArm(1, [&](const auto &one) { checked = one; });
            }
            const auto &moves = what == Uploads ? world.vehicle.items : world.vehicle.reads;
            for (int i = 0; i < 300 && moves.size() < 5; ++i) {
                world.step();
            }
            REQUIRE(moves.size() >= 5);
            world.secondSpeaks = true;
            for (int i = 0; i < 20 && !world.engine.vehicle(1)->twoAddresses; ++i) {
                world.step();
            }
            REQUIRE(world.engine.vehicle(1)->twoAddresses);
            world.step();
            CHECK_FALSE(world.loading());
            CHECK(world.status().state == State::Incomplete);
            CHECK(contains(world.status().why, "two addresses"));
            if (what == Uploads) {
                REQUIRE(uploaded);
                CHECK(uploaded->at(0).how == How::Unknown);
                CHECK(uploaded->at(0).has == Has::Unknown);
                CHECK(contains(uploaded->at(0).why, "two addresses"));
                CHECK(uploaded->at(1).how == How::NotSent);
            } else if (what == Checks) {
                REQUIRE(checked);
                CHECK_FALSE(checked->ok);
            }
            const size_t before = world.asked.size();
            world.run(6s);
            CHECK(world.asked.size() == before);            // SameIdOnLink by now
            // Only the other one is left: an item of ours is for nobody any more
            world.firstSpeaks = false;
            world.run(60s);
            CHECK(world.second.items.empty());
            CHECK(world.second.counts.empty());
        }
    }
}

TEST_CASE("missions: a complete plan is outdated while the vehicle is heard at two addresses")
{
    MissionWorld world(with(kArduPilot));
    world.load();
    world.secondSpeaks = true;
    world.run(3s);
    REQUIRE(world.engine.vehicle(1)->twoAddresses);
    CHECK(world.status().state == State::Outdated);
    CHECK(contains(world.status().why, "two addresses"));
}

TEST_CASE("uploads: the mission alone: the geofence and the rally points in the vehicle stay, and nothing is sent about them")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        REQUIRE(allUploaded(world.upload(another())));
        const auto fence = world.vehicle.has[Part::Fence], rally = world.vehicle.has[Part::Rally];
        REQUIRE(fence.size() == 6);
        REQUIRE(rally.size() == 2);
        world.vehicle.counts.clear();
        world.vehicle.items.clear();
        world.vehicle.lists.clear();

        MissionPlan plan{waypoints(9, 70), {}, {}};
        const auto answer = world.upload(plan, {Part::Mission});
        CHECK(same(world.vehicle.has[Part::Fence], fence));
        CHECK(same(world.vehicle.has[Part::Rally], rally));
        REQUIRE(answer.size() == 1);
        CHECK(answer[0].part == Part::Mission);
        CHECK(answer[0].how == How::Uploaded);
        CHECK(answer[0].has == Has::New);
        CHECK(world.vehicle.counts == std::vector<std::pair<Part, int>>{{Part::Mission, autopilot == kPx4 ? 9 : 10}});
        CHECK(world.vehicle.lists == std::vector<Part>{Part::Mission});
        CHECK(std::all_of(world.vehicle.items.begin(), world.vehicle.items.end(), [](const auto &one) { return one.first == Part::Mission; }));
        CHECK(world.allRight());
        CHECK(world.missions.plan(1).mission.size() == 9);
        CHECK(world.missions.plan(1).fence.size() == 6);
        CHECK(world.missions.warnings(1).empty());      // what was confirmed of the others still is
        CHECK(world.check().ok);
    }
}

TEST_CASE("uploads: some parts: what is asked for and empty is erased. What the plan has of another part does not count")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        const auto mission = world.vehicle.has[Part::Mission];
        MissionPlan plan;
        plan.mission.clear();       // `= {{...}}`: GCC 13 with ASan is wrong about its bounds
        plan.mission.push_back({MAV_CMD_NAV_RALLY_POINT, MAV_FRAME_GLOBAL, 1, {}, 0, 0, 0});        // would be refused
        plan.rally = another().rally;
        const auto answer = world.upload(plan, {Part::Rally, Part::Fence, Part::Rally});
        REQUIRE(answer.size() == 2);
        CHECK(answer[0].part == Part::Rally);
        CHECK(answer[0].uploaded());
        CHECK(answer[1].part == Part::Fence);
        CHECK(answer[1].uploaded());
        CHECK(world.vehicle.has[Part::Fence].empty());
        CHECK(world.vehicle.has[Part::Rally].size() == 2);
        CHECK(same(world.vehicle.has[Part::Mission], mission));
        CHECK(world.vehicle.counts == std::vector<std::pair<Part, int>>{{Part::Rally, 2}, {Part::Fence, 0}});
        CHECK(world.status(Part::Mission).state == State::None);

        const int before = written(world);
        std::optional<std::vector<Uploaded>> none;
        world.missions.upload(1, another(), MissionWorld::home(), {}, [&none](const auto &all) { none = all; });
        world.run(5s);
        REQUIRE(none);
        CHECK(none->empty());
        CHECK(written(world) == before);
    }
}

TEST_CASE("uploads: the mission alone is broken off: the others are not in doubt, and the answer is about the mission")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        REQUIRE(allUploaded(world.upload(another())));
        const auto fence = world.vehicle.has[Part::Fence];
        world.vehicle.items.clear();
        std::vector<Uploaded> answer;
        world.missions.upload(1, {waypoints(30, 70), {}, {}}, MissionWorld::home(), {Part::Mission}, [&answer](const auto &all) { answer = all; });
        for (int i = 0; i < 600 && world.vehicle.items.size() < 5; ++i) {
            world.step();
        }
        REQUIRE(world.vehicle.items.size() == 5);
        world.vehicle.reboots();
        world.off(60s);
        REQUIRE(answer.size() == 1);
        CHECK(answer[0].part == Part::Mission);
        CHECK(answer[0].how == How::Unknown);
        CHECK(world.warns(Kind::Untrusted, Part::Mission));
        CHECK(!world.warns(Kind::Untrusted, Part::Fence));
        CHECK(!world.warns(Kind::Untrusted, Part::Rally));
        world.run(60s);
        CHECK(same(world.vehicle.has[Part::Fence], fence));
        CHECK(world.allRight());

        world.vehicle.armed = true;
        world.run(2s);
        const auto armed = world.upload(another(), {Part::Mission});
        REQUIRE(armed.size() == 1);
        CHECK(armed[0].how == How::NotSent);
        CHECK(contains(armed[0].why, "armed"));
    }
}

TEST_CASE("uploads: the progress goes up to 1 and never back. The reading afterwards is its second half")
{
    for (const uint8_t autopilot : kBoth) {
        CAPTURE(int(autopilot));
        MissionWorld world(with(autopilot));
        world.load();
        world.toVehicle = loses(3, [](const auto &message) { return isItem(message, Part::Mission, 7); });
        std::map<Part, std::vector<double>> seen;
        std::map<Part, double> atReading;
        bool done = false;
        world.vehicle.lists.clear();
        world.missions.upload(1, another(20, 6, 0), MissionWorld::home(), {Part::Mission, Part::Fence, Part::Rally}, [&done](const auto &all) {
            done = true;
            CHECK(allUploaded(all));
        });
        for (int i = 0; i < 3000 && !done; ++i) {
            const auto before = world.vehicle.lists.size();
            world.step();
            for (const Part part : kParts) {
                const auto status = world.status(part);
                if (countsOf(world, part) == 0) {
                    continue;                       // the reading before
                }
                seen[part].push_back(status.progress);
                CHECK((status.progress == 1) == (status.state == State::Complete));
            }
            if (world.vehicle.lists.size() > before) {
                const Part part = world.vehicle.lists.back();
                atReading.emplace(part, world.status(part).progress);
            }
        }
        REQUIRE(done);
        for (const Part part : kParts) {
            CAPTURE(int(part));
            REQUIRE(!seen[part].empty());
            CHECK(std::is_sorted(seen[part].begin(), seen[part].end()));
            CHECK(seen[part].back() == 1);
        }
        CHECK(atReading[Part::Mission] == doctest::Approx(0.5).epsilon(0.1));
        CHECK(std::set<double>(seen[Part::Mission].begin(), seen[Part::Mission].end()).size() > 20);
    }
}
