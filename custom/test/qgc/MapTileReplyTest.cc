#include "MapTileReplyTest.h"

#include "QGCMapUrlEngine.h"
#include "QGCNetworkHelper.h"
#include "QGeoMapReplyQGC.h"

#include <QtCore/QPointer>
#include <QtLocation/private/qgeotilespec_p.h>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtTest/QTest>

#include <memory>

namespace {

/// The system tells a moment after the first question that there is a network
bool online()
{
    return QTest::qWaitFor([]() { return QGCNetworkHelper::isInternetAvailable(); }, 5000);
}

QGeoTileSpec tile(int mapId)
{
    return QGeoTileSpec(QStringLiteral("QGroundControl"), mapId, 10, 1, 1);
}

/// The answer of the cache: the tile is not here
bool notInTheCache(QGeoTiledMapReplyQGC &reply)
{
    return QMetaObject::invokeMethod(&reply, "_cacheError", Qt::DirectConnection,
                                     Q_ARG(QGCMapTask::TaskType, QGCMapTask::TaskType::taskFetchTile),
                                     Q_ARG(QStringView, QStringView()));
}

}  // namespace

/// The map goes with the QML engine, and the network manager with it. A reply has no parent and lives on, and the answer
/// of the cache ("not here") can wait in the event loop until ~LogManager() runs it once more: the app crashed at exit (#136)
void MapTileReplyTest::_cacheAnswersAfterTheNetworkIsGone()
{
    if (!online()) {
        QSKIP("without a network the reply ends before it needs the network manager");
    }
    ignoreLogMessage("QtLocationPlugin.QGeoTiledMapReplyQGC", QtWarningMsg, QRegularExpression("."));
    const int mapId = UrlFactory::getQtMapIdFromProviderType(QStringLiteral("Bing Road"));
    QVERIFY(mapId != -1);
    auto network = std::make_unique<QNetworkAccessManager>();
    QGeoTiledMapReplyQGC reply(network.get(), QNetworkRequest(QUrl(QStringLiteral("http://127.0.0.1:1/tile"))),
                               tile(mapId));
    network.reset();
    QVERIFY(notInTheCache(reply));
    QVERIFY(reply.isFinished());
    QCOMPARE(reply.error(), QGeoTiledMapReply::CommunicationError);
}

/// Here the tile was already asked for when the manager of the QML engine goes. What is left of the request tells that
/// manager when it is finished, and ~LogManager() lets it: again a crash at exit
void MapTileReplyTest::_networkIsGoneWhileTheTileIsOnItsWay()
{
    if (!online()) {
        QSKIP("without a network the reply ends before it needs the network manager");
    }
    ignoreLogMessage("QtLocationPlugin.QGeoTiledMapReplyQGC", QtWarningMsg, QRegularExpression("."));
    const int mapId = UrlFactory::getQtMapIdFromProviderType(QStringLiteral("Bing Road"));
    QVERIFY(mapId != -1);
    auto network = std::make_unique<QNetworkAccessManager>();
    (void) connect(network.get(), &QNetworkAccessManager::finished, this, []() {});     // as in the crash: it has listeners
    QGeoTiledMapReplyQGC reply(network.get(), QNetworkRequest(QUrl(QStringLiteral("http://127.0.0.1:1/tile"))),
                               tile(mapId));
    QVERIFY(notInTheCache(reply));
    const auto requests = network->findChildren<QNetworkReply*>() + reply.findChildren<QNetworkReply*>();
    QCOMPARE(requests.size(), 1);
    const QPointer<QNetworkReply> request = requests.first();
    QVERIFY(!request->isFinished());
    network.reset();
    QVERIFY2(!request, "the request outlives its network manager");
    QCoreApplication::processEvents();                                                  // what ~LogManager() does
}

/// The other way round: a tile that nobody wants any more takes its request with it
void MapTileReplyTest::_tileGoesWhileItIsOnItsWay()
{
    if (!online()) {
        QSKIP("without a network the reply ends before it needs the network manager");
    }
    const int mapId = UrlFactory::getQtMapIdFromProviderType(QStringLiteral("Bing Road"));
    QVERIFY(mapId != -1);
    QNetworkAccessManager network;
    auto reply = std::make_unique<QGeoTiledMapReplyQGC>(&network, QNetworkRequest(QUrl(QStringLiteral("http://127.0.0.1:1/tile"))),
                                                        tile(mapId));
    QVERIFY(notInTheCache(*reply));
    const auto requests = network.findChildren<QNetworkReply*>() + reply->findChildren<QNetworkReply*>();
    QCOMPARE(requests.size(), 1);
    const QPointer<QNetworkReply> request = requests.first();
    reply.reset();
    QVERIFY2(!request, "the request outlives its tile");
}

UT_REGISTER_TEST(MapTileReplyTest, TestLabel::Unit)
