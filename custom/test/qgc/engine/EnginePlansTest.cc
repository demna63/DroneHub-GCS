#include "EnginePlansWorld.h"

#include "EnginePlansTest.h"

EnginePlansFixture::EnginePlansFixture(QObject *parent) : VehicleTestManualConnect(parent) {}
EnginePlansFixture::~EnginePlansFixture() = default;

void EnginePlansFixture::init()
{
    VehicleTestManualConnect::init();
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
    ignoreLogMessage("DroneHub.EnginePlans", QtWarningMsg, QRegularExpression("^\"?not (read|uploaded):"));
    // What the pilot reads. The cases look at the same texts in PlanManager::error
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("transfer failed"));
}

void EnginePlansFixture::cleanup()
{
    if (_bridge) {
        _bridge->detach();
    }
    VehicleTestManualConnect::cleanup();
    _plans.reset();
    _host.reset();
    _bridge.reset();
    QVERIFY(!PlanTransfer::instance());
}

void EnginePlansFixture::_startEngine()
{
    _host = std::make_unique<EngineHost>();
    QVERIFY(_host->start());
    _plans = std::make_unique<EnginePlans>(_host.get());
    QCOMPARE(PlanTransfer::instance(), static_cast<PlanTransfer *>(_plans.get()));
    _bridge = std::make_unique<MockBridge>();
    _bridge->addTo(*_host);
}

void EnginePlansFixture::_connect(MAV_AUTOPILOT autopilot)
{
    if (!_bridge) {
        _bridge = std::make_unique<MockBridge>();       // only counts
    }
    // As _connectMockLink(), but the link of the engine is there at once: it has to hear the vehicle before its plan is read
    QSignalSpy vehicle(MultiVehicleManager::instance(), &MultiVehicleManager::activeVehicleChanged);
    _mockLink = autopilot == MAV_AUTOPILOT_PX4 ? MockLink::startPX4MockLink() : MockLink::startAPMArduCopterMockLink();
    QVERIFY(_mockLink);
    (void) connect(_mockLink, &QObject::destroyed, this, [this]() { _mockLink = nullptr; });
    _bridge->attach(_mockLink);
    QTRY_VERIFY_WITH_TIMEOUT(!vehicle.isEmpty(), kWaitMsecs);
    _vehicle = MultiVehicleManager::instance()->activeVehicle();
    QVERIFY(_vehicle);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->initialPlanRequestComplete(), 4 * kWaitMsecs);
}

void EnginePlansTest::_offKeepsTheOldWay()
{
    QVERIFY(!PlanTransfer::instance());
    _connect(MAV_AUTOPILOT_PX4);
    put(_mockLink, MAV_MISSION_TYPE_MISSION, missionOf(MAV_AUTOPILOT_PX4));
    const int before = _bridge->byApp();
    QVERIFY(before > 0);
    QVERIFY(readWith(_vehicle->missionManager()));
    QCOMPARE(_vehicle->missionManager()->missionItems().count(), missionOf(MAV_AUTOPILOT_PX4).count());
    QVERIFY(_bridge->byApp() > before);
}

void EnginePlansTest::_readsTheSameAsTheOldWay_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::newRow("PX4") << int(MAV_AUTOPILOT_PX4);
    QTest::newRow("ArduPilot") << int(MAV_AUTOPILOT_ARDUPILOTMEGA);
}

