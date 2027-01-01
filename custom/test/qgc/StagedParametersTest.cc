#include "StagedParametersTest.h"

#include <cmath>

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtTest/QSignalSpy>

#include "Fact.h"
#include "LinkManager.h"
#include "MockLink.h"
#include "MultiVehicleManager.h"
#include "ParameterManager.h"
#include "StagedParameters.h"
#include "UDPLink.h"
#include "Vehicle.h"

void StagedParametersTest::init()
{
    VehicleTestManualConnect::init();
    // Said by the simulated vehicle or by a change that needs a restart, not by what is tested here
    ignoreLogMessage("ComponentInformation.CompInfoGeneral", QtWarningMsg, QRegularExpression("schema validation"));
    ignoreLogMessage("API.QGCApplication.AppMessage", QtDebugMsg, QRegularExpression("showAppMessage"));
    ignoreLogMessage("default", QtInfoMsg, QRegularExpression("."));
}

void StagedParametersTest::_firmwares()
{
    QTest::addColumn<int>("firmware");
    QTest::newRow("PX4") << static_cast<int>(MAV_AUTOPILOT_PX4);
    QTest::newRow("ArduPilot") << static_cast<int>(MAV_AUTOPILOT_ARDUPILOTMEGA);
}
void StagedParametersTest::_textKeepsTheValue_data() { _firmwares(); }
void StagedParametersTest::_smallestChangeIsNotLost_data() { _firmwares(); }
void StagedParametersTest::_writtenValueIsInTheVehicle_data() { _firmwares(); }

QList<Fact*> StagedParametersTest::_facts() const
{
    ParameterManager *const manager = _vehicle->parameterManager();
    QList<Fact*> facts;
    const QStringList names = manager->parameterNames(ParameterManager::defaultComponentId);
    for (const QString &name : names) {
        Fact *const fact = manager->getParameter(ParameterManager::defaultComponentId, name);
        if (fact && !fact->readOnly() && !fact->typeIsString()) {
            facts.append(fact);
        }
    }
    return facts;
}

bool StagedParametersTest::_sameRaw(const Fact *fact, const QVariant &a, const QVariant &b)
{
    if (fact->type() == FactMetaData::valueTypeFloat) {
        const float x = a.toFloat();
        const float y = b.toFloat();
        return x == y || std::abs(x - y) <= 3e-7f * std::max(std::abs(x), std::abs(y));
    }
    return a.toLongLong() == b.toLongLong();
}

QVariant StagedParametersTest::_neighbour(const Fact *fact)
{
    const double now = fact->rawValue().toDouble();
    const double low = fact->rawMin().toDouble();
    const double high = fact->rawMax().toDouble();
    const QVariantList flags = fact->bitmaskValues();
    if (!flags.isEmpty()) {
        return QVariant::fromValue(fact->rawValue().toLongLong() ^ flags.first().toLongLong());
    }
    const QVariantList choices = fact->enumValues();
    for (const QVariant &choice : choices) {
        if (choice.toDouble() != now) {
            return choice;
        }
    }
    // ArduPilot takes a float within 0.01 % of the default value for the default (AP_Param::save_sync)
    const double step = fact->type() == FactMetaData::valueTypeFloat ? (now == 0 ? 0.001 : std::abs(now) * 1e-3) : 1;
    for (const double candidate : { now + step, now - step }) {
        if (candidate >= low && candidate <= high) {
            return candidate;
        }
    }
    return QVariant();
}

QVariant StagedParametersTest::_readFromVehicle(Fact *fact) const
{
    QSignalSpy spy(fact, &Fact::vehicleUpdated);
    _vehicle->parameterManager()->refreshParameter(fact->componentId(), fact->name());
    return spy.wait(5000) ? fact->rawValue() : QVariant();
}

/// What a field shows, typed back unchanged, is the same parameter
void StagedParametersTest::_textKeepsTheValue()
{
    QFETCH(int, firmware);
    _connectMockLink(static_cast<MAV_AUTOPILOT>(firmware));
    int roundedByMetaData = 0;
    const QList<Fact*> facts = _facts();
    QVERIFY(facts.count() > 100);
    for (Fact *const fact : facts) {
        const QVariant raw = fact->rawValue();
        const QString text = StagedParameters::numberText(fact, fact->cookedValue());
        QVERIFY2(!text.contains(QLatin1Char('e')), qPrintable(fact->name() + QLatin1Char(' ') + text));
        const QVariant back = fact->metaData()->cookedTranslator()(text);
        QVERIFY2(_sameRaw(fact, back, raw), qPrintable(QStringLiteral("%1: %2 shown as %3").arg(fact->name(), raw.toString(), text)));
        if (!_sameRaw(fact, fact->metaData()->cookedTranslator()(fact->cookedValueString()), raw)) {
            ++roundedByMetaData;
        }
    }
    qInfo() << "parameters" << facts.count() << "rounded in the parameter list of QGC" << roundedByMetaData;
}

