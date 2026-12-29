#pragma once

#include <string>

#include "Engine.h"
#include "Request.h"

namespace dh {

/// Whether the vehicle with this id is still the one from which something was read. It is asked for the number of its hardware
/// (AUTOPILOT_VERSION) then, and again when it comes back. One for each vehicle and each reader: every reader has read from it
/// at another time
struct Identity
{
    static constexpr std::chrono::milliseconds seldom{10000};

    std::string uid;                ///< of the vehicle that was read, when it has said it: letters, digits and -
    bool doubt = false;             ///< It was lost, or heard at two addresses: another one may have come. Its values do not count
    bool another = false;           ///< it has said that it is
    bool answered = false;          ///< since it was asked the last time
    Request request;

    /// It is lost, or heard at two addresses
    void lost();
    /// An AUTOPILOT_VERSION of it. True: there was a doubt, and it is the same one
    bool received(const mavlink_message_t &version);
    /// The question, until it is answered: `mostTries` times, and then seldom, for the sake of a slow radio. An answer that comes
    /// late counts too: without it nothing can be written to the vehicle. Only when no answer can end the doubt, because the one
    /// from before has never said its number, not more than `mostTries`. From tick(), while it is there
    void ask(Engine &engine, Engine::Time now, uint8_t systemId, int mostTries, std::chrono::milliseconds again);
};

/// The number of the hardware in an AUTOPILOT_VERSION. Empty: it has none
std::string uidOf(const mavlink_message_t &version);
mavlink_message_t requestMessage(uint8_t systemId, uint32_t id);
std::string hexOf(uint8_t byte);

} // namespace dh
