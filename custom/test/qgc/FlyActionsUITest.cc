#include "FlyActionsUITest.h"

#include <QtQml/QJSValue>
#include <QtQml/QQmlComponent>
#include <QtQml/QQmlContext>
#include <QtQml/QQmlEngine>
#include <QtQuick/QQuickItem>
#include <QtTest/QTest>

#include <memory>

#include "MavlinkAction.h"
#include "MockLink.h"
#include "ParameterManager.h"
#include "QmlObjectListModel.h"
#include "Vehicle.h"

UT_REGISTER_TEST(FlyActionsUITest, TestLabel::Integration)

namespace {

/// An item inside of the Fly view, known by its function: what is made in its context finds what the Fly view finds
QQuickItem *hudIn(QQuickItem *item)
{
    if (item->metaObject()->indexOfMethod("_metricValue(QVariant)") >= 0) {
        return item;
    }
    const auto children = item->childItems();
    for (QQuickItem *const child : children) {
        if (QQuickItem *const hud = hudIn(child)) {
            return hud;
        }
    }
    return nullptr;
}

}  // namespace

void FlyActionsUITest::_refusedByPx4OnlyForArduPilot_data()
{
    QTest::addColumn<bool>("px4");
    QTest::newRow("PX4") << true;
    QTest::newRow("ArduPilot") << false;
}

/// PX4 v1.18.0 answers DO_SET_SERVO, DO_SET_RELAY and DO_FENCE_ENABLE with MAV_RESULT_UNSUPPORTED (#162). What the user has
/// written stays
void FlyActionsUITest::_refusedByPx4OnlyForArduPilot()
{
    QFETCH(bool, px4);
    runWithMockLink(
        [px4] { return px4 ? MockLink::startPX4MockLink() : MockLink::startAPMArduCopterMockLink(); },
        [this, px4](QPointer<MockLink>, Vehicle *vehicle) {
            QTRY_VERIFY_WITH_TIMEOUT(vehicle->parameterManager()->parametersReady(), TestTimeout::longMs());
            QQuickItem *const hud = hudIn(_rootItem);
            QVERIFY(hud);

            QmlObjectListModel actions;
            const auto add = [&actions](const char *label, MAV_CMD command) {
                actions.append(new MavlinkAction(QString::fromUtf8(label), QStringLiteral("Payload · x"), command, MAV_COMP_ID_AUTOPILOT1, 1, 2000, 0, 0, 0, 0, 0, true, false, &actions));
            };
            add("Servo — On", MAV_CMD_DO_SET_SERVO);
            add("Servo — Off", MAV_CMD_DO_SET_SERVO);
            add("Relay 1 — On", MAV_CMD_DO_SET_RELAY);
            add("Relay 1 — Off", MAV_CMD_DO_SET_RELAY);
            add("Fence — Enable", MAV_CMD_DO_FENCE_ENABLE);
            add("Fence — Disable", MAV_CMD_DO_FENCE_ENABLE);
            add("My winch", MAV_CMD_DO_SET_SERVO);
            add("My lamp", MAV_CMD_DO_SET_RELAY);
            add("Log — Start", MAV_CMD_LOGGING_START);

            QQmlComponent component(qmlEngine(hud));
            component.loadFromModule("QGroundControl.FlyView", "FlyViewAdditionalActionsPanel");
            const QVariantMap none = {{QStringLiteral("model"), QVariantList()}};
            const std::unique_ptr<QObject> panel(component.createWithInitialProperties({
                {QStringLiteral("additionalActions"), none},
                {QStringLiteral("customActions"), none},
                {QStringLiteral("mavlinkActions"), QVariant::fromValue(&actions)},
            }, qmlContext(hud)));
            QVERIFY2(panel, qPrintable(component.errorString()));

            QVariant offered;
            QVERIFY(QMetaObject::invokeMethod(panel.get(), "_sortedMavlinkActions", Q_RETURN_ARG(QVariant, offered)));
            QStringList labels;
            const QVariantList list = offered.canConvert<QJSValue>() ? offered.value<QJSValue>().toVariant().toList() : offered.toList();
            for (const QVariant &action : list) {
                labels += action.value<QObject *>()->property("label").toString();
            }
            labels.sort();
            QStringList expected = {QStringLiteral("Log — Start"), QStringLiteral("My lamp"), QStringLiteral("My winch")};
            if (!px4) {
                expected << QStringLiteral("Servo — Off") << QStringLiteral("Servo — On") << QStringLiteral("Relay 1 — Off") << QStringLiteral("Relay 1 — On")
                         << QStringLiteral("Fence — Disable") << QStringLiteral("Fence — Enable");
                expected.sort();
            }
            QCOMPARE(labels, expected);
        });
}
