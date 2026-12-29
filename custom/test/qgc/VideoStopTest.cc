#include "VideoStopTest.h"

#include "QtMultimediaReceiver.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QThreadPool>
#include <QtMultimedia/QMediaPlayer>
#include <QtNetwork/QUdpSocket>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

namespace {

/// Qt opens a stream in the global thread pool, and the end of the app waits for that pool (~QCoreApplication). An open
/// UDP port that nobody sends to takes about 20 s, far more than this
constexpr int kEndsMsecs = 5000;

/// Nobody sends to this port
QString silentStream()
{
    QUdpSocket socket;
    return socket.bind(QHostAddress::LocalHost, 0) ? QStringLiteral("udp://127.0.0.1:%1").arg(socket.localPort()) : QString();
}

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
    const QString uri = silentStream();
    QVERIFY(!uri.isEmpty());
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kEndsMsecs));

    QtMultimediaReceiver receiver;
    QSignalSpy stopped(&receiver, &VideoReceiver::onStopComplete);
    receiver.setUri(uri);
    receiver.start(3);
    QVERIFY(opens(receiver));

    receiver.stop();
    QCOMPARE(stopped.count(), 1);
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kEndsMsecs));
}

/// VideoManager starts a receiver again after each stop
void VideoStopTest::_opensAgainAfterStop()
{
    const QString uri = silentStream();
    QVERIFY(!uri.isEmpty());

    QtMultimediaReceiver receiver;
    receiver.setUri(uri);
    receiver.start(3);
    QVERIFY(opens(receiver));
    receiver.stop();
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kEndsMsecs));

    receiver.start(3);
    QVERIFY(opens(receiver));
    receiver.stop();
}

void VideoStopTest::_stopWithoutStart()
{
    QtMultimediaReceiver receiver;
    QSignalSpy stopped(&receiver, &VideoReceiver::onStopComplete);
    receiver.stop();
    QCOMPARE(stopped.count(), 1);
    QCOMPARE(stopped.first().first().value<VideoReceiver::STATUS>(), VideoReceiver::STATUS_INVALID_STATE);
}

UT_REGISTER_TEST(VideoStopTest, TestLabel::Unit)