/// A flag of a large bitmask, one count of a large integer and a small step of a small float are changes
void StagedParametersTest::_smallestChangeIsNotLost()
{
    QFETCH(int, firmware);
    _connectMockLink(static_cast<MAV_AUTOPILOT>(firmware));
    StagedParameters staged;
    staged.init();
    int tried = 0;
    for (Fact *const fact : _facts()) {
        const QVariant wanted = _neighbour(fact);
        if (!wanted.isValid()) {
            continue;
        }
        const QString error = staged.set(fact, fact->metaData()->rawTranslator()(wanted));
        if (!error.isEmpty()) {
            continue;   // the present value is itself out of range
        }
        ++tried;
        QVERIFY2(staged.contains(fact), qPrintable(QStringLiteral("%1: %2 -> %3 was dropped").arg(fact->name(), fact->rawValue().toString(), wanted.toString())));
        QVERIFY2(_sameRaw(fact, staged.rawValue(fact), wanted), qPrintable(QStringLiteral("%1: wanted %2, would send %3").arg(fact->name(), wanted.toString(), staged.rawValue(fact).toString())));
        // Back to the value of the vehicle: no change is left
        QVERIFY(staged.set(fact, fact->cookedValue()).isEmpty());
        QVERIFY2(!staged.contains(fact), qPrintable(fact->name()));
    }
    qInfo() << "changes tried" << tried;
    QVERIFY(tried > 100);

    // The same with a large value of every integer
    for (Fact *const fact : _facts()) {
        const qlonglong high = static_cast<qlonglong>(std::min(fact->rawMax().toDouble(), 2.0e9));
        if (fact->type() == FactMetaData::valueTypeFloat || high < 300000 || !fact->enumValues().isEmpty()) {
            continue;
        }
        QVERIFY(staged.set(fact, high - 1).isEmpty());
        QCOMPARE(staged.rawValue(fact).toLongLong(), high - 1);
        QVERIFY(staged.set(fact, high - 2).isEmpty());
        QCOMPARE(staged.rawValue(fact).toLongLong(), high - 2);
        QCOMPARE(StagedParameters::numberText(fact, high - 1), QString::number(high - 1));
        staged.discard(fact);
    }
}

/// The whole way: list, write, confirmation, and an independent read of the vehicle
void StagedParametersTest::_writtenValueIsInTheVehicle()
{
    QFETCH(int, firmware);
    _connectMockLink(static_cast<MAV_AUTOPILOT>(firmware));
    StagedParameters staged;
    staged.init();
    QHash<Fact*, QVariant> wanted;
    const QList<Fact*> facts = _facts();
    // Every type of parameter; a stride keeps the run short
    for (qsizetype i = 0; i < facts.count(); i += 3) {
        if (facts.at(i)->name().startsWith(QLatin1String("MAV"))) {
            continue;   // stream rates: the app itself sets them at connection
        }
        if (firmware == MAV_AUTOPILOT_ARDUPILOTMEGA && facts.at(i)->type() != FactMetaData::valueTypeFloat) {
            continue;   // MockLink reads the integers of ArduPilot the PX4 way; _realAutopilot covers them
        }
        const QVariant value = _neighbour(facts.at(i));
        if (value.isValid() && staged.set(facts.at(i), facts.at(i)->metaData()->rawTranslator()(value)).isEmpty() && staged.contains(facts.at(i))) {
            wanted.insert(facts.at(i), value);
        }
    }
    QVERIFY(wanted.count() > 20);
    QCOMPARE(staged.count(), static_cast<int>(wanted.count()));
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 60000);
    QVERIFY2(!staged.failed(), qPrintable(staged.message()));
    QCOMPARE(staged.count(), 0);
    for (auto it = wanted.cbegin(); it != wanted.cend(); ++it) {
        const QVariant now = _readFromVehicle(it.key());
        QVERIFY2(now.isValid() && _sameRaw(it.key(), now, it.value()),
                 qPrintable(QStringLiteral("%1: wanted %2, the vehicle has %3").arg(it.key()->name(), it.value().toString(), now.toString())));
    }
    qInfo() << "written and read back" << wanted.count();
}

