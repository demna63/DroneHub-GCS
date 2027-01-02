#include "Paced.h"

#include <doctest.h>

#include <map>
#include <numeric>
#include <random>
#include <string>

#include "Fake.h"

using namespace std::chrono_literals;

namespace {

constexpr uint32_t kRate = 300;

/// A transport that writes down what it gets and when. Messages are words here: nothing below the engine knows MAVLink
struct Radio
{
    struct Sent { std::string text; std::chrono::steady_clock::time_point time; std::string how; dh::Transport::Peer to; };
    std::vector<Sent> sent;
    dh::Transport::Handler *handler = nullptr;
    bool closesAtNext = false;
    bool refuses = false;
};

class ToRadio final : public dh::Transport
{
public:
    ToRadio(Radio &radio, const std::chrono::steady_clock::time_point &now) : _radio(radio), _now(now) {}
    void open(Handler &handler) override { _radio.handler = &handler; handler.opened(); }
    bool send(std::span<const uint8_t> data, Peer to) override { return _send(data, to, "send"); }
    bool sendVital(std::span<const uint8_t> data, Peer to) override { return _send(data, to, "vital"); }
    bool sendFirst(std::span<const uint8_t> data, Peer to) override { return _send(data, to, "first"); }
    void close() override { _radio.handler = nullptr; }

private:
    bool _send(std::span<const uint8_t> data, Peer to, const char *how)
    {
        if (_radio.refuses) {
            return false;
        }
        _radio.sent.push_back({std::string(data.begin(), data.end()), _now, how, to});
        if (std::exchange(_radio.closesAtNext, false)) {
            _radio.handler->closed("unplugged");
        }
        return true;
    }
    Radio &_radio;
    const std::chrono::steady_clock::time_point &_now;
};

struct Nobody final : dh::Transport::Handler
{
    void opened() override { ++times; }
    void received(std::span<const uint8_t> data, dh::Transport::Peer) override { got.append(data.begin(), data.end()); }
    void closed(const std::string &reason) override { why = reason; }
    int times = 0;
    std::string got, why;
};

struct Narrow
{
    std::chrono::steady_clock::time_point now{1000s};
    Radio radio;
    Nobody engine;
    dh::Paced paced{std::make_unique<ToRadio>(radio, now), kRate, [this]() { return now; }};

    Narrow() { paced.open(engine); }
    static std::vector<uint8_t> bytes(const std::string &text) { return {text.begin(), text.end()}; }
    /// A message of 30 bytes, 0.1 s on this link, that begins with its name
    static std::string named(std::string name, size_t size = 30) { name.resize(size, '.'); return name; }
    bool send(const std::string &name) { return paced.send(bytes(named(name)), 0); }
    void pass(std::chrono::milliseconds time)
    {
        for (auto passed = 0ms; passed < time; passed += 50ms) {
            now += 50ms;
            paced.tick();
        }
    }
    /// What has gone out until now, by name
    std::vector<std::string> names() const
    {
        std::vector<std::string> result;
        for (const auto &one : radio.sent) {
            result.push_back(one.text.substr(0, one.text.find('.')));
        }
        return result;
    }
    /// The link is busy, so that what comes now has to wait
    void fill()
    {
        (void) paced.send(bytes(std::string(150, 'x')), 0);         // 0.5 s
        radio.sent.clear();
    }
};

} // namespace

TEST_CASE("Paced: what comes alone goes out at once")
{
    Narrow link;
    CHECK(link.send("a"));
    CHECK(link.names() == std::vector<std::string>{"a"});
    CHECK(link.radio.sent[0].time == link.now);
}