/// The items to the last digit, and the signals in their order: once by PlanManager itself, once by the engine
void EnginePlansTest::_readsTheSameAsTheOldWay()
{
    QFETCH(const int, autopilot);
    const auto which = MAV_AUTOPILOT(autopilot);
    struct Read { QStringList items, said, errors; double progress = 0; };
    const auto readAll = [this, which]() {
        QMap<int, Read> all;
        _connect(which);
        if (QTest::currentTestFailed()) {
            return all;
        }
        put(_mockLink, MAV_MISSION_TYPE_MISSION, missionOf(which));
        put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf());
        put(_mockLink, MAV_MISSION_TYPE_RALLY, rallyOf());
        for (const MAV_MISSION_TYPE part : kParts) {
            PlanManager *const manager = managerOf(_vehicle, part);
            const Signals heard(manager);
            (void) readWith(manager);
            all[part] = {textOf(manager->missionItems()), heard.said, heard.errors, heard.last};
        }
        return all;
    };
    const QMap<int, Read> old = readAll();
    QVERIFY(!QTest::currentTestFailed());
    QCOMPARE(old[MAV_MISSION_TYPE_MISSION].items.count(), missionOf(which).count());
    _bridge->detach();
    _disconnectMockLink();
    _bridge.reset();

    _startEngine();
    const QMap<int, Read> now = readAll();
    QVERIFY(!QTest::currentTestFailed());
    for (const MAV_MISSION_TYPE part : kParts) {
        QCOMPARE(now[part].items, old[part].items);
        QCOMPARE(now[part].said, old[part].said);
        QCOMPARE(now[part].errors, QStringList());
        QCOMPARE(now[part].progress, 1.0);
    }
    QVERIFY(_bridge->byEngine() > 0);
    QCOMPARE(_bridge->byApp(), 0);
}

/// A check of the geofence is cancelled by the user, who reads it. The answer to the check comes all the same, before the one to the user
void EnginePlansTest::_anOldAnswerEndsNothing()
{
    /// Keeps what it is asked, and the test answers
    struct Kept final : PlanTransfer
    {
        void load(int, MAV_MISSION_TYPE, QObject *receiver, Reply reply) override
        {
            if (atOnce) {
                (void) QMetaObject::invokeMethod(receiver, [reply]() { reply.ended(QString(), {}); }, Qt::QueuedConnection);
            } else {
                replies.push_back(std::move(reply));
            }
        }
        void write(int, MAV_MISSION_TYPE, const QList<MissionItem *> &, QObject *, Reply) override { }
        void clear(int, MAV_MISSION_TYPE, QObject *, Reply) override { }
        void count(int, MAV_MISSION_TYPE, QObject *, std::function<void(const Counted &)>) override { }
        void watch(int, MAV_MISSION_TYPE, QObject *, std::function<bool(Items)>) override { }
        bool atOnce = true;                             // while the vehicle connects
        std::vector<Reply> replies;
    } transfer;
    const auto circles = [](int count) {
        PlanTransfer::Items items;
        for (int i = 0; i < count; ++i) {
            items.push_back(std::make_unique<MissionItem>(i, MAV_CMD_NAV_FENCE_CIRCLE_INCLUSION, MAV_FRAME_GLOBAL, 10 + i, 0, 0, 0, 42.66, 44.64, 0, true, false));
        }
        return items;
    };
    PlanTransfer::setInstance(&transfer);
    const auto after = qScopeGuard([]() { PlanTransfer::setInstance(nullptr); });
    _connect(MAV_AUTOPILOT_PX4);
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QTRY_VERIFY_WITH_TIMEOUT(!manager->PlanManager::inProgress(), kWaitMsecs);
    transfer.atOnce = false;

    QSignalSpy loaded(manager, &GeoFenceManager::loadComplete);
    QVERIFY(manager->checkVehicle(false));
    manager->loadFromVehicle();
    QCOMPARE(transfer.replies.size(), size_t(2));
    transfer.replies[0].ended(QString(), circles(1));
    QCOMPARE(loaded.count(), 0);
    QVERIFY(manager->inProgress());
    transfer.replies[1].ended(QString(), circles(3));
    QCOMPARE(loaded.count(), 1);
    QCOMPARE(manager->circles().count(), 3);
    transfer.replies[1].ended(QString(), circles(2));    // and not twice
    QCOMPARE(loaded.count(), 1);
    QCOMPARE(manager->circles().count(), 3);
    QCOMPARE(_bridge->byApp(), 0);
}