void StagedParametersTest::_lostAckIsRepeated()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    ignoreLogMessage("Utilities.QGCStateMachine", QtWarningMsg, QRegularExpression("Timeout"));
    StagedParameters staged;
    staged.init();
    Fact *const fact = _facts().first();
    const QVariant wanted = _neighbour(fact);
    QVERIFY(staged.set(fact, fact->metaData()->rawTranslator()(wanted)).isEmpty());
    _mockLink->setParamSetFailureMode(MockLink::FailParamSetFirstAttemptNoAck);
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 20000);
    QVERIFY(!staged.failed());
    QCOMPARE(staged.count(), 0);
}

/// The first change without an answer stops the run: the rest stays in the list and is not sent
void StagedParametersTest::_noAckStopsTheRun()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    ignoreLogMessage("Utilities.QGCStateMachine", QtWarningMsg, QRegularExpression("Timeout"));
    StagedParameters staged;
    staged.init();
    const QList<Fact*> facts = _facts();
    QList<Fact*> used;
    QVariant second;
    for (Fact *const fact : facts) {
        const QVariant value = _neighbour(fact);
        if (used.count() < 2 && value.isValid() && staged.set(fact, fact->metaData()->rawTranslator()(value)).isEmpty() && staged.contains(fact)) {
            used.append(fact);
            second = fact->rawValue();
        }
    }
    _mockLink->setParamSetFailureMode(MockLink::FailParamSetNoAck);
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 30000);
    QVERIFY(staged.failed());
    QCOMPARE(staged.count(), 2);
    QVERIFY(!staged.changes().first().toMap().value(QStringLiteral("error")).toString().isEmpty());
    _mockLink->setParamSetFailureMode(MockLink::FailParamSetNone);
    const QVariant now = _readFromVehicle(used.at(1));
    QVERIFY(_sameRaw(used.at(1), now, second));
}

/// A flag that was sent and never confirmed is still a change: the pages compare with vehicleValue(), because the Fact can
/// hold the new value from the moment it is sent
void StagedParametersTest::_unansweredWriteKeepsTheVehicleValue()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    ignoreLogMessage("Utilities.QGCStateMachine", QtWarningMsg, QRegularExpression("Timeout"));
    StagedParameters staged;
    staged.init();
    Fact *fact = nullptr;
    const QList<Fact*> facts = _facts();
    for (Fact *const candidate : facts) {
        if (!candidate->bitmaskValues().isEmpty()) {
            fact = candidate;
            break;
        }
    }
    QVERIFY(fact);
    const qlonglong bit = fact->bitmaskValues().first().toLongLong();
    const qlonglong before = fact->cookedValue().toLongLong();
    const qlonglong wanted = before ^ bit;
    const auto isShownAsChanged = [&staged, fact, bit]() {
        return ((staged.vehicleValue(fact).toLongLong() ^ staged.value(fact).toLongLong()) & bit) != 0;
    };
    QCOMPARE(staged.vehicleValue(fact).toLongLong(), before);
    QVERIFY(!isShownAsChanged());
    QVERIFY(staged.set(fact, wanted).isEmpty());
    QVERIFY(isShownAsChanged());

    _mockLink->setParamSetFailureMode(MockLink::FailParamSetNoAck);
    staged.write();
    QVERIFY(staged.writing());
    QCOMPARE(fact->cookedValue().toLongLong(), wanted);     // what a comparison with the Fact would take for confirmed
    QCOMPARE(staged.vehicleValue(fact).toLongLong(), before);
    QVERIFY(isShownAsChanged());
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 30000);
    QVERIFY(staged.failed());
    QCOMPARE(staged.count(), 1);
    QCOMPARE(staged.vehicleValue(fact).toLongLong(), before);
    QCOMPARE(staged.value(fact).toLongLong(), wanted);
    QVERIFY(isShownAsChanged());

    // Confirmed at last: nothing waits, and the new value is the vehicle's
    _mockLink->setParamSetFailureMode(MockLink::FailParamSetNone);
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 30000);
    QVERIFY2(!staged.failed(), qPrintable(staged.message()));
    QCOMPARE(staged.count(), 0);
    QCOMPARE(staged.vehicleValue(fact).toLongLong(), wanted);
    QVERIFY(!isShownAsChanged());
}

void StagedParametersTest::_rejectionStopsTheRun()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    StagedParameters staged;
    staged.init();
    Fact *const fact = _facts().first();
    const QVariant before = fact->rawValue();
    QVERIFY(staged.set(fact, fact->metaData()->rawTranslator()(_neighbour(fact))).isEmpty());
    _mockLink->setParamSetFailureMode(MockLink::FailParamSetParamError);
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 20000);
    QVERIFY(staged.failed());
    QCOMPARE(staged.count(), 1);
    _mockLink->setParamSetFailureMode(MockLink::FailParamSetNone);
    QTRY_VERIFY_WITH_TIMEOUT(_sameRaw(fact, fact->rawValue(), before), 5000);
}

