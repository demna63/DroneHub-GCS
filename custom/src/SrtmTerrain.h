/****************************************************************************
 * DroneHub GCS — terrain heights for places that QGC's own server does not have
 * (Copernicus' public data leaves out Tbilisi, Rustavi, Armenia and Azerbaijan).
 * Source: ArduPilot's SRTM1 files, one per square degree, kept on disk after the first use.
 ****************************************************************************/

#pragma once

#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QSet>
#include <QtCore/QString>

class QNetworkAccessManager;
class QNetworkReply;

/// Used from the main thread only, like TerrainTileManager.
class SrtmTerrain : public QObject
{
    Q_OBJECT

public:
    explicit SrtmTerrain(QObject *parent = nullptr);
    ~SrtmTerrain() override;

    /// The own server failed in this square before and the file is here: no need to ask it for every tile again
    bool replaces(int tileX, int tileY) const;

    /// Tile in the format of TerrainTile, empty when its file is not on disk or has no heights there
    QByteArray tile(int tileX, int tileY);

    /// Starts the download of the file for a tile. False when that is pointless now: the file is on disk already,
    /// the server does not have it, the last try failed a moment ago or another download is running.
    /// True promises one fetched().
    bool fetch(int tileX, int tileY);

signals:
    void fetched(bool ok);

private:
    static QString _path(const QString &square);
    void _downloaded(const QString &square);
    void _finish(const QString &square, bool ok);

    QNetworkAccessManager  *_network = nullptr;
    QNetworkReply          *_reply = nullptr;
    bool                    _busy = false;
    QSet<QString>           _replaced;      ///< squares served from here in this session
    QSet<QString>           _missing;       ///< squares the server does not have (sea)
    QHash<QString, qint64>  _failedAt;      ///< ms since epoch
};