/// The Fly View takes the mark of the current item from the items that were read
void EnginePlansTest::_currentItemIsMarked()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    put(_mockLink, MAV_MISSION_TYPE_MISSION, missionOf(MAV_AUTOPILOT_ARDUPILOTMEGA));
    MissionManager *const manager = _vehicle->missionManager();
    mavlink_message_t message;
    (void) mavlink_msg_mission_current_pack_chan(uint8_t(_mockLink->vehicleId()), MAV_COMP_ID_AUTOPILOT1, _mockLink->outgoingMavlinkChannel(), &message,
                                                 2, 6, MISSION_STATE_ACTIVE, 1, 0, 0, 0);
    _mockLink->respondWithMavlinkMessage(message);
    QTRY_COMPARE_WITH_TIMEOUT(manager->currentIndex(), 2, kWaitMsecs);
    QVERIFY(readWith(manager));
    QCOMPARE(manager->missionItems().count(), missionOf(MAV_AUTOPILOT_ARDUPILOTMEGA).count());
    for (const MissionItem *const one : manager->missionItems()) {
        QCOMPARE(one->isCurrentItem(), one->sequenceNumber() == 2);
    }
}

/// While the vehicle was away somebody has uploaded another mission. The engine reads it by itself, and the app has it without a question
void EnginePlansTest::_missionChangedInTheVehicle()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    put(_mockLink, MAV_MISSION_TYPE_MISSION, missionOf(MAV_AUTOPILOT_ARDUPILOTMEGA));
    MissionManager *const manager = _vehicle->missionManager();
    QVERIFY(readWith(manager));
    const int before = manager->missionItems().count();

    QSignalSpy available(manager, &MissionManager::newMissionItemsAvailable);
    const Signals heard(manager);
    const auto away = [this](const std::function<void()> &meanwhile) {
        _bridge->breaks(true);
        QTest::qWait(4000);                             // longer than Engine::Config::lostAfter
        meanwhile();
        const int asked = _bridge->byEngine();
        _bridge->breaks(false);
        QTRY_VERIFY_WITH_TIMEOUT(_bridge->byEngine() > asked, kWaitMsecs);
        QTest::qWait(3000);
    };
    away([]() {});
    QCOMPARE(available.count(), 0);                     // the same as before: nobody is disturbed
    away([this]() { put(_mockLink, MAV_MISSION_TYPE_MISSION, missionOf(MAV_AUTOPILOT_ARDUPILOTMEGA, 6)); });
    QCOMPARE(available.count(), 1);
    QCOMPARE(manager->missionItems().count(), before + 3);
    QCOMPARE(heard.said, QStringList({"items"}));       // no transfer of the user, so no progress of one
    QCOMPARE(_bridge->byApp(), 0);
}

/// The geofence that was read stays the one that the vehicle should have. FenceCheck warns because of vehicleChecked
void EnginePlansTest::_geoFenceChangedInTheVehicle()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf(5));
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy loaded(manager, &GeoFenceManager::loadComplete), checked(manager, &GeoFenceManager::vehicleChecked);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, kWaitMsecs);

    _bridge->breaks(true);
    QTest::qWait(4000);
    put(_mockLink, MAV_MISSION_TYPE_FENCE, {});
    checked.clear();
    _bridge->breaks(false);
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), kWaitMsecs);
    QCOMPARE(checked.last().first().toInt(), int(GeoFenceManager::CheckNoneInVehicle));
    QCOMPARE(loaded.count(), 1);
    // And again when it is asked: it has not become the right one
    checked.clear();
    bool begun = false;                                 // FenceCheck may be asking just now
    QTRY_VERIFY_WITH_TIMEOUT(begun || (begun = manager->checkVehicle(false)), kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), kWaitMsecs);
    QCOMPARE(checked.last().first().toInt(), int(GeoFenceManager::CheckNoneInVehicle));
}

void EnginePlansTest::_geoFenceIsOnlyCounted_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::newRow("PX4") << int(MAV_AUTOPILOT_PX4);
    QTest::newRow("ArduPilot") << int(MAV_AUTOPILOT_ARDUPILOTMEGA);
}