void StagedParametersTest::_nothingIsWrittenWhileArmed()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    StagedParameters staged;
    staged.init();
    Fact *const fact = _facts().first();
    const QVariant before = fact->rawValue();
    QVERIFY(staged.set(fact, fact->metaData()->rawTranslator()(_neighbour(fact))).isEmpty());
    _vehicle->setArmed(true, false);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed(), 10000);
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 10000);
    QVERIFY(staged.failed());
    QCOMPARE(staged.count(), 1);
    QVERIFY(_sameRaw(fact, _readFromVehicle(fact), before));
    _vehicle->setArmed(false, false);
    QTRY_VERIFY_WITH_TIMEOUT(!_vehicle->armed(), 10000);
}

void StagedParametersTest::_setArmed(bool armed)
{
    _vehicle->setArmed(armed, false);
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->armed() == armed, 10000);
}

Fact *StagedParametersTest::_fact(const QString &name) const
{
    return _vehicle->parameterManager()->getParameter(ParameterManager::defaultComponentId, name);
}

/// PID tuning pages: a gain goes to a flying vehicle, and the first value can always be brought back
void StagedParametersTest::_gainsAreWrittenInFlight()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    StagedParameters staged;
    staged.init();
    Fact *const gain = _fact(QStringLiteral("MC_ROLLRATE_P"));
    QVERIFY(gain);
    const double before = gain->cookedValue().toDouble();
    QVERIFY(before > 0);
    _setArmed(true);
    for (const double factor : {1.9, 2.8}) {    // the second step is again less than double
        QVERIFY(staged.set(gain, before * factor).isEmpty());
        QCOMPARE(staged.flightObstacle(), QString());
        staged.writeInFlight();
        QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 10000);
        QVERIFY2(!staged.failed(), qPrintable(staged.message()));
        QCOMPARE(staged.count(), 0);
        QVERIFY(_sameRaw(gain, _readFromVehicle(gain), before * factor));
    }
    // 2.8 times back to the first value in one step
    QVERIFY(staged.set(gain, before).isEmpty());
    QCOMPARE(staged.flightObstacle(), QString());
    staged.writeInFlight();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 10000);
    QVERIFY(!staged.failed());
    QVERIFY(_sameRaw(gain, _readFromVehicle(gain), before));
    _setArmed(false);
}

/// One change that is no gain, or that Claude suggested, keeps the whole list on the ground
void StagedParametersTest::_otherChangesWaitForTheGround()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    StagedParameters staged;
    staged.init();
    Fact *const gain = _fact(QStringLiteral("MC_ROLLRATE_P"));
    Fact *const mode = _fact(QStringLiteral("MC_AIRMODE"));
    QVERIFY(gain && mode);
    const QVariant gainBefore = gain->rawValue();
    const QVariant modeBefore = mode->rawValue();
    _setArmed(true);
    QVERIFY(staged.set(gain, gain->cookedValue().toDouble() * 1.1).isEmpty());
    QVERIFY(staged.set(mode, mode->rawValue().toInt() == 0 ? 1 : 0).isEmpty());
    QVERIFY(staged.flightObstacle().contains(QStringLiteral("MC_AIRMODE")));
    staged.writeInFlight();
    QVERIFY(!staged.writing());
    QCOMPARE(staged.count(), 2);
    staged.discardAll();
    QVERIFY(staged.suggest(gain, gain->cookedValue().toDouble() * 1.1).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(staged.canWrite(), 5000);
    QVERIFY(!staged.flightObstacle().isEmpty());
    staged.writeInFlight();
    QVERIFY(!staged.writing());
    QVERIFY(_sameRaw(gain, _readFromVehicle(gain), gainBefore));
    QVERIFY(_sameRaw(mode, _readFromVehicle(mode), modeBefore));
    _setArmed(false);
}

/// A slipped digit is not written in flight, but is on the ground
void StagedParametersTest::_largeStepsWaitForTheGround()
{
    _connectMockLink(MAV_AUTOPILOT_PX4);
    StagedParameters staged;
    staged.init();
    Fact *const gain = _fact(QStringLiteral("MC_ROLLRATE_P"));
    QVERIFY(gain);
    const double before = gain->cookedValue().toDouble();
    _setArmed(true);
    for (const double factor : {2.01, 0.49}) {
        QVERIFY(staged.set(gain, before * factor).isEmpty());
        QVERIFY2(!staged.flightObstacle().isEmpty(), qPrintable(QString::number(factor)));
        staged.writeInFlight();
        QVERIFY(!staged.writing());
        QVERIFY(_sameRaw(gain, _readFromVehicle(gain), before));
    }
    QVERIFY(staged.set(gain, before * 2.01).isEmpty());
    _setArmed(false);
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 10000);
    QVERIFY(!staged.failed());
    QVERIFY(_sameRaw(gain, _readFromVehicle(gain), before * 2.01));
}

