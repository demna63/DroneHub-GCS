/****************************************************************************
 * DroneHub GCS — Viewer3D OSM building auto-loader (impl).
 ****************************************************************************/

#include "CustomOsmAutoLoader.h"

#include "QGCLoggingCategory.h"
#include "SettingsManager.h"
#include "Viewer3DSettings.h"
#include "Fact.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QDateTime>
#include <QtCore/QStandardPaths>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QtMath>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

QGC_LOGGING_CATEGORY(OsmAutoLoaderLog, "DroneHub.OsmAutoLoader")

namespace {
constexpr double kRadiusMeters   = 350.0;   // ~700 m box — dense urban areas otherwise
                                            // return thousands of buildings and the
                                            // Viewer3D mesh builder chokes (white scene).
constexpr double kResampleMeters = 200.0;   // don't re-download until we move this far
const QString    kTempPrefix     = QStringLiteral("dronehub-osm-");
/// The main address shares the load between machines that fail now and then; the next ones answer by themselves
const QStringList kServers       = { QStringLiteral("https://overpass-api.de/api/interpreter"),
                                     QStringLiteral("https://lz4.overpass-api.de/api/interpreter"),
                                     QStringLiteral("https://overpass.openstreetmap.fr/api/interpreter") };
constexpr int    kRetryMs        = 60000;   // after all of them failed
constexpr int    kMaxRetries     = 5;
const QString    kPlaceholder    = QStringLiteral("Please select an OSM file");
}

CustomOsmAutoLoader* CustomOsmAutoLoader::instance()
{
    static CustomOsmAutoLoader s_instance;
    return &s_instance;
}

CustomOsmAutoLoader::CustomOsmAutoLoader(QObject* parent)
    : QObject(parent)
{
    _nam = new QNetworkAccessManager(this);
}

CustomOsmAutoLoader::~CustomOsmAutoLoader()
{
    if (_reply) {
        _reply->disconnect(this);
        _reply->abort();
        _reply->deleteLater();
        _reply = nullptr;
    }
}

bool CustomOsmAutoLoader::_shouldAutoLoad(const QGeoCoordinate& center) const
{
    if (_busy || !center.isValid()) {
        return false;
    }

    Viewer3DSettings* settings = SettingsManager::instance()->viewer3DSettings();
    const QString path = settings->osmFilePath()->rawValue().toString();
    const bool ours = path.contains(kTempPrefix);

    // Respect a user-selected, existing file (manual / offline choice).
    if (!path.isEmpty() && path != kPlaceholder && QFileInfo::exists(path) && !ours) {
        return false;
    }

    // Already have this area cached — skip.
    if (_lastCenter.isValid() && _lastCenter.distanceTo(center) < kResampleMeters) {
        return false;
    }
    return true;
}

void CustomOsmAutoLoader::autoLoad(const QGeoCoordinate& center)
{
    if (!_shouldAutoLoad(center)) {
        return;
    }

    const double lat  = center.latitude();
    const double lon  = center.longitude();
    const double dLat = kRadiusMeters / 111320.0;
    const double dLon = kRadiusMeters / (111320.0 * qCos(qDegreesToRadians(lat)));
    const double s = lat - dLat, w = lon - dLon, n = lat + dLat, e = lon + dLon;

    // Overpass QL: all building ways/relations in the bbox, plus their nodes.
    _query = QStringLiteral(
        "[out:xml][timeout:15];("
        "way[\"building\"](%1,%2,%3,%4);"
        "relation[\"building\"](%1,%2,%3,%4);"
        ");(._;>;);out body;")
        .arg(s, 0, 'f', 7).arg(w, 0, 'f', 7).arg(n, 0, 'f', 7).arg(e, 0, 'f', 7);

    _busy = true;
    _pendingCenter = center;
    _server = 0;
    qCDebug(OsmAutoLoaderLog) << "downloading OSM buildings around" << lat << lon;
    _request();
}

