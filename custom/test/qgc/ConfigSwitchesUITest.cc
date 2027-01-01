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
        QVERIFY(QMetaObject::invokeMethod(button, "click"));
        StagedParameters *const staged = qobject_cast<StagedParameters *>(
            qobject_cast<CustomPlugin *>(QGCCorePlugin::instance())->stagedParameters());
        QVERIFY(staged);
        QTRY_VERIFY(!row->property("checked").toBool());
        QCOMPARE(staged->rawValue(fact).toInt(), 0);
        QCOMPARE(fact->rawValue().toInt(), on);
        staged->discardAll();
        waitForParamRefreshQuiet(vehicle);
    });
}
