#include <doctest.h>

#include <asio.hpp>
#include <functional>
#include <thread>

#include "Fake.h"
#include "Stream.h"

using namespace fake;

// The queue of a serial port and of TCP, with an end that takes a message only when the test says so

namespace {

/// A port that is as slow as the test wants: what is written to it is on its way until goes()
struct SlowIo
{
    explicit SlowIo(asio::io_context &loop) : _loop(loop) {}
    using executor_type = asio::io_context::executor_type;
    executor_type get_executor() { return _loop.get_executor(); }

    template<typename Buffers, typename Handler>
    void async_write_some(const Buffers &buffers, Handler &&handler)
    {
        const size_t size = asio::buffer_size(buffers);
        Bytes data(size);
        (void) asio::buffer_copy(asio::buffer(data), buffers);
        auto held = std::make_shared<std::decay_t<Handler>>(std::forward<Handler>(handler));
        _onItsWay = [this, data = std::move(data), held, size]() {
            gone.push_back(data);
            (*held)(asio::error_code(), size);
        };
    }
    template<typename Buffers, typename Handler>
    void async_read_some(const Buffers &, Handler &&) {}        // nothing ever comes
    void close(asio::error_code &) {}

    bool busy() const { return bool(_onItsWay); }
    /// The message that is on its way has gone out
    void goes() { std::exchange(_onItsWay, {})(); }

    std::vector<Bytes> gone;

private:
    asio::io_context &_loop;
    std::function<void()> _onItsWay;
};

struct Nobody : dh::Transport::Handler
{
    void opened() override {}
    void received(std::span<const uint8_t>, dh::Transport::Peer) override {}
    void closed(const std::string &) override {}
};

using Queue = dh::Stream<SlowIo>;
using Kind = Queue::Kind;

struct Line
{
    asio::io_context loop;
    Nobody nobody;
    std::shared_ptr<Queue> queue = std::make_shared<Queue>(loop, nobody);

    Line() { queue->begin(); }
    /// Everything that waits goes out, one after the other
    std::vector<Bytes> all()
    {
        while (queue->io.busy()) {
            queue->io.goes();
        }
        return std::exchange(queue->io.gone, {});
    }
};

Bytes of(uint8_t what, size_t size = 40) { return Bytes(size, what); }
std::vector<uint8_t> firstBytes(const std::vector<Bytes> &all)
{
    std::vector<uint8_t> firsts;
    for (const Bytes &one : all) {
        firsts.push_back(one.front());
    }
    return firsts;
}

} // namespace

TEST_SUITE_BEGIN("transport");

TEST_CASE("a queue: an order of the pilot goes out before the transfer that waits, and behind the orders before it (#306)")
{
    Line line;
    line.queue->send(of(1));                    // on its way: nobody takes it back
    for (uint8_t i = 2; i <= 5; ++i) {
        line.queue->send(of(i));                // a transfer waits
    }
    line.queue->send(of(100), Kind::First);     // to come back
    line.queue->send(of(101), Kind::First);     // and to land
    line.queue->send(of(6));
    CHECK(firstBytes(line.all()) == std::vector<uint8_t>{1, 100, 101, 2, 3, 4, 5, 6});
}

TEST_CASE("a queue: without an order everything goes out as it came")
{
    Line line;
    for (uint8_t i = 1; i <= 6; ++i) {
        line.queue->send(of(i));
    }
    CHECK(firstBytes(line.all()) == std::vector<uint8_t>{1, 2, 3, 4, 5, 6});
}

TEST_CASE("a queue: a full one makes room for an order. What was to go out last of the transfer is dropped, whole (#306)")
{
    Line line;
    line.queue->send(of(1));                    // on its way
    uint8_t taken = 1;
    for (int i = 2; i < 250; ++i) {             // 4096 bytes wait at most: 102 of 40, and the rest is not taken
        line.queue->send(of(uint8_t(i)));
    }
    line.queue->send(of(250, 100), Kind::First);
    const std::vector<Bytes> all = line.all();
    REQUIRE(all.size() > 3);
    CHECK(all[0].front() == 1);
    CHECK(all[1] == of(250, 100));              // the order, and all of it
    size_t waited = 0;
    for (size_t i = 1; i < all.size(); ++i) {
        waited += all[i].size();
        CHECK(all[i].size() == (i == 1 ? 100 : 40));        // no half message
        if (i > 1) {
            CHECK(all[i].front() == ++taken);                // the first ones of the transfer, in their order, none left out
        }
    }
    CHECK(waited <= 4096);
    CHECK(all.size() == 1 + 1 + 99);            // 3996 bytes of the transfer beside the 100 of the order: 99 of the 102 that waited
}

TEST_CASE("a queue: when only orders wait, a whole queue of them, one more is not taken")
{
    Line line;
    line.queue->send(of(1));
    for (int i = 0; i < 200; ++i) {
        line.queue->send(of(100), Kind::First);
    }
    const std::vector<Bytes> all = line.all();
    CHECK(all.size() == 1 + 102);
}

TEST_CASE("a queue: an order grows old like any other message. An old command must not arrive later")
{
    Line line;
    line.queue->send(of(1));                    // on its way, and the port does not take it
    line.queue->send(of(100), Kind::First);
    line.queue->send(of(2));
    std::this_thread::sleep_for(600ms);
    line.queue->send(of(3));                    // looks at what waits
    CHECK(firstBytes(line.all()) == std::vector<uint8_t>{1, 3});
}

TEST_CASE("a queue: the heartbeat has its place in a full one, and stays however old it is, also beside orders")
{
    Line line;
    line.queue->send(of(1));
    for (int i = 0; i < 300; ++i) {
        line.queue->send(of(2));
    }
    line.queue->send(of(200), Kind::Vital);
    line.queue->send(of(201), Kind::Vital);     // one is enough
    line.queue->send(of(100), Kind::First);
    std::this_thread::sleep_for(600ms);
    line.queue->send(of(3));
    CHECK(firstBytes(line.all()) == std::vector<uint8_t>{1, 200, 3});
}

TEST_SUITE_END();