TEST_CASE("Paced: never more than the link has room for, whatever comes")
{
    Narrow link;
    std::mt19937 random(7);
    const auto start = link.now;
    size_t given = 0;
    for (int i = 0; i < 2000; ++i) {
        const std::string text(20 + random() % 260, 'm');
        given += text.size();
        switch (random() % 5) {
        case 0: (void) link.paced.sendVital(link.bytes(text), 0); break;
        case 1: (void) link.paced.sendFirst(link.bytes(text), 0); break;
        case 2: (void) link.paced.sendLatest(link.bytes(text), 0, random() % 3); break;
        case 3: (void) link.paced.sendLast(link.bytes(text), 0); break;
        default: (void) link.paced.send(link.bytes(text), 0);
        }
        link.pass(50ms);
    }
    const auto &sent = link.radio.sent;
    REQUIRE(sent.size() > 100);
    // In no span of time: the last one of it is still on its way, and the next one is handed over a little earlier
    for (size_t from = 0; from < sent.size(); from += 7) {
        size_t sum = 0;
        for (size_t to = from; to < sent.size(); ++to) {
            sum += sent[to].text.size();
            const double seconds = std::chrono::duration<double>(sent[to].time - sent[from].time + dh::Paced::kAhead).count();
            CHECK_MESSAGE(double(sum - sent[to].text.size()) <= kRate * seconds + 1, "from ", from, " to ", to);
        }
    }
    const double all = std::accumulate(sent.begin(), sent.end(), 0.0, [](double sum, const auto &one) { return sum + double(one.text.size()); });
    CHECK(double(given) > 3 * all);
    // And it does not stand still while something waits
    CHECK(all > 0.95 * kRate * std::chrono::duration<double>(link.now - start).count());
}

TEST_CASE("Paced: a pause is not saved up")
{
    Narrow link;
    link.pass(10s);
    for (const char *name : {"a", "b", "c", "d"}) {
        CHECK(link.send(name));
    }
    CHECK(link.names() == std::vector<std::string>{"a"});
}

TEST_CASE("Paced: the heartbeat, then orders, then the others, and terrain when there is room")
{
    Narrow link;
    link.fill();
    CHECK(link.paced.sendLast(link.bytes(link.named("terrain")), 0));
    CHECK(link.send("param"));
    CHECK(link.paced.sendLatest(link.bytes(link.named("time")), 0, 1));
    CHECK(link.paced.sendFirst(link.bytes(link.named("mode")), 0));
    CHECK(link.paced.sendFirst(link.bytes(link.named("land")), 0));
    CHECK(link.paced.sendVital(link.bytes(link.named("heartbeat")), 0));
    CHECK(link.names().empty());
    link.pass(2s);
    CHECK(link.names() == std::vector<std::string>{"heartbeat", "mode", "land", "time", "param", "terrain"});
    CHECK(link.radio.sent[0].how == "vital");       // a queue behind this one has to know it, too
    CHECK(link.radio.sent[1].how == "first");
    CHECK(link.radio.sent[3].how == "send");
}

TEST_CASE("Paced: a flood of terrain loses no heartbeat and delays no order")
{
    Narrow link;
    int beats = 0, terrain = 0;
    for (int tenth = 0; tenth < 2400; ++tenth) {            // 240 s, as it was measured
        for (int i = 0; i < 5; ++i) {
            CHECK(link.paced.sendLast(link.bytes(link.named("terrain", 55)), 0));
        }
        if (tenth % 10 == 0) {
            CHECK(link.paced.sendVital(link.bytes(link.named("heartbeat", 21)), 0));
            ++beats;
        }
        if (tenth % 200 == 100) {
            const auto given = link.now;
            CHECK(link.paced.sendFirst(link.bytes(link.named("rtl", 45)), 0));
            link.pass(100ms);
            link.pass(300ms);
            const auto names = link.names();
            const auto at = std::find(names.rbegin(), names.rend(), "rtl");
            REQUIRE(at != names.rend());
            CHECK(link.radio.sent[names.size() - 1 - size_t(at - names.rbegin())].time - given <= 400ms);
        }
        link.pass(100ms);
    }
    const auto names = link.names();
    CHECK(std::count(names.begin(), names.end(), "heartbeat") == beats);
    terrain = int(std::count(names.begin(), names.end(), "terrain"));
    CHECK(terrain > 900);           // and the vehicle still gets the terrain that there is room for
}

