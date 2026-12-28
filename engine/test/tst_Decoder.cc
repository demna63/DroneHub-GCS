#include <doctest.h>

#include <chrono>
#include <cstring>
#include <random>

#include "Decoder.h"
#include "corpus.h"

using dh::Decoder;
using Bytes = std::vector<uint8_t>;

namespace {

std::vector<mavlink_message_t> decode(Decoder &decoder, const Bytes &data, size_t piece = SIZE_MAX)
{
    std::vector<mavlink_message_t> messages;
    for (size_t at = 0; at < data.size(); at += std::min(piece, data.size() - at)) {
        decoder.feed(std::span(data).subspan(at, std::min(piece, data.size() - at)), [&](const mavlink_message_t &m) { messages.push_back(m); });
    }
    return messages;
}

Bytes all()
{
    Bytes data;
    for (const Packed &packed : corpus) {
        data.insert(data.end(), packed.data.begin(), packed.data.end());
    }
    return data;
}

void checkAll(const std::vector<mavlink_message_t> &messages)
{
    REQUIRE(messages.size() == corpus.size());
    for (size_t i = 0; i < corpus.size(); ++i) {
        CAPTURE(corpus[i].name);
        CHECK(messages[i].msgid == corpus[i].id);
        CHECK(messages[i].seq == corpus[i].sequence);
        CHECK(messages[i].sysid == 1);
    }
}

} // namespace

TEST_CASE("reads what pymavlink has packed, in pieces of any size")
{
    for (const size_t piece : {size_t(1), size_t(2), size_t(7), size_t(64), SIZE_MAX}) {
        CAPTURE(piece);
        Decoder decoder;
        checkAll(decode(decoder, all(), piece));
        CHECK(decoder.skippedBytes() == 0);
    }
}

TEST_CASE("the values arrive")
{
    Decoder decoder;
    const auto messages = decode(decoder, all());
    REQUIRE(messages.size() == corpus.size());
    for (const size_t first : {size_t(0), size_t(5)}) {     // MAVLink 1, then 2
        CHECK(mavlink_msg_heartbeat_get_custom_mode(&messages[first]) == 0x01020304);
        CHECK(mavlink_msg_param_value_get_param_value(&messages[first + 1]) == 2.5f);
        CHECK(mavlink_msg_global_position_int_get_relative_alt(&messages[first + 3]) == 10000);
        CHECK(mavlink_msg_global_position_int_get_hdg(&messages[first + 3]) == 36000);
        CHECK(mavlink_msg_command_ack_get_result(&messages[first + 4]) == 0);
    }
}

TEST_CASE("noise between the messages costs none of them")
{
    std::mt19937 random(1);
    for (int run = 0; run < 200; ++run) {
        Bytes data;
        for (const Packed &packed : corpus) {
            for (unsigned i = random() % 20; i > 0; --i) {
                // Often a byte that looks like the start of a message
                data.push_back(random() % 3 ? uint8_t(random()) : random() % 2 ? MAVLINK_STX : MAVLINK_STX_MAVLINK1);
            }
            data.insert(data.end(), packed.data.begin(), packed.data.end());
        }
        data.insert(data.end(), 300, 0);        // a wrong start can wait for the longest message
        Decoder decoder;
        CAPTURE(run);
        checkAll(decode(decoder, data, 1 + random() % 50));
    }
}

TEST_CASE("a broken message is dropped, the ones after it are not")
{
    for (size_t broken = 0; broken < corpus.size(); ++broken) {
        for (size_t at = 0; at < corpus[broken].data.size(); ++at) {
            // The signature is not checked, and the flags that the engine does not know end the message
            if (std::string_view(corpus[broken].name).ends_with("signed") && at >= corpus[broken].data.size() - MAVLINK_SIGNATURE_BLOCK_LEN) {
                continue;
            }
            Bytes data;
            for (size_t i = 0; i < corpus.size(); ++i) {
                Bytes copy = corpus[i].data;
                if (i == broken) {
                    copy[at] ^= 0x55;
                }
                data.insert(data.end(), copy.begin(), copy.end());
            }
            data.insert(data.end(), 300, 0);
            CAPTURE(corpus[broken].name);
            CAPTURE(at);
            Decoder decoder;
            const auto messages = decode(decoder, data);
            REQUIRE(messages.size() == corpus.size() - 1);
            for (size_t i = 0, got = 0; i < corpus.size(); ++i) {
                if (i != broken) {
                    CHECK(messages[got++].msgid == corpus[i].id);
                }
            }
        }
    }
}

