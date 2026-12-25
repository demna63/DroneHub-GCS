#include "SrtmTerrain.h"
#include "SrtmTile.h"

#include "QGCCompression.h"
#include "QGCLoggingCategory.h"
#include "QGCNetworkHelper.h"

#include <QtConcurrent/QtConcurrentRun>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFutureWatcher>
#include <QtCore/QStandardPaths>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

QGC_LOGGING_CATEGORY(SrtmTerrainLog, "DroneHub.SrtmTerrain")

namespace {

constexpr int    kStalledMs     = 20 * 1000;            // no data for that long: give up
constexpr qint64 kRetryAfterMs  = 60 * 1000;
constexpr qint64 kMaxZipBytes   = 30 * 1024 * 1024;     // the files are about 10 MB

/// Writes the archive, takes the .hgt out of it and puts it in place in one step. Runs on a worker thread.
bool unpack(const QByteArray &zip, const QString &square, const QString &path)
{
    const QString zipPath  = path + QStringLiteral(".zip");
    const QString partPath = path + QStringLiteral(".part");
    bool ok = QDir().mkpath(QFileInfo(path).absolutePath());
    if (ok) {
        QFile zipFile(zipPath);
        ok = zipFile.open(QIODevice::WriteOnly) && (zipFile.write(zip) == zip.size());
        zipFile.close();
        ok = ok && (zipFile.error() == QFileDevice::NoError);
    }
    ok = ok && QGCCompression::extractFile(zipPath, square + QStringLiteral(".hgt"), partPath)
            && (QFileInfo(partPath).size() == SrtmTile::kFileBytes);
    if (ok) {
        (void) QFile::remove(path);
        ok = QFile::rename(partPath, path);
    }
    (void) QFile::remove(partPath);
    (void) QFile::remove(zipPath);
    return ok;
}

} // namespace

SrtmTerrain::SrtmTerrain(QObject *parent)
    : QObject(parent)
    , _network(new QNetworkAccessManager(this))
{
    QGCNetworkHelper::configureProxy(_network);
}

SrtmTerrain::~SrtmTerrain()
{
    if (_reply) {
        _reply->disconnect(this);
        _reply->abort();
    }
}

QString SrtmTerrain::_path(const QString &square)
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
        + QStringLiteral("/DroneHubGCS/terrain/") + square + QStringLiteral(".hgt");
}

bool SrtmTerrain::replaces(int tileX, int tileY) const
{
    return _replaced.contains(SrtmTile::squareName(tileX, tileY));
}

QByteArray SrtmTerrain::tile(int tileX, int tileY)
{
    const QString square = SrtmTile::squareName(tileX, tileY);
    QFile file(_path(square));
    if (square.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        (void) _replaced.remove(square);
        return QByteArray();
    }
    (void) _replaced.insert(square);
    return SrtmTile::cut(file, tileX, tileY);
}

bool SrtmTerrain::fetch(int tileX, int tileY)
{
    const QString square = SrtmTile::squareName(tileX, tileY);
    if (square.isEmpty() || _busy || _missing.contains(square) || QFile::exists(_path(square))) {
        return false;
    }
    const auto failedAt = _failedAt.constFind(square);
    if ((failedAt != _failedAt.cend()) && (QDateTime::currentMSecsSinceEpoch() - *failedAt < kRetryAfterMs)) {
        return false;
    }

    QNetworkRequest request(QUrl(QStringLiteral("https://terrain.ardupilot.org/SRTM1/%1.hgt.zip").arg(square)));
    request.setTransferTimeout(kStalledMs);
    request.setHeader(QNetworkRequest::UserAgentHeader, QGCNetworkHelper::defaultUserAgent());
    _busy = true;
    _reply = _network->get(request);
    qCDebug(SrtmTerrainLog) << "fetching" << request.url();

    (void) connect(_reply, &QNetworkReply::downloadProgress, this, [reply = _reply](qint64 received, qint64 total) {
        if (qMax(received, total) > kMaxZipBytes) {
            reply->abort();
        }
    });
    (void) connect(_reply, &QNetworkReply::finished, this, [this, square]() { _downloaded(square); });
    return true;
}

void SrtmTerrain::_downloaded(const QString &square)
{
    QNetworkReply *const reply = _reply;
    _reply = nullptr;
    reply->deleteLater();

    if (reply->error() != QNetworkReply::NoError) {
        if (reply->error() == QNetworkReply::ContentNotFoundError) {
            (void) _missing.insert(square);
        }
        qCWarning(SrtmTerrainLog) << "no terrain file" << square << reply->errorString();
        _finish(square, false);
        return;
    }

    auto *const watcher = new QFutureWatcher<bool>(this);
    (void) connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, square]() {
        watcher->deleteLater();
        _finish(square, watcher->result());
    });
    watcher->setFuture(QtConcurrent::run(unpack, reply->readAll(), square, _path(square)));
}

void SrtmTerrain::_finish(const QString &square, bool ok)
{
    _busy = false;
    if (ok) {
        (void) _failedAt.remove(square);
        qCDebug(SrtmTerrainLog) << "terrain file ready" << square;
    } else {
        _failedAt.insert(square, QDateTime::currentMSecsSinceEpoch());
    }
    emit fetched(ok);
}
