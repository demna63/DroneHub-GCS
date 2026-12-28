#include "FlyActionsUITest.h"

#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSet>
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

QQuickItem *itemNamed(QQuickItem *item, const QString &name)
{
    if (item->objectName() == name) {
        return item;
    }
    const auto children = item->childItems();
    for (QQuickItem *const child : children) {
        if (QQuickItem *const found = itemNamed(child, name)) {
            return found;
        }
    }
    return nullptr;
}

/// The list of actions as the Fly view makes it
std::unique_ptr<QObject> panelWith(QQuickItem *hud, QmlObjectListModel &actions)
{
    QQmlComponent component(qmlEngine(hud));
    component.loadFromModule("QGroundControl.FlyView", "FlyViewAdditionalActionsPanel");
    const QVariantMap none = {{QStringLiteral("model"), QVariantList()}};
    std::unique_ptr<QObject> panel(component.createWithInitialProperties({
        {QStringLiteral("additionalActions"), none},
        {QStringLiteral("customActions"), none},
        {QStringLiteral("mavlinkActions"), QVariant::fromValue(&actions)},
    }, qmlContext(hud)));
    if (!panel) {
        qWarning() << component.errorString();
    }
    return panel;
}

QStringList offeredBy(QObject *panel)
{
    QVariant offered;
    (void) QMetaObject::invokeMethod(panel, "_sortedMavlinkActions", Q_RETURN_ARG(QVariant, offered));
    QStringList labels;
    const QVariantList list = offered.canConvert<QJSValue>() ? offered.value<QJSValue>().toVariant().toList() : offered.toList();
    for (const QVariant &action : list) {
        labels += action.value<QObject *>()->property("label").toString();
    }
    return labels;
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

            const std::unique_ptr<QObject> panel = panelWith(hud, actions);
            QVERIFY(panel);
            QStringList labels = offeredBy(panel.get());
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

/// The panel knows these actions by their labels. The labels are those of the file that comes with the app (#167)
void FlyActionsUITest::_bundledActionsThatPx4Refuses()
{
    QFile file(QStringLiteral(":/custom/mavlink-actions/DroneHub-flyview-actions.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonArray bundled = QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("actions")).toArray();
    QVERIFY(!bundled.isEmpty());

    runWithMockLink(
        [] { return MockLink::startPX4MockLink(); },
        [this, &bundled](QPointer<MockLink>, Vehicle *vehicle) {
            QTRY_VERIFY_WITH_TIMEOUT(vehicle->parameterManager()->parametersReady(), TestTimeout::longMs());
            QQuickItem *const hud = hudIn(_rootItem);
            QVERIFY(hud);

            static const QSet<int> refused = {MAV_CMD_DO_SET_SERVO, MAV_CMD_DO_SET_RELAY, MAV_CMD_DO_FENCE_ENABLE};
            QmlObjectListModel actions;
            QStringList labelsOfRefused;
            for (const QJsonValue &value : bundled) {
                const QJsonObject action = value.toObject();
                const QString label = action.value(QStringLiteral("label")).toString();
                const int command = action.value(QStringLiteral("mavCmd")).toInt();
                actions.append(new MavlinkAction(label, action.value(QStringLiteral("description")).toString(), static_cast<MAV_CMD>(command), MAV_COMP_ID_AUTOPILOT1, 0, 0, 0, 0, 0, 0, 0, true, false, &actions));
                if (refused.contains(command)) {
                    labelsOfRefused += label;
                }
            }
            const std::unique_ptr<QObject> panel = panelWith(hud, actions);
            QVERIFY(panel);

            const QVariant property = panel->property("_notForPx4");
            QStringList hidden = property.canConvert<QJSValue>() ? property.value<QJSValue>().toVariant().toStringList() : property.toStringList();
            hidden.sort();
            labelsOfRefused.sort();
            QCOMPARE(hidden, labelsOfRefused);
            const QStringList offered = offeredBy(panel.get());
            QVERIFY(!offered.isEmpty());
            for (const QString &label : std::as_const(labelsOfRefused)) {
                QVERIFY2(!offered.contains(label), qPrintable(label));
            }
        });
}

/// A message that goes away is not enough: the light of the toolbar says it as long as parameters are missing (#167)
void FlyActionsUITest::_incompleteParametersStayInTheToolbar()
{
    ignoreLogMessage("Utilities.QGCStateMachine", QtWarningMsg, QRegularExpression("Timeout \"PARAM_REQUEST_READ:WaitForParamResponseState\""));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage"));
    runWithMockLink(
        [] { return MockLink::startPX4MockLink(MockConfiguration::OptionNone, MockConfiguration::FailMissingParamOnAllRequests); },
        [this](QPointer<MockLink>, Vehicle *vehicle) {
            QTRY_VERIFY_WITH_TIMEOUT(vehicle->parameterManager()->parametersReady(), TestTimeout::longMs());
            QVERIFY(vehicle->parameterManager()->missingParameters());
            const QString warning = vehicle->parameterManager()->property("loadWarning").toString();
            QVERIFY(!warning.isEmpty());
            QQuickItem *const health = itemNamed(_rootItem, QStringLiteral("vehicleHealth"));
            QVERIFY(health);
            QTRY_VERIFY_WITH_TIMEOUT(health->isVisible(), TestTimeout::mediumMs());
            QVERIFY(health->property("_reasons").toString().contains(warning));
            QVERIFY(health->property("_worstLevel").toInt() != health->property("_levelOk").toInt());
        });
}
