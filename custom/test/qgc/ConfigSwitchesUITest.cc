#include "ConfigSwitchesUITest.h"

#include <QtQuick/QQuickItem>
#include <QtTest/QTest>

#include "CustomPlugin.h"
#include "Fact.h"
#include "MockLink.h"
#include "ParameterManager.h"
#include "StagedParameters.h"
#include "Vehicle.h"

UT_REGISTER_TEST(ConfigSwitchesUITest, TestLabel::Integration)

namespace {

/// The visible rows of ParamSwitch.qml with `custom`, from top to bottom
void collectSwitches(QQuickItem *item, QList<QQuickItem *> &switches)
{
    if (!item->isVisible()) {
        return;
    }
    if (item->metaObject()->indexOfProperty("bitMask") >= 0 && item->property("custom").toBool()) {
        switches.append(item);
        return;
    }
    const auto children = item->childItems();
    for (QQuickItem *const child : children) {
        collectSwitches(child, switches);
    }
}

QList<bool> statesOf(const QList<QQuickItem *> &switches)
{
    QList<bool> states;
    for (const QQuickItem *const one : switches) {
        states.append(one->property("checked").toBool());
    }
    return states;
}

QQuickItem *buttonIn(QQuickItem *item)
{
    if (item->inherits("QQuickAbstractButton") && item->metaObject()->indexOfProperty("on") >= 0) {
        return item;
    }
    const auto children = item->childItems();
    for (QQuickItem *const child : children) {
        if (QQuickItem *const button = buttonIn(child)) {
            return button;
        }
    }
    return nullptr;
}

/// The switch of this parameter: the only one on the page that follows it from 0 to `on` and back. Leaves the parameter at `on`
QQuickItem *switchOf(QQuickItem *page, Fact *fact, int on)
{
    const auto switchesWith = [page, fact](int value) {
        fact->setRawValue(value);
        QTest::qWait(300);
        QList<QQuickItem *> switches;
        collectSwitches(page, switches);
        return switches;
    };
    const QList<bool> whenOff = statesOf(switchesWith(0));
    const QList<QQuickItem *> switches = switchesWith(on);
    const QList<bool> whenOn = statesOf(switches);
    QQuickItem *found = nullptr;
    for (int i = 0; i < whenOn.size() && whenOn.size() == whenOff.size(); i++) {
        if (whenOn[i] && !whenOff[i]) {
            if (found) {
                return nullptr;
            }
            found = switches[i];
        }
    }
    return found;
}

StagedParameters *stagedParameters()
{
    return qobject_cast<StagedParameters *>(qobject_cast<CustomPlugin *>(QGCCorePlugin::instance())->stagedParameters());
}

}  // namespace

void ConfigSwitchesUITest::_failsafeSwitchesShowTheVehicle_data()
{
    QTest::addColumn<QString>("parameter");
    QTest::addColumn<int>("on");
    QTest::newRow("ground station") << QStringLiteral("FS_GCS_ENABLE") << 1;
    QTest::newRow("radio") << QStringLiteral("FS_THR_ENABLE") << 1;
    QTest::newRow("EKF") << QStringLiteral("FS_EKF_ACTION") << 1;
    QTest::newRow("dead reckoning") << QStringLiteral("FS_DR_ENABLE") << 2;
}

/// A failsafe that is on in the vehicle must not look switched off, and a click must be able to switch it off
void ConfigSwitchesUITest::_failsafeSwitchesShowTheVehicle()
{
    QFETCH(QString, parameter);
    QFETCH(int, on);
    runWithMockLink([] { return MockLink::startAPMArduCopterMockLink(); }, [&](QPointer<MockLink>, Vehicle *vehicle) {
        ParameterManager *const parameters = vehicle->parameterManager();
        QTRY_VERIFY_WITH_TIMEOUT(parameters->parametersReady(), TestTimeout::longMs());
        QVERIFY(parameters->parameterExists(ParameterManager::defaultComponentId, parameter));
        Fact *const fact = parameters->getParameter(ParameterManager::defaultComponentId, parameter);

        navigateToConfigureView();
        if (QTest::currentTestFailed()) {
            return;
        }
        QVERIFY(clickSidebarButton(QStringLiteral("vehicleConfig_comp_Failsafes")));
        QQuickItem *const page = findVisibleItem(_rootItem, QStringLiteral("vehicleConfig_panelLoader"), 2000);
        QVERIFY(page);

        // Which of the switches belongs to the parameter: the one that follows it, and no other does
        const auto statesWith = [&](int value) {
            fact->setRawValue(value);
            QTest::qWait(300);
            QList<QQuickItem *> switches;
            collectSwitches(page, switches);
            return statesOf(switches);
        };
        const QList<bool> whenOff = statesWith(0);
        const QList<bool> whenOn = statesWith(on);
        QCOMPARE_GE(whenOff.size(), 4);
        QCOMPARE(whenOn.size(), whenOff.size());
        QList<int> follows;
        for (int i = 0; i < whenOn.size(); i++) {
            if (whenOn[i] != whenOff[i]) {
                follows.append(i);
            }
        }
        QCOMPARE(follows.size(), 1);
        QVERIFY(whenOn[follows.first()]);

        // A click asks for the other state, and the vehicle keeps its value until it is written
        QList<QQuickItem *> switches;
        collectSwitches(page, switches);
        QQuickItem *const row = switches[follows.first()];
        QQuickItem *const button = buttonIn(row);
        QVERIFY(button);
        QVERIFY(!button->property("changed").toBool());
        QVERIFY(QMetaObject::invokeMethod(button, "click"));
        StagedParameters *const staged = qobject_cast<StagedParameters *>(
            qobject_cast<CustomPlugin *>(QGCCorePlugin::instance())->stagedParameters());
        QVERIFY(staged);
        QTRY_VERIFY(!row->property("checked").toBool());
        QCOMPARE(staged->rawValue(fact).toInt(), 0);
        QCOMPARE(fact->rawValue().toInt(), on);

        // What is not in the vehicle yet has another color: only this switch, and only as long as it differs
        const auto changed = [&]() {
            QList<int> which;
            for (int i = 0; i < switches.size(); i++) {
                if (buttonIn(switches[i])->property("changed").toBool()) {
                    which.append(i);
                }
            }
            return which;
        };
        QCOMPARE(changed(), follows);
        QVERIFY(QMetaObject::invokeMethod(button, "click"));
        QCOMPARE(changed(), QList<int>());
        QCOMPARE(staged->setRaw(fact, 3), QString());       // another action: on, as in the vehicle
        QVERIFY(staged->contains(fact));
        QVERIFY(row->property("checked").toBool());
        QCOMPARE(changed(), QList<int>());
        staged->discardAll();
        waitForParamRefreshQuiet(vehicle);
    });
}