void CustomOsmAutoLoader::_request()
{
    QNetworkRequest req{QUrl(kServers[_server])};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
    // Overpass usage policy: identify the client and a contact. Version follows the app ("v1.1.5").
    QString version = QCoreApplication::applicationVersion();
    if (version.startsWith(QLatin1Char('v'))) {
        version.remove(0, 1);
    }
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("DroneHubGCS/%1 (Viewer3D; +https://dronehub.ge)")
                      .arg(version.isEmpty() ? QStringLiteral("unknown") : version));

    req.setTransferTimeout(20000);
    // Qt 6.11.1 logs a warning when a server closes an idle HTTP/2 connection
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    _reply = _nam->post(req, QByteArray("data=") + QUrl::toPercentEncoding(_query));
    connect(_reply, &QNetworkReply::finished, this, &CustomOsmAutoLoader::_onReplyFinished);
}

/// Outlives a restart of the computer, unlike the temporary folder: without the internet the buildings of the last place still show
QString CustomOsmAutoLoader::_directory()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/osm");
}

void CustomOsmAutoLoader::_cleanupTempFiles(const QString& keepFile)
{
    // Versions up to 1.4.1 wrote to the temporary folder
    for (const QString& dir : { _directory(), QStandardPaths::writableLocation(QStandardPaths::TempLocation) }) {
        const QDir osmDir(dir);
        const QStringList files = osmDir.entryList({ kTempPrefix + QStringLiteral("*.osm") }, QDir::Files);
        for (const QString& f : files) {
            const QString fullPath = osmDir.filePath(f);
            if (fullPath != keepFile) {
                QFile::remove(fullPath);
            }
        }
    }
}

void CustomOsmAutoLoader::_onReplyFinished()
{
    QNetworkReply* reply = _reply;
    _reply = nullptr;
    if (!reply) {
        _busy = false;
        return;
    }
    reply->deleteLater();

    const QByteArray data = reply->error() == QNetworkReply::NoError ? reply->readAll() : QByteArray();
    // An overloaded server answers 200 with a remark in place of the buildings
    if (!data.contains("<osm") || data.contains("<remark> runtime error")) {
        qCDebug(OsmAutoLoaderLog).noquote() << "no buildings from" << reply->url().host() << "-"
                             << (reply->error() == QNetworkReply::NoError ? QStringLiteral("runtime error") : reply->errorString());
        if (++_server < kServers.size()) {
            _request();
            return;
        }
        _busy = false;
        qCWarning(OsmAutoLoaderLog) << "no map server answered with buildings";
        if (++_retries > kMaxRetries) {
            return;     // the next place or the next opening of the view asks again
        }
        QTimer::singleShot(kRetryMs, this, [this, center = _pendingCenter]() { autoLoad(center); });
        return;
    }

    _busy = false;
    _retries = 0;
    _lastCenter = _pendingCenter;
    if (!data.contains("<way")) {
        qCDebug(OsmAutoLoaderLog) << "the map has no buildings here";
        return;
    }

    const QString dir = _directory();
    if (!QDir().mkpath(dir)) {
        qCWarning(OsmAutoLoaderLog) << "cannot create" << dir;
        return;
    }
    const QString file = QDir(dir).filePath(
        QStringLiteral("%1%2.osm").arg(kTempPrefix).arg(QDateTime::currentMSecsSinceEpoch()));

    QFile f(file);
    if (!f.open(QIODevice::WriteOnly)) {
        qCWarning(OsmAutoLoaderLog) << "cannot write the OSM file" << file;
        return;
    }
    if (f.write(data) != data.size() || !f.flush()) {
        qCWarning(OsmAutoLoaderLog) << "cannot write the OSM file" << file << f.errorString();
        f.close();
        QFile::remove(file);
        return;
    }
    f.close();

    _currentTempFile = file;

    _cleanupTempFiles(file);

    // Hand off to the stock loader (CityMapGeometry watches this fact).
    SettingsManager::instance()->viewer3DSettings()->osmFilePath()->setRawValue(file);
    qCDebug(OsmAutoLoaderLog) << "OSM buildings loaded for current area ("
            << data.size() << "bytes ) →" << file;
}
