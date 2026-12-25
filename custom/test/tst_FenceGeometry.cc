#include "FenceGeometry.h"

#include <QtTest/QtTest>

using DroneHub::FenceGeometry;
using Area = FenceGeometry::Area;

class TestFenceGeometry : public QObject
{
    Q_OBJECT

private:
    static Area circle(QPointF center, double radius, bool inclusion = true) { return { inclusion, {}, center, radius }; }
    static Area square(double x, double y, double size, bool inclusion = true)
    {
        return { inclusion, { {x, y}, {x + size, y}, {x + size, y + size}, {x, y + size} }, {}, 0. };
    }

private slots:
    void noFence()
    {
        QVERIFY(FenceGeometry({}, false).allows(QPointF(1e6, 1e6)));
    }

    void circleAroundPartOfTheSurvey()
    {
        const FenceGeometry fence({ circle({0, 0}, 129.9) }, false);
        QVERIFY(fence.allows(QPointF(100, 50)));
        QVERIFY(!fence.allows(QPointF(100, 100)));
        QVERIFY(!fence.allows(QPointF(0, 0), QPointF(100, 100)));
        QVERIFY(fence.allows(QPointF(130, 0)));     // on the line
    }

    void wayAcrossANotch()
    {
        const Area notched { true, { {0, 0}, {100, 0}, {100, 100}, {60, 100}, {60, 20}, {40, 20}, {40, 100}, {0, 100} }, {}, 0. };
        const FenceGeometry fence({ notched }, false);
        QVERIFY(fence.allows(QPointF(20, 80)));
        QVERIFY(fence.allows(QPointF(80, 80)));
        QVERIFY(!fence.allows(QPointF(20, 80), QPointF(80, 80)));
        QVERIFY(fence.allows(QPointF(20, 10), QPointF(80, 10)));
    }

    void smallExclusionOnTheWay()
    {
        const FenceGeometry round({ circle({50, 0}, 2, false) }, false);
        QVERIFY(!round.allows(QPointF(0, 0), QPointF(1000, 0)));
        QVERIFY(round.allows(QPointF(0, 10), QPointF(1000, 10)));
        const FenceGeometry angular({ square(48, -1, 3, false) }, false);
        QVERIFY(!angular.allows(QPointF(0, 0), QPointF(1000, 0)));
    }

    void severalInclusionAreas()
    {
        const QList<Area> two { square(0, 0, 100), square(90, 0, 100) };
        QVERIFY(FenceGeometry(two, true).allows(QPointF(10, 50), QPointF(180, 50)));
        QVERIFY(!FenceGeometry(two, false).allows(QPointF(10, 50)));
        QVERIFY(FenceGeometry(two, false).allows(QPointF(95, 50)));
    }
};

QTEST_APPLESS_MAIN(TestFenceGeometry)
#include "tst_FenceGeometry.moc"
