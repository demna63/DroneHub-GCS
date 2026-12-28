#include "MapTileReplyTest.h"

#include "QGCMapUrlEngine.h"
#include "QGCNetworkHelper.h"
#include "QGeoMapReplyQGC.h"

#include <QtLocation/private/qgeotilespec_p.h>
#include <QtNetwork/QNetworkAccessManager>

#include <memory>

/// The map goes with the QML engine, and the network manager with it. A reply has no parent and lives on, and the answer
/// of the cache ("not here") can wait in the event loop until ~LogManager() runs it once more: the app crashed at exit (#136)
void MapTileReplyTest::_cacheAnswersAfterTheNetworkIsGone()
{
    if (!QGCNetworkHelper::isInternetAvailable()) {
        QSKIP("without a network the reply ends before it needs the network manager");
    }
    ignoreLogMessage("QtLocationPlugin.QGeoTiledMapReplyQGC", QtWarningMsg, QRegularExpression("."));
    const int mapId = UrlFactory::getQtMapIdFromProviderType(QStringLiteral("Bing Road"));
    QVERIFY(mapId != -1);
    auto network = std::make_unique<QNetworkAccessManager>();
    QGeoTiledMapReplyQGC reply(network.get(), QNetworkRequest(QUrl(QStringLiteral("http://127.0.0.1:1/tile"))),
                               QGeoTileSpec(QStringLiteral("QGroundControl"), mapId, 10, 1, 1));
    network.reset();
    QVERIFY(QMetaObject::invokeMethod(&reply, "_cacheError", Qt::DirectConnection,
                                      Q_ARG(QGCMapTask::TaskType, QGCMapTask::TaskType::taskFetchTile),
                                      Q_ARG(QStringView, QStringView())));
    QVERIFY(reply.isFinished());
    QCOMPARE(reply.error(), QGeoTiledMapReply::CommunicationError);
}

UT_REGISTER_TEST(MapTileReplyTest, TestLabel::Unit)
