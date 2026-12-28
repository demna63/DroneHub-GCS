#include <doctest.h>

#include <mutex>
#include <thread>

#include "Fake.h"

using namespace fake;
using Kind = dh::Engine::Event::Kind;

namespace {

/// Like the USB serial of Android: Java reads on a thread of its own, and the bytes must come to the thread of the engine
class OtherThreadTransport : public dh::Transport
{
public:
    /// What the loop of the app does: takes work from any thread, does it on its own
    struct Loop
    {
        std::mutex mutex;
        std::vector<std::function<void()>> work;
        void post(std::function<void()> one)
        {
            const std::lock_guard lock(mutex);
            work.push_back(std::move(one));
        }
        void run()
        {
            std::vector<std::function<void()>> now;
            {
                const std::lock_guard lock(mutex);
                now.swap(work);
            }
            for (const auto &one : now) {
                one();
            }
        }
    };
    struct Device
    {
        Loop loop;
        std::vector<Bytes> written;
        dh::Transport::Handler *handler = nullptr;
        int opened = 0;

        /// Java calls from its thread
        void javaCalls(std::function<void(dh::Transport::Handler &)> call)
        {
            std::thread([this, call = std::move(call)]() {
                loop.post([this, call]() {
                    if (handler) {
                        call(*handler);
                    }
                });
            }).join();
        }
    };

    explicit OtherThreadTransport(Device &device) : _device(device) {}
    void open(Handler &handler) override
    {
        ++_device.opened;
        _device.handler = &handler;
        _device.javaCalls([](Handler &h) { h.opened(); });      // later: the user has to allow the device first
    }
    bool send(std::span<const uint8_t> data, Peer) override
    {
        _device.written.emplace_back(data.begin(), data.end());
        return true;
    }
    void close() override { _device.handler = nullptr; }

private:
    Device &_device;
};

} // namespace

TEST_CASE("a transport that is not of Asio does everything: found, answered, lost, unplugged, back")
{
    OtherThreadTransport::Device device;
    World world;
    const int link = world.engine.addLink(std::make_unique<OtherThreadTransport>(device));
    CHECK_FALSE(world.engine.linkOpen(link));
    world.pass(3s);
    CHECK(device.written.empty());                      // not open yet: nothing goes out
    device.loop.run();
    CHECK(world.engine.linkOpen(link));
    world.pass(2s);
    CHECK(device.written.size() == 2);                  // heartbeats

    Vehicle vehicle;
    const Bytes data = vehicle.heartbeat();
    for (const auto &[from, to] : {std::pair<size_t, size_t>(0, 5), {5, data.size()}}) {      // USB cuts where it wants
        device.javaCalls([piece = Bytes(data.begin() + long(from), data.begin() + long(to))](dh::Transport::Handler &handler) { handler.received(piece); });
        CHECK(world.engine.vehicles().empty());
    }
    device.loop.run();
    REQUIRE(world.engine.vehicle(1));
    CHECK(world.engine.vehicle(1)->link == link);

    device.javaCalls([](dh::Transport::Handler &handler) { handler.closed("unplugged"); });
    device.loop.run();
    CHECK_FALSE(world.engine.linkOpen(link));
    CHECK(world.engine.vehicle(1)->lost);
    const size_t before = device.written.size();
    world.pass(900ms);
    CHECK(device.opened == 1);
    world.pass(200ms);
    CHECK(device.opened == 2);
    CHECK(device.written.size() == before);
    device.loop.run();
    device.javaCalls([&](dh::Transport::Handler &handler) { handler.received(vehicle.heartbeat()); });
    device.loop.run();
    CHECK_FALSE(world.engine.vehicle(1)->lost);
    CHECK(world.count(Kind::VehicleFound) == 1);
}

TEST_CASE("a closed link is opened again and again, and half a message does not survive it")
{
    World world;
    const auto [wire, id] = world.link();
    Vehicle vehicle;
    Bytes half = vehicle.heartbeat();
    half.resize(9);
    wire->handler->received(half);
    wire->opens = false;
    wire->breaks();
    CHECK(world.events.back().kind == Kind::LinkClosed);
    CHECK(world.events.back().text == "unplugged");
    world.pass(5s);
    CHECK(wire->tries == 6);
    CHECK(world.count(Kind::LinkClosed) == 1);          // that it is still closed is no news
    wire->opens = true;
    world.pass(1s);
    CHECK(world.engine.linkOpen(id));
    wire->handler->received(vehicle.heartbeat());
    CHECK(world.engine.vehicles().size() == 1);
}

TEST_CASE("a vehicle goes to its other link at once when the first one is unplugged")
{
    World world;
    const auto [first, firstId] = world.link();
    const auto [second, secondId] = world.link();
    Vehicle one, same;
    first->handler->received(one.heartbeat());
    second->handler->received(same.heartbeat());
    first->breaks();
    CHECK(world.engine.vehicle(1)->link == secondId);
    CHECK(world.count(Kind::VehicleLost) == 0);
}

TEST_CASE("a link that is removed is closed, and its vehicle is lost")
{
    World world;
    const auto [wire, id] = world.link();
    Vehicle vehicle;
    wire->handler->received(vehicle.heartbeat());
    world.engine.removeLink(id);
    CHECK(wire->handler == nullptr);
    CHECK(world.engine.vehicle(1)->lost);
    world.pass(5s);
    CHECK(wire->tries == 1);
}

TEST_CASE("a listener may remove the link that is just being read")
{
    World world;
    const auto [wire, id] = world.link();
    int texts = 0;
    world.engine.listen({.messageId = MAVLINK_MSG_ID_STATUSTEXT}, [&, link = id](const mavlink_message_t &, int) {
        ++texts;
        world.engine.removeLink(link);
    });
    Vehicle vehicle;
    Bytes data = vehicle.heartbeat();
    for (int i = 0; i < 3; ++i) {
        const Bytes text = vehicle.text("hello");
        data.insert(data.end(), text.begin(), text.end());
    }
    wire->handler->received(data);
    CHECK(texts == 1);                                  // the rest of the piece comes from a link that is no more
    CHECK(wire->handler == nullptr);
    CHECK(world.engine.vehicle(1)->lost);
    world.pass(2s);
}

TEST_CASE("links may be added and removed while an event is reported")
{
    World world;
    std::shared_ptr<Wire> added;
    const auto [first, firstId] = world.link();
    const auto [second, secondId] = world.link();
    Vehicle vehicle;
    first->handler->received(vehicle.heartbeat());
    world.engine.onEvent([&, one = firstId, two = secondId](const dh::Engine::Event &event) {
        world.events.push_back(event);
        if (event.kind == Kind::VehicleLost) {
            world.engine.removeLink(one);
            world.engine.removeLink(two);
            added = world.link().first;
        }
    });
    world.pass(5s);
    REQUIRE(added);
    CHECK(first->handler == nullptr);
    CHECK(second->handler == nullptr);
    CHECK(world.count(Kind::VehicleLost) == 1);
    CHECK(world.events.back().kind == Kind::LinkOpened);
    added->handler->received(vehicle.heartbeat());
    CHECK(world.count(Kind::VehicleBack) == 1);
    CHECK_FALSE(world.engine.vehicle(1)->lost);
}