TEST_CASE("1 MiB of nothing but starts of messages does not hold up the program")
{
    // On the thread that sends the heartbeat. Each start claims 254 bytes, and to read them all for each takes seconds
    // FD FF 00: MAVLink 2 with flags that are known
    for (const Bytes &pattern : {Bytes{MAVLINK_STX_MAVLINK1}, Bytes{MAVLINK_STX}, Bytes{MAVLINK_STX, 0xFF, 0}}) {
        CAPTURE(pattern.size());
        CAPTURE(int(pattern[0]));
        Decoder decoder;
        Bytes noise(1 << 20);
        for (size_t i = 0; i < noise.size(); ++i) {
            noise[i] = pattern[i % pattern.size()];
        }
        const auto began = std::chrono::steady_clock::now();
        CHECK(decode(decoder, noise, 4096).empty());
        CHECK(std::chrono::steady_clock::now() - began < std::chrono::milliseconds(500));
        checkAll(decode(decoder, all()));
    }
}

TEST_CASE("MAVLink 1: a start with a length that its message cannot have is not waited for")
{
    const Bytes &good = corpus[0].data;
    for (const uint8_t length : {8, 10, 255}) {         // the heartbeat has 9
        CAPTURE(int(length));
        Bytes data{MAVLINK_STX_MAVLINK1, length, 0, 1, 1, MAVLINK_MSG_ID_HEARTBEAT};
        data.insert(data.end(), good.begin(), good.end());
        Decoder decoder;
        CHECK(decode(decoder, data).size() == 1);
        CHECK(decoder.skippedBytes() == 6);
    }
}

TEST_CASE("MAVLink 2: shorter and longer than the message that is known is right")
{
    // Zeros at the end are cut off, and a newer firmware may have added fields
    const mavlink_msg_entry_t *const entry = mavlink_get_msg_entry(MAVLINK_MSG_ID_HEARTBEAT);
    for (const uint8_t length : {1, 9, 14}) {
        CAPTURE(int(length));
        Bytes data{MAVLINK_STX, length, 0, 0, 7, 1, 1, MAVLINK_MSG_ID_HEARTBEAT, 0, 0};
        data.insert(data.end(), length, 5);
        uint16_t sum = crc_calculate(data.data() + 1, uint16_t(data.size() - 1));
        crc_accumulate(entry->crc_extra, &sum);
        data.push_back(uint8_t(sum));
        data.push_back(uint8_t(sum >> 8));
        Decoder decoder;
        const auto messages = decode(decoder, data);
        REQUIRE(messages.size() == 1);
        CHECK(mavlink_msg_heartbeat_get_custom_mode(&messages[0]) == (length == 1 ? 5u : 0x05050505u));
    }
}

TEST_CASE("half a message is forgotten when the link opens again")
{
    const Bytes &whole = corpus[0].data;
    Decoder decoder;
    CHECK(decode(decoder, Bytes(whole.begin(), whole.begin() + 9)).empty());
    decoder.reset();
    CHECK(decode(decoder, whole).size() == 1);
}

TEST_CASE("the values can be read wherever the message lies in memory")
{
    // The type is packed, so the compiler may put it at any address. A plain read of a float there is undefined: a 32 bit
    // ARM can crash on it, and UBSan says so
    mavlink_message_t packed{};
    mavlink_command_long_t values{};
    values.param1 = 1.5f;
    values.param7 = -2.25f;
    values.command = MAV_CMD_REQUEST_MESSAGE;
    values.target_system = 7;
    (void) mavlink_msg_command_long_encode(1, 1, &packed, &values);
    std::vector<uint8_t> memory(sizeof(packed) + 8);
    for (size_t at = 0; at < 8; ++at) {
        CAPTURE(at);
        std::memcpy(memory.data() + at, &packed, sizeof(packed));
        const auto *const message = reinterpret_cast<const mavlink_message_t *>(memory.data() + at);
        CHECK(mavlink_msg_command_long_get_param1(message) == 1.5f);
        mavlink_command_long_t read{};
        mavlink_msg_command_long_decode(message, &read);
        CHECK(read.param7 == -2.25f);
        CHECK(read.command == MAV_CMD_REQUEST_MESSAGE);
        CHECK(read.target_system == 7);
    }
}