/// On the ground FenceCheck asks every 30 s, and ArduPilot does not say when its geofence changes. With the engine that was a reading
/// of the whole geofence each time (#291). One question and its end are enough as long as the number is the one that is known
void EnginePlansTest::_geoFenceIsOnlyCounted()
{
    QFETCH(const int, autopilot);
    _startEngine();
    _connect(MAV_AUTOPILOT(autopilot));
    QVERIFY(!QTest::currentTestFailed());
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf(5));
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy loaded(manager, &GeoFenceManager::loadComplete), checked(manager, &GeoFenceManager::vehicleChecked);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, kWaitMsecs);

    /// @return how many messages of the mission protocol the engine has sent for it
    const auto counts = [&](GeoFenceManager::CheckResult_t expected) {
        QTest::qWait(300);
        checked.clear();
        const int before = _bridge->byEngine();
        bool begun = false;
        [&]() { QTRY_VERIFY_WITH_TIMEOUT(begun || (begun = manager->checkVehicle(true)), kWaitMsecs); }();
        [&]() { QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), kWaitMsecs); }();
        [&]() { QCOMPARE(checked.last().first().toInt(), int(expected)); }();
        QTest::qWait(300);
        return _bridge->byEngine() - before;
    };
    QCOMPARE(counts(GeoFenceManager::CheckSame), 2);                // MISSION_REQUEST_LIST, and MISSION_ACK so that a PX4 is free again
    QVERIFY(!QTest::currentTestFailed());
    QCOMPARE(loaded.count(), 1);

    // Another number: now it is read, once
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf(3));
    const int read = counts(GeoFenceManager::CheckOtherInVehicle);
    QVERIFY(!QTest::currentTestFailed());
    QVERIFY2(read > 2 + 3, qPrintable(QString::number(read)));      // the count, and a reading with its three items
    QCOMPARE(counts(GeoFenceManager::CheckOtherInVehicle), 2);      // it is known that the vehicle has these three
    QVERIFY(!QTest::currentTestFailed());
    QCOMPARE(loaded.count(), 1);                                    // nobody has asked for what the vehicle has: the app keeps its own
    QCOMPARE(_bridge->byApp(), 0);
}

/// Another part than the geofence: then nothing else ends the check in GeoFenceManager, and it must not stay "being checked" for ever
void EnginePlansTest::_aCountGivesWayToAnotherPart()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QVERIFY(!QTest::currentTestFailed());
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf(5));
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy loaded(manager, &GeoFenceManager::loadComplete), checked(manager, &GeoFenceManager::vehicleChecked);
    QSignalSpy mission(_vehicle->missionManager(), &MissionManager::newMissionItemsAvailable);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, kWaitMsecs);
    QTest::qWait(500);
    checked.clear();
    mission.clear();
    QVERIFY(manager->checkVehicle(true));
    _vehicle->missionManager()->loadFromVehicle();                  // at once: the count has not been answered yet
    QTRY_VERIFY_WITH_TIMEOUT(!mission.isEmpty(), kWaitMsecs);
    QTest::qWait(500);
    QVERIFY(checked.isEmpty());                                     // neither good nor failed
    bool begun = false;
    QTRY_VERIFY_WITH_TIMEOUT(begun || (begun = manager->checkVehicle(true)), kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), kWaitMsecs);
    QCOMPARE(checked.last().first().toInt(), int(GeoFenceManager::CheckSame));
}

void EnginePlansTest::_theQuestionReadsThePlanOnce_data()
{
    QTest::addColumn<int>("autopilot");
    QTest::newRow("PX4") << int(MAV_AUTOPILOT_PX4);
    QTest::newRow("ArduPilot") << int(MAV_AUTOPILOT_ARDUPILOTMEGA);
}

