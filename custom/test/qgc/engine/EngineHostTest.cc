#include "EngineParts.h"

#include "EngineHostTest.h"

#include "CustomPlugin.h"
#include "EngineHost.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QSettings>
#include <QtCore/QThread>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include <atomic>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

constexpr int kWaitMsecs = 5000;

/// A link that counts what the engine sends, and is open at once
class Counted final : public dh::Transport
{
public:
    explicit Counted(std::shared_ptr<std::atomic<int>> sent) : _sent(std::move(sent)) {}
    void open(Handler &handler) override { handler.opened(); }
    bool send(std::span<const uint8_t>, Peer) override { ++*_sent; return true; }
    void close() override {}

private:
    std::shared_ptr<std::atomic<int>> _sent;
};

}  // namespace

/// The one of the app itself, which starts here as it does for everybody who has never touched the setting
void EngineHostTest::_offByDefault()
{
    QVERIFY(!QSettings().contains(QLatin1StringView(EngineHost::kSetting)));
    QVERIFY(!EngineHost::switchedOn());
    const auto *const plugin = qobject_cast<CustomPlugin *>(QGCCorePlugin::instance());
    QVERIFY(plugin);
    QVERIFY(plugin->engineHost());
    QCOMPARE(plugin->engineHost()->state(), EngineHost::State::Off);
}

void EngineHostTest::_offDoesNothing()
{
    EngineHost host;
    QVERIFY(!host.post([](EngineParts &) { QFAIL("it is off"); }));
    host.stop();
    QCOMPARE(host.state(), EngineHost::State::Off);
}

void EngineHostTest::_runsAndStops()
{
    EngineHost host;
    QSignalSpy changed(&host, &EngineHost::stateChanged);
    QVERIFY(host.start());
    QCOMPARE(host.state(), EngineHost::State::Running);
    std::atomic<QThread *> thread = nullptr;
    QVERIFY(host.post([&thread](EngineParts &) { thread = QThread::currentThread(); }));
    QTRY_VERIFY_WITH_TIMEOUT(thread, kWaitMsecs);
    QVERIFY(thread != QThread::currentThread());
    host.stop();
    QCOMPARE(host.state(), EngineHost::State::Stopped);
    QVERIFY(host.error().isEmpty());
    QVERIFY(!host.post([](EngineParts &) {}));
    QCOMPARE(changed.count(), 2);
}

void EngineHostTest::_runsOnlyOnce()
{
    EngineHost host;
    QVERIFY(host.start());
    QVERIFY(!host.start());
    host.stop();
    QVERIFY(!host.start());
    QCOMPARE(host.state(), EngineHost::State::Stopped);
}

/// Never in flight: a change waits for the next start of the app
void EngineHostTest::_settingCountsOnlyAtTheStart()
{
    const auto clean = qScopeGuard([]() { QSettings().remove(QLatin1StringView(EngineHost::kSetting)); });
    EngineHost *const ofApp = qobject_cast<CustomPlugin *>(QGCCorePlugin::instance())->engineHost();
    EngineHost running;
    QVERIFY(running.start());

    QSettings().setValue(QLatin1StringView(EngineHost::kSetting), true);
    QVERIFY(EngineHost::switchedOn());
    QTest::qWait(200);
    QCOMPARE(ofApp->state(), EngineHost::State::Off);

    QSettings().setValue(QLatin1StringView(EngineHost::kSetting), false);
    QTest::qWait(200);
    QCOMPARE(running.state(), EngineHost::State::Running);
}

void EngineHostTest::_doesInOrderWhatWasPostedBeforeTheStop()
{
    EngineHost host;
    QVERIFY(host.start());
    std::vector<int> done;
    for (int i = 0; i < 1000; ++i) {
        QVERIFY(host.post([&done, i](EngineParts &) { done.push_back(i); }));
    }
    host.stop();
    QCOMPARE(done.size(), size_t(1000));
    QVERIFY(std::is_sorted(done.begin(), done.end()));
}

/// As it is started it has no link and hears nobody. With one that the test gives it a heartbeat goes out, so the first half
/// means something
void EngineHostTest::_sendsNothing()
{
    EngineHost host;
    QVERIFY(host.start());
    std::atomic<int> links = -1;
    QTest::qWait(1500);                                 // more than one heartbeat
    QVERIFY(host.post([&links](EngineParts &parts) {
        mavlink_message_t message;
        (void) mavlink_msg_heartbeat_pack(255, 190, &message, MAV_TYPE_GCS, MAV_AUTOPILOT_INVALID, 0, 0, MAV_STATE_ACTIVE);
        links = parts.engine.send(message) || !parts.engine.vehicles().empty();
    }));
    QTRY_COMPARE_WITH_TIMEOUT(links.load(), 0, kWaitMsecs);

    const auto sent = std::make_shared<std::atomic<int>>(0);
    QVERIFY(host.post([sent](EngineParts &parts) { (void) parts.engine.addLink(std::make_unique<Counted>(sent)); }));
    QTRY_VERIFY_WITH_TIMEOUT(*sent > 0, kWaitMsecs);
}

/// It stays off and says why. Nobody may go back to the old way because of it
void EngineHostTest::_errorKeepsItOff()
{
    expectLogMessage("DroneHub.EngineHost", QtCriticalMsg, QRegularExpression(QStringLiteral("has failed and stays off: broken on purpose")));
    EngineHost host;
    QSignalSpy changed(&host, &EngineHost::stateChanged);
    QVERIFY(host.start());
    const auto sent = std::make_shared<std::atomic<int>>(0);
    QVERIFY(host.post([sent](EngineParts &parts) { (void) parts.engine.addLink(std::make_unique<Counted>(sent)); }));
    QVERIFY(host.post([](EngineParts &) { throw std::runtime_error("broken on purpose"); }));
    QTRY_COMPARE_WITH_TIMEOUT(host.state(), EngineHost::State::Failed, kWaitMsecs);
    QTRY_COMPARE_WITH_TIMEOUT(changed.count(), 2, kWaitMsecs);
    QCOMPARE(host.error(), QStringLiteral("broken on purpose"));
    verifyExpectedLogMessage();
    QVERIFY(!host.post([](EngineParts &) {}));
    QVERIFY(!host.start());
    const int before = *sent;
    QTest::qWait(1500);                                 // its links are gone, and the heartbeat with them
    QCOMPARE(sent->load(), before);
    host.stop();
    QCOMPARE(host.state(), EngineHost::State::Failed);
}

void EngineHostTest::_startsAndStopsManyTimes()
{
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 200; ++i) {
        EngineHost host;
        QVERIFY(host.start());
        if (i % 2) {
            (void) host.post([](EngineParts &parts) { (void) parts.engine.vehicles(); });
        }
    }
    QVERIFY2(timer.elapsed() < kWaitMsecs, qPrintable(QString::number(timer.elapsed())));
}

UT_REGISTER_TEST(EngineHostTest, TestLabel::Unit)
