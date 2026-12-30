#include "VideoStopTest.h"

#include "QtMultimediaReceiver.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtCore/QThread>
#include <QtCore/QThreadPool>
#include <QtMultimedia/QMediaPlayer>
#include <QtNetwork/QUdpSocket>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include <atomic>
#include <thread>

namespace {

/// Qt opens a stream in the global thread pool, and the end of the app waits for that pool (~QCoreApplication). An open
/// UDP port that nobody sends to takes about 20 s, far more than this
constexpr int kEndsMsecs = 5000;

/// Nobody sends to this port, and no other program gets it while this is there: the tests open it again and again, and a program
/// that asks for any free port, as the proxy of the SITL scenarios does, could take it between two openings (#233)
class SilentStream
{
public:
    SilentStream()
    {
        // FFmpeg opens the port besides this socket only when both of them say that they share it: here, and `reuse` there
        (void) _socket.bind(QHostAddress::LocalHost, 0, QAbstractSocket::ShareAddress | QAbstractSocket::ReuseAddressHint);
    }

    bool isValid() const { return _socket.state() == QAbstractSocket::BoundState; }
    QString uri() const { return QStringLiteral("udp://127.0.0.1:%1?reuse=1").arg(_socket.localPort()); }

private:
    QUdpSocket _socket;
};

QMediaPlayer *playerOf(const QtMultimediaReceiver &receiver)
{
    return receiver.findChild<QMediaPlayer *>();
}

/// The stream is being opened, and a thread of the pool is at it
bool opens(const QtMultimediaReceiver &receiver)
{
    return QTest::qWaitFor([&receiver]() {
        return (playerOf(receiver)->mediaStatus() == QMediaPlayer::LoadingMedia) &&
               (QThreadPool::globalInstance()->activeThreadCount() > 0);
    }, kEndsMsecs);
}

}  // namespace

void VideoStopTest::init()
{
    UnitTest::init();
    // FFmpeg says so when the opening is cancelled, which is what these tests ask for. Any other message still fails them.
    ignoreLogMessage("qt.multimedia.ffmpeg.mediadataholder", QtWarningMsg,
                     QRegularExpression(QStringLiteral("Immediate exit requested")));
}

/// The app stops the video when its window closes, and does not delete the receiver: what goes on in the pool after that
/// is what the user waits for (#141)
void VideoStopTest::_stopEndsTheOpening()
{
    const SilentStream stream;
    QVERIFY(stream.isValid());
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kEndsMsecs));

    QtMultimediaReceiver receiver;
    QSignalSpy stopped(&receiver, &VideoReceiver::onStopComplete);
    receiver.setUri(stream.uri());
    receiver.start(3);
    QVERIFY(opens(receiver));

    receiver.stop();
    QCOMPARE(stopped.count(), 1);
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kEndsMsecs));
}

/// VideoManager starts a receiver again after each stop
void VideoStopTest::_opensAgainAfterStop()
{
    const SilentStream stream;
    QVERIFY(stream.isValid());

    QtMultimediaReceiver receiver;
    receiver.setUri(stream.uri());
    receiver.start(3);
    QVERIFY(opens(receiver));
    receiver.stop();
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kEndsMsecs));

    receiver.start(3);
    QVERIFY(opens(receiver));
    receiver.stop();
}

/// Now and then a stop did not end at all (#221): FFmpeg waited for its own thread, and that one for a packet. One stop in
/// about 30 on macOS, hence so many here
void VideoStopTest::_stopEndsEveryTime()
{
    constexpr int kStops = 300;
    const SilentStream stream;
    QVERIFY(stream.isValid());

    // A stop that does not end holds this thread for good, and no packet frees it: only the end of the app is left
    std::atomic<int> stopping = 0;  // the number of the stop that is going on, 0 between two
    std::atomic<bool> finished = false;
    std::thread watchdog([&stopping, &finished]() {
        int seen = 0;
        QElapsedTimer since;
        while (!finished) {
            const int now = stopping;
            if ((now == 0) || (now != seen)) {
                seen = now;
                since.start();
            } else if (since.hasExpired(kEndsMsecs)) {
                qFatal("VideoStopTest: stop %d of %d has not ended in %d ms", now, kStops, kEndsMsecs);
            }
            QThread::msleep(10);
        }
    });
    const auto endWatchdog = qScopeGuard([&watchdog, &finished]() {
        finished = true;
        watchdog.join();
    });

    QtMultimediaReceiver receiver;
    receiver.setUri(stream.uri());
    for (int i = 1; i <= kStops; ++i) {
        receiver.start(3);
        QVERIFY(opens(receiver));
        stopping = i;
        receiver.stop();
        QVERIFY(QThreadPool::globalInstance()->waitForDone(kEndsMsecs));
        stopping = 0;
    }
}

void VideoStopTest::_stopWithoutStart()
{
    QtMultimediaReceiver receiver;
    QSignalSpy stopped(&receiver, &VideoReceiver::onStopComplete);
    receiver.stop();
    QCOMPARE(stopped.count(), 1);
    QCOMPARE(stopped.first().first().value<VideoReceiver::STATUS>(), VideoReceiver::STATUS_INVALID_STATE);
}

void VideoStopTest::_onlyUdpOnMacIsOpenedOtherwise_data()
{
    QTest::addColumn<QString>("uri");
    QTest::addColumn<QString>("onMac");
    QTest::newRow("udp") << "udp://0.0.0.0:5600" << "udp://0.0.0.0:5600?fifo_size=0&buffer_size=5390336";
    QTest::newRow("udp with an option") << "udp://0.0.0.0:5600?reuse=1"
                                        << "udp://0.0.0.0:5600?reuse=1&fifo_size=0&buffer_size=5390336";
    QTest::newRow("udp with its own sizes") << "udp://0.0.0.0:5600?fifo_size=9&buffer_size=8"
                                            << "udp://0.0.0.0:5600?fifo_size=9&buffer_size=8";
    QTest::newRow("rtsp") << "rtsp://192.168.1.10:554/live?a=1" << "rtsp://192.168.1.10:554/live?a=1";
    QTest::newRow("tcp") << "tcp://192.168.1.10:5600" << "tcp://192.168.1.10:5600";
    QTest::newRow("http") << "http://192.168.1.10/video" << "http://192.168.1.10/video";
}

/// The thread of FFmpeg that could not be ended is there for UDP alone, and was seen to hang on macOS alone (#221)
void VideoStopTest::_onlyUdpOnMacIsOpenedOtherwise()
{
    QFETCH(QString, uri);
    QFETCH(QString, onMac);
#ifdef Q_OS_MACOS
    QCOMPARE(QtMultimediaReceiver::sourceFor(uri).toString(), onMac);
#else
    QCOMPARE(QtMultimediaReceiver::sourceFor(uri).toString(), uri);
#endif
}

UT_REGISTER_TEST(VideoStopTest, TestLabel::Unit)
