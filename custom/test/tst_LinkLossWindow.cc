#include <QtTest/QtTest>

#include "LinkLossWindow.h"

using DroneHub::LinkLossWindow;

class tst_LinkLossWindow : public QObject
{
    Q_OBJECT

private slots:
    void tooLittleSaysNothing();
    void aBadStartIsForgotten();
    void aLinkThatJustWentBadIsSeen();
    void silenceSaysNothing();
    void countersThatRestart();
};

void tst_LinkLossWindow::tooLittleSaysNothing()
{
    LinkLossWindow window;
    QVERIFY(qIsNaN(window.percent()));
    window.add(1000, 500);
    QVERIFY(qIsNaN(window.percent()));      // totals of the past, not of the last second
    window.add(1010, 505);
    QVERIFY(qIsNaN(window.percent()));
}

void tst_LinkLossWindow::aBadStartIsForgotten()
{
    LinkLossWindow window;
    window.add(0, 0);
    window.add(50, 50);
    QCOMPARE(window.percent(), 50.);
    for (int second = 1; second <= LinkLossWindow::kSeconds; second++) {
        window.add(50 + second * 100, 50);
    }
    QCOMPARE(window.percent(), 0.);
}

void tst_LinkLossWindow::aLinkThatJustWentBadIsSeen()
{
    LinkLossWindow window;
    for (int second = 0; second < 600; second++) {
        window.add(second * 100, 0);
    }
    QCOMPARE(window.percent(), 0.);
    qint64 received = 59900;
    for (int second = 1; second <= LinkLossWindow::kSeconds; second++) {
        received += 75;
        window.add(received, second * 25);
    }
    QCOMPARE(window.percent(), 25.);
}

void tst_LinkLossWindow::silenceSaysNothing()
{
    LinkLossWindow window;
    for (int second = 0; second <= LinkLossWindow::kSeconds; second++) {
        window.add(1000, 10);
    }
    QVERIFY(qIsNaN(window.percent()));
}

void tst_LinkLossWindow::countersThatRestart()
{
    LinkLossWindow window;
    window.add(1000, 100);
    window.add(1100, 100);
    window.add(10, 0);
    QVERIFY(qIsNaN(window.percent()));
    window.add(110, 0);
    QCOMPARE(window.percent(), 0.);
}

QTEST_APPLESS_MAIN(tst_LinkLossWindow)
#include "tst_LinkLossWindow.moc"