void ConfigSwitchesUITest::_switchedOnAgainItDoesTheSame_data()
{
    // None of these actions is the one that the page takes for "on"
    QTest::addColumn<QString>("parameter");
    QTest::addColumn<int>("action");
    QTest::addColumn<int>("other");             // what Claude suggests
    QTest::newRow("ground station: land") << QStringLiteral("FS_GCS_ENABLE") << 5 << 3;
    QTest::newRow("radio: land") << QStringLiteral("FS_THR_ENABLE") << 3 << 4;
    QTest::newRow("EKF: altitude hold") << QStringLiteral("FS_EKF_ACTION") << 2 << 3;
    QTest::newRow("dead reckoning: return") << QStringLiteral("FS_DR_ENABLE") << 2 << 3;
}

/// Off and on again must not turn a return into a landing. Also when "off" was written in between, and the page was left
void ConfigSwitchesUITest::_switchedOnAgainItDoesTheSame()
{
    QFETCH(QString, parameter);
    QFETCH(int, action);
    QFETCH(int, other);
    runWithMockLink([] { return MockLink::startAPMArduCopterMockLink(); }, [&](QPointer<MockLink>, Vehicle *vehicle) {
        ParameterManager *const parameters = vehicle->parameterManager();
        QTRY_VERIFY_WITH_TIMEOUT(parameters->parametersReady(), TestTimeout::longMs());
        Fact *const fact = parameters->getParameter(ParameterManager::defaultComponentId, parameter);
        StagedParameters *const staged = stagedParameters();
        QVERIFY(staged);

        navigateToConfigureView();
        if (QTest::currentTestFailed()) {
            return;
        }
        QVERIFY(clickSidebarButton(QStringLiteral("vehicleConfig_comp_Failsafes")));
        QQuickItem *page = findVisibleItem(_rootItem, QStringLiteral("vehicleConfig_panelLoader"), 2000);
        QVERIFY(page);
        const QQuickItem *const row = switchOf(page, fact, action);
        QVERIFY(row);
        QList<QQuickItem *> switches;
        collectSwitches(page, switches);
        const qsizetype which = switches.indexOf(row);

        const auto press = [&]() {
            QList<QQuickItem *> now;
            collectSwitches(page, now);
            QQuickItem *const button = which < now.size() ? buttonIn(now[which]) : nullptr;
            return button && QMetaObject::invokeMethod(button, "click");
        };
        QVERIFY(press());
        QCOMPARE(staged->rawValue(fact).toInt(), 0);
        QVERIFY(press());
        QCOMPARE(staged->rawValue(fact).toInt(), action);
        QVERIFY(!staged->contains(fact));       // as in the vehicle: nothing to write

        QVERIFY(press());
        staged->write();
        QTRY_VERIFY_WITH_TIMEOUT(!staged->writing(), TestTimeout::longMs());
        QCOMPARE(fact->rawValue().toInt(), 0);
        QVERIFY(clickSidebarButton(QStringLiteral("vehicleConfig_summary")));
        QTest::qWait(300);
        QVERIFY(clickSidebarButton(QStringLiteral("vehicleConfig_comp_Failsafes")));
        QTest::qWait(300);
        page = findVisibleItem(_rootItem, QStringLiteral("vehicleConfig_panelLoader"), 2000);
        QVERIFY(page);
        QVERIFY(press());
        QCOMPARE(staged->rawValue(fact).toInt(), action);
        staged->discardAll();

        // Claude suggests another action for what is off now. The user says no with the switch, and later switches it on himself
        QCOMPARE(staged->suggest(fact, other), QString());
        QVERIFY(press());
        QCOMPARE(staged->rawValue(fact).toInt(), 0);
        QVERIFY(press());
        QCOMPARE(staged->rawValue(fact).toInt(), action);
        QCOMPARE(staged->suggestedCount(), 0);
        staged->discardAll();

        // And for what is on in the vehicle: off and on is the one of the vehicle, not the suggestion without its mark
        fact->setRawValue(action);
        QTest::qWait(300);
        QCOMPARE(staged->suggest(fact, other), QString());
        QVERIFY(press());
        QVERIFY(press());
        QCOMPARE(staged->rawValue(fact).toInt(), action);
        QVERIFY(!staged->contains(fact));
        staged->discardAll();
        waitForParamRefreshQuiet(vehicle);
    });
}
