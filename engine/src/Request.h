#pragma once

#include "Engine.h"

namespace dh {

/// One question to a vehicle, asked until it is answered. Only what the link has taken is a try. What it refuses again and
/// again ends too, with its reason
struct Request
{
    Engine::Time sent;                      ///< or refused
    int tries = 0;
    int refused = 0;                        ///< since the last try
    const char *why = "";

    bool waits(Engine::Time now, std::chrono::milliseconds again) const { return tries + refused > 0 && now - sent < again; }
    bool over(int most) const { return tries >= most || refused >= most; }
    const char *reason() const { return refused > 0 ? why : "the vehicle does not answer"; }

    bool send(Engine &engine, Engine::Time now, const mavlink_message_t &message)
    {
        sent = now;
        const Engine::Sent result = engine.send(message);
        if (!result) {
            ++refused;
            why = result.text();
            return false;
        }
        ++tries;
        refused = 0;
        return true;
    }
};

} // namespace dh
