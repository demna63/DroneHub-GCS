#include <QtCore/QJsonDocument>
#include <QtTest/QtTest>

#include "MissionDraft.h"

class tst_MissionDraft : public QObject
{
    Q_OBJECT

private:
    static QJsonObject _mission()
    {
        return QJsonObject{
            { "title", "Roof" }, { "takeoff_altitude_m", 20 }, { "speed_m_s", 4 }, { "finish", "return" },
            { "waypoints", QJsonArray{ _point(41.7160, 44.8270, 30), _point(41.7160, 44.8280, 40) } },
        };
    }
    static QJsonObject _point(double latitude, double longitude, double altitude)
    {
        return QJsonObject{ { "latitude", latitude }, { "longitude", longitude }, { "altitude_m", altitude } };
    }
    static QList<int> _commands(const MissionDraft &draft)
    {
        QList<int> commands;
        const QJsonArray items = draft.planItems();
        for (const QJsonValue &item : items) {
            commands.append(item.toObject().value("command").toInt());
        }
        return commands;
    }

    const MissionDraft::Position _home{ 41.7151, 44.8271 };

private slots:
    void distance()
    {
        // One degree of latitude
        QVERIFY(qAbs(MissionDraft::metersBetween({ 41., 44. }, { 42., 44. }) - 111195.) < 5.);
        QCOMPARE(MissionDraft::metersBetween(_home, _home), 0.);
        // Across the date line
        QVERIFY(MissionDraft::metersBetween({ 0., 179.9995 }, { 0., -179.9995 }) < 120.);
    }

    void items()
    {
        MissionDraft draft;
        QCOMPARE(draft.parse(_mission(), _home), QString());
        QCOMPARE(_commands(draft), QList<int>({ 22, 178, 16, 16, 20 }));
        const QJsonArray items = draft.planItems();
        for (int i = 0; i < items.count(); i++) {
            QCOMPARE(items.at(i).toObject().value("doJumpId").toInt(), i + 1);
            QCOMPARE(items.at(i).toObject().value("params").toArray().count(), 7);
        }
        const QJsonObject takeoff = items.at(0).toObject();
        QCOMPARE(takeoff.value("Altitude").toDouble(), 20.);
        QCOMPARE(takeoff.value("frame").toInt(), 3);
        QCOMPARE(takeoff.value("params").toArray().at(4).toDouble(), _home.latitude);
        QCOMPARE(draft.highest(), 40.);
        QCOMPARE(draft.waypointCount(), 2);
        QVERIFY(draft.farthest() > 100. && draft.farthest() < 130.);
        QVERIFY(draft.distance() > 280. && draft.distance() < 330.);
    }

    void endings()
    {
        MissionDraft draft;
        QJsonObject mission = _mission();
        mission.remove("speed_m_s");
        mission.insert("finish", "land");
        QCOMPARE(draft.parse(mission, _home), QString());
        QCOMPARE(_commands(draft), QList<int>({ 22, 16, 16, 21 }));
        QCOMPARE(draft.planItems().last().toObject().value("Altitude").toDouble(), 0.);
        mission.insert("finish", "hold");
        QCOMPARE(draft.parse(mission, _home), QString());
        QCOMPARE(_commands(draft), QList<int>({ 22, 16, 16 }));
    }

    void withoutHome()
    {
        MissionDraft draft;
        QCOMPARE(draft.parse(_mission(), std::nullopt), QString());
        QCOMPARE(draft.home().latitude, 41.7160);
    }

    void refused_data()
    {
        QTest::addColumn<QByteArray>("change");
        QTest::addColumn<QString>("problem");
        QTest::newRow("no title") << QByteArray(R"({"title":" "})") << "title";
        QTest::newRow("too low") << QByteArray(R"({"takeoff_altitude_m":0.5})") << "takeoff_altitude_m";
        QTest::newRow("text altitude") << QByteArray(R"({"takeoff_altitude_m":"20"})") << "must be a number";
        QTest::newRow("too fast") << QByteArray(R"({"speed_m_s":80})") << "speed_m_s";
        QTest::newRow("finish") << QByteArray(R"({"finish":"loop"})") << "finish";
        QTest::newRow("no waypoints") << QByteArray(R"({"waypoints":[]})") << "waypoints";
        QTest::newRow("latitude") << QByteArray(R"({"waypoints":[{"latitude":141,"longitude":44,"altitude_m":20}]})") << "waypoint 1: latitude";
        QTest::newRow("no altitude") << QByteArray(R"({"waypoints":[{"latitude":41.715,"longitude":44.827}]})") << "altitude_m";
        QTest::newRow("too high") << QByteArray(R"({"waypoints":[{"latitude":41.715,"longitude":44.827,"altitude_m":900}]})") << "altitude_m";
        QTest::newRow("swapped") << QByteArray(R"({"waypoints":[{"latitude":44.827,"longitude":41.715,"altitude_m":20}]})") << "check latitude";
        QTest::newRow("hold") << QByteArray(R"({"waypoints":[{"latitude":41.715,"longitude":44.827,"altitude_m":20,"hold_s":-1}]})") << "hold_s";
    }
    void refused()
    {
        QFETCH(QByteArray, change);
        QFETCH(QString, problem);
        QJsonObject mission = _mission();
        const QJsonObject changes = QJsonDocument::fromJson(change).object();
        QVERIFY(!changes.isEmpty());
        for (auto it = changes.begin(); it != changes.end(); ++it) {
            mission.insert(it.key(), it.value());
        }
        MissionDraft draft;
        const QString answer = draft.parse(mission, _home);
        QVERIFY2(answer.contains(problem), qPrintable(answer));
    }
};

QTEST_APPLESS_MAIN(tst_MissionDraft)
#include "tst_MissionDraft.moc"
