#include "MAVLinkLib.h"

#include "AppMessages.h"
#include "EngineUnsent.h"
#include "MissionCommandTree.h"

#include <QtCore/QCoreApplication>

#include <chrono>

using namespace std::chrono_literals;

namespace {

/// QGC sends a command three times when no answer comes, the last one 6 s after the first, and until then takes no second one of
/// the pilot. Its `confirmation` does not tell them apart: 255 for the first one, then 0 and 1
constexpr auto kAskedAgain = 7s;
/// What goes on and on: it is enough to know it, and a link that refuses now and then must not cover the screen
constexpr auto kStreamAgain = 30s;

QString tr(const char *text)
{
    return QCoreApplication::translate("EngineUnsent", text);
}

QString reason(EngineUnsent::Why why)
{
    switch (why) {
    case EngineUnsent::Why::TwoAddresses:
        return tr("It is heard at two addresses: nothing is sent until only one of them is left.");
    case EngineUnsent::Why::SameId:
        return tr("Two vehicles have this number: nothing is sent to either. Disconnect one of them.");
    case EngineUnsent::Why::NoVehicle:
        return tr("The engine does not hear its autopilot.");
    case EngineUnsent::Why::LinkClosed:
        return tr("The link is closed.");
    case EngineUnsent::Why::UnknownMessage:
        return tr("The engine does not know it.");
    case EngineUnsent::Why::Refused:
        return tr("The link did not take it.");
    case EngineUnsent::Why::NotRunning:
        return tr("The engine has stopped. Restart the app when the vehicle is safe.");
    case EngineUnsent::Why::NotAnswering:
        return tr("The engine does not answer.");
    }
    return {};
}

}  // namespace

QString EngineUnsent::text() const
{
    if (why == Why::UnknownMessage) {
        return tr("The message %1 was not sent. %2").arg(message).arg(reason(why));
    }
    if (!asked) {
        return tr("Nothing is sent to vehicle %1 now. %2").arg(vehicle).arg(reason(why));
    }
    QString what;
    if (emergencyStop) {
        what = tr("Emergency stop");
    } else if (message == MAVLINK_MSG_ID_SET_MODE) {
        what = tr("Flight mode");
    } else if (command != 0) {
        const auto id = static_cast<MAV_CMD>(command);
        what = MissionCommandTree::instance()->friendlyName(id);
        if (what.isEmpty()) {
            what = MissionCommandTree::instance()->rawName(id);
        }
    } else {
        what = tr("Go to a point or height");
    }
    return tr("NOT SENT to vehicle %1: %2. %3").arg(QString::number(vehicle), what, reason(why));
}

void EngineUnsentTexts::say(const EngineUnsent &unsent)
{
    if (!unsent.asked && unsent.why != EngineUnsent::Why::UnknownMessage) {
        // To nobody: there is no vehicle yet. And that a link is closed or the engine has stopped is on the screen already
        if (unsent.vehicle == 0 || unsent.why == EngineUnsent::Why::LinkClosed || unsent.why == EngineUnsent::Why::NotRunning
                || unsent.why == EngineUnsent::Why::NotAnswering) {
            return;
        }
    }
    const QString text = unsent.text();
    QDeadlineTimer &quiet = _quiet.insert(text, _quiet.value(text, QDeadlineTimer(0))).value();
    if (!quiet.hasExpired()) {
        return;
    }
    quiet = QDeadlineTimer(unsent.asked ? kAskedAgain : kStreamAgain);
    QGC::showAppMessage(text);
}
