#include "MotorStopUITest.h"

#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>
#include <QtTest/QTest>

#include "MockLink.h"
#include "ParameterManager.h"
#include "Vehicle.h"

UT_REGISTER_TEST(MotorStopUITest, TestLabel::Integration)

void MotorStopUITest::_leavingThePageStops_data()
{
    QTest::addColumn<bool>("withSpace");
    QTest::addColumn<bool>("destroyed");
    QTest::newRow("Space, the page is hidden") << true << false;
    QTest::newRow("Space, another page takes its place") << true << true;
    QTest::newRow("mouse, the page is hidden") << false << false;
    QTest::newRow("mouse, another page takes its place") << false << true;
}

/// "One by one" is held and the page goes away: one stop is sent at once, and no next motor starts
void MotorStopUITest::_leavingThePageStops()
{
    QFETCH(bool, withSpace);
    QFETCH(bool, destroyed);
    runWithMockLink([] { return MockLink::startAPMArduCopterMockLink(); }, [&](QPointer<MockLink> link, Vehicle *vehicle) {
        QTRY_VERIFY_WITH_TIMEOUT(vehicle->parameterManager()->parametersReady(), TestTimeout::longMs());
        navigateToConfigureView();
        if (QTest::currentTestFailed()) {
            return;
        }
        QVERIFY(clickSidebarButton(QStringLiteral("vehicleConfig_comp_Motors")));
        QQuickItem *const loader = findVisibleItem(_rootItem, QStringLiteral("vehicleConfig_panelLoader"), 2000);
        QVERIFY(loader);
        QQuickItem *const safety = findVisibleItem(_rootItem, QStringLiteral("motorSafety"), 2000);
        QQuickItem *const throttle = findVisibleItem(_rootItem, QStringLiteral("motorThrottle"), 2000);
        QQuickItem *const all = findVisibleItem(_rootItem, QStringLiteral("motorAll"), 2000);
        QVERIFY(safety && throttle && all);
        QVERIFY(QMetaObject::invokeMethod(safety, "clicked"));
        QTRY_VERIFY(all->isEnabled());
        QVERIFY(throttle->setProperty("value", 10));

        // The window of the test is low: the button may be below its edge
        for (QQuickItem *item = all->parentItem(); item; item = item->parentItem()) {
            if (item->inherits("QQuickFlickable")) {
                const qreal below = all->mapToItem(item, QPointF(0, all->height())).y() - item->height();
                item->setProperty("contentY", item->property("contentY").toReal() + qMax(0., below));
                break;
            }
        }
        QTest::qWait(100);

        QQuickWindow *const window = all->window();
        const QPoint middle = all->mapToScene(QPointF(all->width() / 2, all->height() / 2)).toPoint();
        link->clearReceivedMavCommandCounts();
        const auto sent = [&link] { return link->receivedMavCommandCount(MAV_CMD_DO_MOTOR_TEST); };
        if (withSpace) {
            all->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyPress(window, Qt::Key_Space);
        } else {
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, middle);
        }
        QTRY_COMPARE(sent(), 1);
        QVERIFY(all->property("pressed").toBool());

        if (destroyed) {
            QVERIFY(loader->setProperty("source", QUrl()));
        } else {
            loader->setVisible(false);
        }
        QTRY_COMPARE_WITH_TIMEOUT(sent(), 2, 1000);
        // Longer than one step of the row
        QTest::qWait(2000);
        QCOMPARE(sent(), 2);

        // Shown again with the key still down: nothing starts by itself, and letting go sends nothing more
        loader->setVisible(true);
        QTest::qWait(300);
        if (withSpace) {
            QTest::keyRelease(window, Qt::Key_Space);
        } else {
            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, middle);
        }
        QTest::qWait(300);
        QCOMPARE(sent(), 2);
    });
}