TEST_CASE("Paced: only the newest heartbeat and the newest sticks wait")
{
    Narrow link;
    link.fill();
    for (const char *name : {"h1", "h2", "h3"}) {
        CHECK(link.paced.sendVital(link.bytes(link.named(name)), 0));
    }
    for (const char *name : {"s1", "s2"}) {
        CHECK(link.paced.sendLatest(link.bytes(link.named(name)), 0, 69));
    }
    CHECK(link.paced.sendLatest(link.bytes(link.named("t1")), 0, 111));
    link.pass(2s);
    CHECK(link.names() == std::vector<std::string>{"h3", "s2", "t1"});
}

TEST_CASE("Paced: sticks leave every second place to a transfer")
{
    Narrow link;
    for (int i = 0; i < 100; ++i) {
        CHECK(link.paced.sendLatest(link.bytes(link.named("s")), 0, 69));
        CHECK(link.send("p"));
        link.pass(50ms);
    }
    const auto names = link.names();
    const auto sticks = std::count(names.begin(), names.end(), "s"), others = std::count(names.begin(), names.end(), "p");
    CHECK(std::abs(sticks - others) <= 1);
    CHECK(others > 20);
}

TEST_CASE("Paced: what goes on beside each other takes turns, and each keeps its order")
{
    Narrow link;
    link.fill();
    for (const char *name : {"p0", "p1", "p2", "p3"}) {
        CHECK(link.paced.sendInTurn(link.bytes(link.named(name)), 0, 1));
    }
    for (const char *name : {"m0", "m1"}) {
        CHECK(link.paced.sendInTurn(link.bytes(link.named(name)), 0, 2));
    }
    CHECK(link.paced.sendInTurn(link.bytes(link.named("c0")), 0, 0));
    link.pass(2s);
    const auto names = link.names();
    REQUIRE(names.size() == 7);
    const auto place = [&](const char *name) { return std::find(names.begin(), names.end(), name) - names.begin(); };
    CHECK(place("m0") <= 2);
    CHECK(place("m1") <= 5);
    CHECK(place("c0") <= 2);
    CHECK(place("m0") < place("m1"));
    CHECK((place("p0") < place("p1") && place("p1") < place("p2") && place("p2") < place("p3")));
}

TEST_CASE("Paced: an order that is too old does not go out")
{
    Narrow link;
    CHECK(link.paced.send(link.bytes(std::string(280, 'x')), 0));
    // Without a tick, as when the engine hung: 3 s are over before the link is asked again
    link.now += 100ms;
    CHECK(link.paced.sendFirst(link.bytes(link.named("arm")), 0));
    CHECK(link.send("param"));
    link.now += dh::Paced::kOrderGoodFor + 1ms;
    link.paced.tick();
    CHECK(link.names() == std::vector<std::string>{std::string(280, 'x')});
}

TEST_CASE("Paced: a transfer that asks for more than there is room for does not pile up")
{
    Narrow link;
    link.fill();
    for (int i = 0; i < 100; ++i) {
        CHECK(link.send("p" + std::to_string(i)));          // dropped or not: no error
    }
    link.pass(5s);
    CHECK(link.names().size() <= 15);                       // 1.5 s of it
    CHECK(link.names().size() >= 9);
    CHECK(link.names()[0] == "p0");
}

TEST_CASE("Paced: what waited is gone when the link closes, also while it sends")
{
    Narrow link;
    link.fill();
    CHECK(link.paced.sendFirst(link.bytes(link.named("arm")), 0));
    link.radio.handler->closed("unplugged");
    CHECK(link.engine.why == "unplugged");
    CHECK_FALSE(link.send("a"));
    link.pass(1s);
    link.paced.open(link.engine);
    link.pass(1s);
    CHECK(link.names().empty());

    link.radio.closesAtNext = true;
    CHECK(link.send("b"));
    CHECK_FALSE(link.send("c"));
    CHECK(link.names() == std::vector<std::string>{"b"});
}

