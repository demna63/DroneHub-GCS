#include "Identity.h"

#include <algorithm>

namespace dh {

std::string uidOf(const mavlink_message_t &version)
{
    mavlink_autopilot_version_t values;
    mavlink_msg_autopilot_version_decode(&version, &values);
    const auto &uid2 = values.uid2;             // takes the place of the old one when it is not zero
    if (std::any_of(std::begin(uid2), std::end(uid2), [](uint8_t byte) { return byte != 0; })) {
        std::string text = "2-";                // ParamCache makes the name of a file of it
        for (const uint8_t byte : uid2) {
            text += hexOf(byte);
        }
        return text;
    }
    return values.uid ? "1-" + std::to_string(values.uid) : std::string();
}

std::string hexOf(uint8_t byte)
{
    constexpr char digits[] = "0123456789abcdef";
    return {digits[byte >> 4], digits[byte & 15]};
}

mavlink_message_t requestMessage(uint8_t systemId, uint32_t id)
{
    mavlink_message_t message{};
    mavlink_command_long_t values{};
    values.target_system = systemId;
    values.target_component = MAV_COMP_ID_AUTOPILOT1;
    values.command = MAV_CMD_REQUEST_MESSAGE;
    values.param1 = float(id);
    (void) mavlink_msg_command_long_encode(0, 0, &message, &values);
    return message;
}

void Identity::lost()
{
    doubt = true;
    another = answered = false;
    request = {};
}

bool Identity::received(const mavlink_message_t &version)
{
    const std::string now = uidOf(version);
    answered = true;
    if (!uid.empty() && !now.empty() && now != uid) {
        another = true;
        doubt = true;
    } else if (!doubt) {
        uid = now.empty() ? uid : now;
    } else if (!now.empty() && now == uid) {
        doubt = false;
        return true;
    }
    return false;
}

void Identity::ask(Engine &engine, Engine::Time now, uint8_t systemId, int mostTries, std::chrono::milliseconds again)
{
    const bool first = request.tries < mostTries;
    if (!answered && (first || !doubt || !uid.empty()) && !request.waits(now, first ? again : std::max(again, seldom))) {
        (void) request.send(engine, now, requestMessage(systemId, MAVLINK_MSG_ID_AUTOPILOT_VERSION));
    }
}

} // namespace dh