/// Writes a changed value of nearly every parameter to a simulator through the list and leaves what it
/// wanted in a file. tools/check-params-sitl.py compares it with what the autopilot itself reports.
void StagedParametersTest::_realAutopilot()
{
    const int port = qEnvironmentVariableIntValue("DRONEHUB_TEST_UDP");
    if (port == 0) {
        QSKIP("no simulator");
    }
    auto *const config = new UDPConfiguration(QStringLiteral("sitl"));
    config->setLocalPort(static_cast<quint16>(port));
    SharedLinkConfigurationPtr shared(config);
    QVERIFY(LinkManager::instance()->createConnectedLink(shared));
    QTRY_VERIFY_WITH_TIMEOUT(MultiVehicleManager::instance()->activeVehicle() != nullptr, 30000);
    _vehicle = MultiVehicleManager::instance()->activeVehicle();
    QTRY_VERIFY_WITH_TIMEOUT(_vehicle->parameterManager()->parametersReady(), 120000);

    // Written in the middle of the run, these would change the link, the simulation or the parameter set
    // (RELAYn_FUNCTION 0: ArduPilot hides the other parameters of that relay)
    static const QRegularExpression leave(QStringLiteral("^(SYSID|MAV|SERIAL|SER_|SYS_|SIM|SIH|BRD_|NET_|UAVCAN|CAN_|FORMAT|STAT_|SCHED|LOG_|SDLOG|CAL_|INS_ACC|COMPASS|EK|SENS|IMU|FS_|HIL|COM_ARM|CA_AIRFRAME|FRAME|AHRS|TRIG|NAV_FW|FTP|SCR|OSD|MSP|GPS_|RTPS|UXRCE|TEL_|RC_|BAT.*SOURCE|LND_FLIGHT|LND_TOT|RELAY\\d+_FUNCTION)|(_ENABLE|_EN|_ID|_DEVID|_TYPE|_MONITOR|_COUNT)\\d*$"));
    StagedParameters staged;
    staged.init();
    QJsonObject wanted;
    int rounded = 0;
    for (Fact *const fact : _facts()) {
        const QString text = StagedParameters::numberText(fact, fact->cookedValue());
        QVERIFY2(_sameRaw(fact, fact->metaData()->cookedTranslator()(text), fact->rawValue()), qPrintable(fact->name() + QLatin1Char(' ') + text));
        rounded += !_sameRaw(fact, fact->metaData()->cookedTranslator()(fact->cookedValueString()), fact->rawValue());
        if (leave.match(fact->name()).hasMatch()) {
            continue;
        }
        const QVariant value = _neighbour(fact);
        if (value.isValid() && staged.set(fact, fact->metaData()->rawTranslator()(value)).isEmpty()) {
            QVERIFY2(staged.contains(fact), qPrintable(fact->name()));
            wanted.insert(fact->name(), value.toDouble());
        }
    }
    qInfo() << "parameters" << _facts().count() << "rounded in the parameter list of QGC" << rounded << "to write" << wanted.count();
    QElapsedTimer timer;
    timer.start();
    staged.write();
    QTRY_VERIFY_WITH_TIMEOUT(!staged.writing(), 600000);
    qInfo().noquote() << "result:" << staged.message() << "failed" << staged.failed() << "left" << staged.count() << "seconds" << timer.elapsed() / 1000;
    for (const QVariant &change : staged.changes()) {
        if (!change.toMap().value(QStringLiteral("error")).toString().isEmpty()) {
            qInfo() << "stopped at" << change;
        }
    }
    QFile file(qEnvironmentVariable("DRONEHUB_TEST_OUT", QStringLiteral("/tmp/dh-wanted.json")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(wanted).toJson());
    QVERIFY(!staged.failed());
    LinkManager::instance()->disconnectAll();
    QTRY_VERIFY_WITH_TIMEOUT(MultiVehicleManager::instance()->activeVehicle() == nullptr, 30000);
    _vehicle = nullptr;
}

UT_REGISTER_TEST(StagedParametersTest, TestLabel::Integration, TestLabel::Vehicle, TestLabel::Serial)