/// When the question whether to fly is shown, the whole plan of an ArduPilot is read for it (#137), and FenceCheck asks for the
/// geofence at the same moment. On a slow link the geofence must not be read twice. Of a PX4 only FenceCheck reads
void EnginePlansTest::_theQuestionReadsThePlanOnce()
{
    QFETCH(const int, autopilot);
    _startEngine();
    _connect(MAV_AUTOPILOT(autopilot));
    QVERIFY(!QTest::currentTestFailed());
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf(5));
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy loaded(manager, &GeoFenceManager::loadComplete), checked(manager, &GeoFenceManager::vehicleChecked);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, kWaitMsecs);
    QTest::qWait(500);
    auto *const plans = dynamic_cast<EnginePlans*>(PlanTransfer::instance());
    QVERIFY(plans);

    int before = _bridge->byEngine();
    plans->readBeforeArm(_vehicle->id());
    QTest::qWait(2000);
    const int question = _bridge->byEngine() - before;
    if (autopilot == MAV_AUTOPILOT_PX4) {
        QCOMPARE(question, 0);
    } else {
        QVERIFY2(question >= 3 * 2 + 6, qPrintable(QString::number(question)));     // three parts, and the six items of the geofence
    }

    checked.clear();
    before = _bridge->byEngine();
    plans->readBeforeArm(_vehicle->id());
    QVERIFY(manager->checkVehicle(false));
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), kWaitMsecs);
    QCOMPARE(checked.last().first().toInt(), int(GeoFenceManager::CheckSame));
    QTest::qWait(2000);
    QCOMPARE(_bridge->byEngine() - before, autopilot == MAV_AUTOPILOT_PX4 ? 2 + 6 : question);
    QCOMPARE(_bridge->byApp(), 0);
}

/// The count is not an errand of the user. What they ask for meanwhile goes first, and the check is not left behind as if it were still
/// going on: then no other check would ever begin
void EnginePlansTest::_aCountGivesWayToTheUser()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QVERIFY(!QTest::currentTestFailed());
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf(5));
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy loaded(manager, &GeoFenceManager::loadComplete), checked(manager, &GeoFenceManager::vehicleChecked);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, kWaitMsecs);
    QTest::qWait(300);
    checked.clear();
    bool begun = false;
    QTRY_VERIFY_WITH_TIMEOUT(begun || (begun = manager->checkVehicle(true)), kWaitMsecs);
    manager->loadFromVehicle();                                     // at once: the count has not been answered yet
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 2, kWaitMsecs);
    QCOMPARE(manager->polygons().count() + manager->circles().count() > 0, true);
    for (const QList<QVariant> &one : std::as_const(checked)) {
        QVERIFY(one.first().toInt() != int(GeoFenceManager::CheckFailed));     // giving way is not a failure
    }
    checked.clear();
    begun = false;
    QTRY_VERIFY_WITH_TIMEOUT(begun || (begun = manager->checkVehicle(true)), kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), kWaitMsecs);
    QCOMPARE(checked.last().first().toInt(), int(GeoFenceManager::CheckSame));
    QCOMPARE(_bridge->byApp(), 0);
}

/// Giving way to the user is no failure. That the vehicle does not answer is one: FenceCheck then says, also before arming, that the
/// geofence in the vehicle could not be checked. And the check has ended: the next one begins
void EnginePlansTest::_aCountWithoutAnAnswerIsAFailedCheck()
{
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QVERIFY(!QTest::currentTestFailed());
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf(5));
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy loaded(manager, &GeoFenceManager::loadComplete), checked(manager, &GeoFenceManager::vehicleChecked);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, kWaitMsecs);
    QTest::qWait(300);

    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequestListNoResponse, MAV_MISSION_ERROR);
    checked.clear();
    bool begun = false;
    QTRY_VERIFY_WITH_TIMEOUT(begun || (begun = manager->checkVehicle(true)), kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), 90000);
    QCOMPARE(checked.last().first().toInt(), int(GeoFenceManager::CheckFailed));
    QCOMPARE(loaded.count(), 1);

    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailNone, MAV_MISSION_ERROR);
    checked.clear();
    begun = false;
    QTRY_VERIFY_WITH_TIMEOUT(begun || (begun = manager->checkVehicle(true)), kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), kWaitMsecs);
    QCOMPARE(checked.last().first().toInt(), int(GeoFenceManager::CheckSame));
    QCOMPARE(_bridge->byApp(), 0);
}

