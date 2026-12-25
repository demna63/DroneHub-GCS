#include "SearchMatch.h"

#include <QtTest/QTest>

using namespace DroneHub::SearchMatch;

class tst_SearchMatch : public QObject
{
    Q_OBJECT

private slots:
    void parse_splits();
    void matches_data();
    void matches();
    void order_data();
    void order();
};

void tst_SearchMatch::parse_splits()
{
    const QList<Term> terms = parse(QStringLiteral("  BATT_LOW  volt "));
    QCOMPARE(terms.size(), 3);
    QCOMPARE(terms.at(0).text, QStringLiteral("batt"));
    QCOMPARE(terms.at(1).text, QStringLiteral("low"));
    QCOMPARE(terms.at(2).text, QStringLiteral("volt"));
    QVERIFY(parse(QStringLiteral(" _ ")).isEmpty());
}

void tst_SearchMatch::matches_data()
{
    QTest::addColumn<QString>("query");
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("text");
    QTest::addColumn<bool>("found");

    QTest::newRow("empty")              << ""                  << "BATT_LOW_VOLT"  << "Low battery voltage"  << false;
    QTest::newRow("part of the name")   << "low_volt"          << "BATT_LOW_VOLT"  << ""                     << true;
    QTest::newRow("any order")          << "volt batt"         << "BATT_LOW_VOLT"  << ""                     << true;
    QTest::newRow("name and text")      << "batt threshold"    << "BATT_LOW_VOLT"  << "Failsafe threshold"   << true;
    QTest::newRow("one word missing")   << "batt gyro"         << "BATT_LOW_VOLT"  << "Low battery voltage"  << false;
    QTest::newRow("georgian")           << "ბატარეა"           << "BATT_LOW_VOLT"  << ""                     << true;
    QTest::newRow("georgian ending")    << "ბატარეის ძაბვა"    << "BATT_LOW_VOLT"  << ""                     << true;
    QTest::newRow("georgian, typing")   << "ბატ"               << "BAT1_V_EMPTY"   << ""                     << true;
    QTest::newRow("px4 spelling")       << "battery low"       << "BAT_LOW_THR"    << "Low threshold"        << true;
    QTest::newRow("georgian, 2 letters") << "ბა"               << "BAT1_V_EMPTY"   << ""                     << false;
    QTest::newRow("inside a described word") << "low"           << "COM_ARMABLE"    << "Flag to allow arming" << false;
    QTest::newRow("two georgian words") << "ბატარეა დაბალი"    << "BAT_LOW_THR"    << "Low threshold"        << true;
    QTest::newRow("synonym word start") << "კალიბრაცია"        << "EKF2_X"         << "Vertical velocity"    << false;
    QTest::newRow("georgian title")     << "კვება"             << "კვება"          << ""                     << true;
}

void tst_SearchMatch::matches()
{
    QFETCH(QString, query);
    QFETCH(QString, name);
    QFETCH(QString, text);
    QFETCH(bool, found);
    QCOMPARE(score(parse(query), name, text) > 0, found);
}

void tst_SearchMatch::order_data()
{
    QTest::addColumn<QString>("query");
    QTest::addColumn<QString>("better");
    QTest::addColumn<QString>("worse");

    QTest::newRow("exact before prefix")    << "power"  << "Power"          << "Power Module";
    QTest::newRow("prefix before middle")   << "batt"   << "BATT_CAPACITY"  << "SIM_BATT_VOLTAGE";
    QTest::newRow("word before inside")     << "arm"    << "BATT_ARM_VOLT"  << "ALARM_LEVEL";
    QTest::newRow("phrase before spread")   << "com_low" << "COM_LOW_BAT_ACT" << "COM_FLTT_LOW_ACT";
    QTest::newRow("first copy first")       << "battery" << "BATT_MONITOR"  << "BATT2_MONITOR";
    QTest::newRow("main switch first")      << "battery" << "BATT_MONITOR"  << "BATT_ARM_MAH";
    QTest::newRow("shorter first")          << "gyro"   << "GYRO_RATE"      << "GYRO_CALIBRATION_ENABLED";
}

void tst_SearchMatch::order()
{
    QFETCH(QString, query);
    QFETCH(QString, better);
    QFETCH(QString, worse);
    const QList<Term> terms = parse(query);
    QVERIFY(score(terms, better, QString()) > score(terms, worse, QString()));
    // A description never beats a name
    QVERIFY(score(terms, worse, QString()) > score(terms, QStringLiteral("X"), query));
}

QTEST_APPLESS_MAIN(tst_SearchMatch)
#include "tst_SearchMatch.moc"
