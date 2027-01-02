#pragma once

#include <doctest.h>

#include <string>
#include <string_view>
#include <utility>

#include "CommandSender.h"

/// The user reads the text of the code and not ours: they must say the same. Every result that a test gets goes through here
inline void checkReason(const dh::CommandSender::Why &why)
{
    using Reason = dh::CommandSender::Reason;
    static const std::pair<std::string_view, Reason> known[] = {       // how the text begins
        {"how the vehicle is now is not known", Reason::NotHeardLately},
        {"only to arm or to disarm", Reason::NotAllowed},
        {"it is not said which of these messages", Reason::NotAllowed},
        {"the one before may still arrive", Reason::MayStillArrive},
        {"too many commands are open", Reason::TooMany},
        {"the answer to the one before is still open", Reason::StillOpen},
        {"a newer ", Reason::Newer},
        {"the vehicle is lost", Reason::Lost},
        {"the link does not take it", Reason::LinkRefuses},
        {"the vehicle has refused it, but", Reason::RefusedNotShown},
        {"the vehicle has begun, and", Reason::SaysNothingMore},
        {"the vehicle does not show it", Reason::NotShown},
        {"the answer is perhaps to the command before", Reason::AnswerToOlder},
        {"the vehicle does not answer: it may", Reason::NoAnswerMayArrive},
        {"the vehicle has accepted it, but", Reason::NotDone},
        {"the vehicle is in the mode Takeoff", Reason::InModeTakeoff},
        {"another mode was chosen", Reason::OtherMode},
        {"the mode was changed on the vehicle", Reason::OtherMode},
        {"the vehicle is being armed already", Reason::BeingArmed},
        {"nobody can check", Reason::NobodyChecks},
        {"only a multicopter", Reason::OnlyMulticopter},
        {"the height must be", Reason::WrongHeight},
        {"the vehicle is armed already", Reason::ArmedAlready},
        {"whether the vehicle is armed is not known", Reason::ArmedUnknown},
        {"the check before arming has failed", Reason::CheckFailed},
        {"the check before arming does not answer", Reason::CheckSilent},
        {"to be confirmed first", Reason::ToConfirm},
        {"somebody has armed", Reason::ArmedByOther},
        {"somebody else has armed", Reason::ArmedByOther},
        {"the vehicle is disarmed again", Reason::DisarmedAgain},
        {"how high the vehicle stands", Reason::SeaLevelUnknown},
        {"no parameter has come", Reason::NoParameters},
        {"the vehicle was disarmed before", Reason::DisarmedOnGround},
        {"the vehicle is armed, but does not show", Reason::NotSeenRising},
        {"the modes of this vehicle are not known", Reason::UnknownModes},
        {"this mode cannot be set", Reason::ModeCannotBeSet},
        {"this vehicle has no such mode", Reason::NoSuchMode},
        {"the vehicle is in the air", Reason::InTheAir},
        {"this is not the kind of vehicle", Reason::OtherKind},
    };
    CAPTURE(static_cast<const std::string &>(why));
    if (why == "the vehicle is armed") {            // after a refusal without a reason: Result::leftArmed says it
        CHECK(why.reason == Reason::None);
        return;
    }
    CHECK(why.empty() == (why.reason == Reason::None));
    if (why == "the vehicle does not answer") {
        CHECK(why.reason == Reason::NoAnswer);
        return;
    }
    for (const auto &[begin, reason] : known) {
        if (why.starts_with(begin)) {
            CHECK(why.reason == reason);
            return;
        }
    }
}