/// The engine stops while it counts, and then there is none: each time the check ends at once and as failed. Without that the check
/// would stay "going on", and no other one of the geofence would ever begin, also not the one before arming
void EnginePlansTest::_aCountEndsAsFailedWhenTheEngineStops()
{
    expectLogMessage("DroneHub.EngineHost", QtCriticalMsg, QRegularExpression("has failed and stays off: broken on purpose"));
    _startEngine();
    _connect(MAV_AUTOPILOT_ARDUPILOTMEGA);
    QVERIFY(!QTest::currentTestFailed());
    put(_mockLink, MAV_MISSION_TYPE_FENCE, fenceOf(5));
    GeoFenceManager *const manager = _vehicle->geoFenceManager();
    QSignalSpy loaded(manager, &GeoFenceManager::loadComplete), checked(manager, &GeoFenceManager::vehicleChecked);
    manager->loadFromVehicle();
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, kWaitMsecs);
    QTest::qWait(300);

    _mockLink->setMissionItemFailureMode(MockLinkMissionItemHandler::FailReadRequestListNoResponse, MAV_MISSION_ERROR);
    checked.clear();
    bool begun = false;
    QTRY_VERIFY_WITH_TIMEOUT(begun || (begun = manager->checkVehicle(true)), kWaitMsecs);
    QTest::qWait(500);                  // the question is on its way, and the vehicle does not answer
    QVERIFY(checked.isEmpty());
    QVERIFY(_host->post([](EngineParts &) { throw std::runtime_error("broken on purpose"); }));
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), 5000);         // not the half minute that the vehicle would have had
    verifyExpectedLogMessage();
    QCOMPARE(checked.last().first().toInt(), int(GeoFenceManager::CheckFailed));

    // And with an engine that has stopped: nothing can be asked any more
    checked.clear();
    begun = false;
    QTRY_VERIFY_WITH_TIMEOUT(begun || (begun = manager->checkVehicle(true)), kWaitMsecs);
    QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), 5000);
    QCOMPARE(checked.last().first().toInt(), int(GeoFenceManager::CheckFailed));
    QCOMPARE(loaded.count(), 1);
}

/// The pilot reads them. A reason that the engine gets later has to get its text too
void EnginePlansTest::_everyReasonHasAGeorgianText()
{
    QFile file(QStringLiteral(":/custom/i18n/qgc_ka.ts"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QMap<QString, QString> georgian;
    QXmlStreamReader xml(&file);
    QString context, source;
    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement) {
            continue;
        }
        if (xml.name() == QStringLiteral("name")) {
            context = xml.readElementText();
        } else if (xml.name() == QStringLiteral("source")) {
            source = xml.readElementText();
        } else if (xml.name() == QStringLiteral("translation") && context == QStringLiteral("EnginePlans")) {
            georgian[source] = xml.readElementText();
        }
    }
    const QRegularExpression letter(QStringLiteral("[\u10D0-\u10FF]"));
    using Reason = dh::Missions::Cause::Reason;
    QVERIFY(EnginePlans::causeText(int(Reason::None)).isEmpty());
    QStringList seen;
    for (int reason = 1; reason <= int(Reason::Unverified); ++reason) {
        const QString text = EnginePlans::causeText(reason);
        QVERIFY2(!text.isEmpty(), qPrintable(QStringLiteral("reason %1 has no text").arg(reason)));
        QVERIFY2(!seen.contains(text), qPrintable(text));
        seen << text;
        QVERIFY2(georgian.value(text).contains(letter), qPrintable(text));
    }
    QVERIFY(EnginePlans::causeText(int(Reason::Unverified) + 1).isEmpty());
    for (const QString &text : georgian.keys()) {       // the ones with a place for something else keep it
        QVERIFY2(georgian[text].contains(letter), qPrintable(text));
        for (const QString &place : {QStringLiteral("%1"), QStringLiteral("%2")}) {
            QCOMPARE(georgian[text].contains(place), text.contains(place));
        }
    }
    QCOMPARE(EnginePlans::causeText(int(Reason::Refused), 4, MAV_MISSION_UNSUPPORTED),
             QStringLiteral("The vehicle has refused it: it does not support this command. Item 4"));
    QCOMPARE(EnginePlans::causeText(int(Reason::NoAnswer), 0), QStringLiteral("The vehicle does not answer. Home position"));
}

UT_REGISTER_TEST(EnginePlansTest, TestLabel::Integration, TestLabel::Vehicle)