TEST_CASE("Paced: what comes back goes through, and each peer keeps its own newest")
{
    Narrow link;
    const auto hello = link.bytes("hello");
    link.radio.handler->received(hello, 4);
    CHECK(link.engine.got == "hello");
    link.fill();
    CHECK(link.paced.sendVital(link.bytes(link.named("h")), 1));
    CHECK(link.paced.sendVital(link.bytes(link.named("h")), 2));
    CHECK(link.paced.sendVital(link.bytes(link.named("h")), 3));
    link.paced.forget(2);
    link.pass(1s);
    REQUIRE(link.radio.sent.size() == 2);
    CHECK(link.radio.sent[0].to == 1);
    CHECK(link.radio.sent[1].to == 3);
}

TEST_CASE("Paced: who is not there takes no room, and a link without room is none")
{
    Narrow link;
    link.radio.refuses = true;
    for (int i = 0; i < 10; ++i) {
        CHECK(link.send("a"));
    }
    link.radio.refuses = false;
    CHECK(link.send("b"));
    CHECK(link.names() == std::vector<std::string>{"b"});
    CHECK_THROWS_AS(dh::Paced(nullptr, 0, {}), std::invalid_argument);
}

/// Which message is what, through the whole engine
TEST_CASE("Paced: the engine on a narrow link")
{
    fake::World world;
    auto wire = std::make_shared<fake::Wire>();
    (void) world.engine.addLink(std::make_unique<dh::Paced>(std::make_unique<fake::Transport>(wire), kRate, [&world]() { return world.now; }));
    fake::Vehicle vehicle;
    const auto speaks = [&]() { const auto beat = vehicle.heartbeat(); wire->handler->received(beat); };
    speaks();
    world.pass(2s, speaks);
    (void) wire->takeSent();

    int beats = 0, terrain = 0;
    std::optional<std::chrono::milliseconds> took;
    for (int tenth = 0; tenth < 600; ++tenth) {
        for (int i = 0; i < 4; ++i) {
            mavlink_message_t message{};
            mavlink_terrain_data_t data{};
            (void) mavlink_msg_terrain_data_encode(255, 190, &message, &data);
            CHECK(world.engine.send(message));
        }
        if (tenth == 300) {
            CHECK(world.engine.send(fake::commandTo(1)));
        }
        world.pass(100ms, [&]() {});
        if (tenth % 10 == 0) {
            speaks();
        }
        for (const auto &message : wire->takeSent()) {
            beats += message.msgid == MAVLINK_MSG_ID_HEARTBEAT;
            terrain += message.msgid == MAVLINK_MSG_ID_TERRAIN_DATA;
            if (message.msgid == MAVLINK_MSG_ID_COMMAND_LONG && !took) {
                took = (tenth - 300 + 1) * 100ms;
            }
        }
    }
    CHECK(beats >= 59);
    CHECK(terrain > 200);
    REQUIRE(took);
    CHECK(*took <= 500ms);
}

TEST_CASE("Paced: each stream that the vehicle is asked for keeps a place, and only one")
{
    fake::World world;
    auto wire = std::make_shared<fake::Wire>();
    (void) world.engine.addLink(std::make_unique<dh::Paced>(std::make_unique<fake::Transport>(wire), kRate, [&world]() { return world.now; }));
    fake::Vehicle vehicle;
    const auto speaks = [&]() { const auto beat = vehicle.heartbeat(); wire->handler->received(beat); };
    speaks();
    world.pass(2s, speaks);
    (void) wire->takeSent();
    for (int again = 0; again < 5; ++again) {
        for (uint8_t stream = 1; stream <= 7; ++stream) {
            mavlink_message_t message{};
            (void) mavlink_msg_request_data_stream_pack(255, 190, &message, 1, 1, stream, 1, 1);
            CHECK(world.engine.send(message));
        }
    }
    world.pass(2s, speaks);
    std::map<int, int> asked;
    for (const auto &message : wire->takeSent()) {
        if (message.msgid == MAVLINK_MSG_ID_REQUEST_DATA_STREAM) {
            ++asked[mavlink_msg_request_data_stream_get_req_stream_id(&message)];
        }
    }
    CHECK(asked.size() == 7);
    for (const auto &[stream, times] : asked) {
        CHECK_MESSAGE(times <= 2, "stream ", stream);           // 2: one of the first had gone out at once
    }
}
