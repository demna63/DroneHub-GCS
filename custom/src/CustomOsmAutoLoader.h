/****************************************************************************
 * DroneHub GCS — Viewer3D OSM building auto-loader.
 *
 * Hybrid building-data source for the 3D view:
 *   • Online  → auto-download OSM buildings around the vehicle GPS ref from the
 *               Overpass API, drop them in a temp .osm, and point
 *               viewer3DSettings.osmFilePath at it so the stock CityMapGeometry
 *               loader renders them for the current area (no parser changes).
 *   • Offline / manual → if the user has selected their own .osm file, we leave it
 *               untouched; if a download fails, the manual "select OSM file" flow
 *               (Settings ▸ 3D View) still works.
 *
 * Called by Viewer3DManager (custom patch) only while the 3D view is open: the request
 * tells the server where the vehicle is. Singleton so the QNetworkAccessManager and area-cache survive view reopens.
 ****************************************************************************/

#pragma once

#include <QtCore/QObject>
#include <QtPositioning/QGeoCoordinate>

class QNetworkAccessManager;
class QNetworkReply;

class CustomOsmAutoLoader : public QObject
{
    Q_OBJECT

public:
    static CustomOsmAutoLoader* instance();
    ~CustomOsmAutoLoader() override;

    /// Auto-download OSM buildings around `center` if appropriate (online, no manual
    /// file chosen, not already downloading, area moved since the last fetch). No-op
    /// otherwise — safe to call on every GPS-ref change.
    void autoLoad(const QGeoCoordinate& center);

private slots:
    void _onReplyFinished();

private:
    explicit CustomOsmAutoLoader(QObject* parent = nullptr);
    bool _shouldAutoLoad(const QGeoCoordinate& center) const;
    void _request();                                ///< Asks the current server for _query
    static QString _directory();                    ///< Where the downloaded buildings are kept
    void _cleanupTempFiles(const QString& keepFile);

    QNetworkAccessManager* _nam    = nullptr;
    QNetworkReply*         _reply  = nullptr;
    bool                   _busy   = false;
    int                    _server = 0;
    int                    _retries = 0;
    QString                _query;
    QGeoCoordinate         _pendingCenter;
    QGeoCoordinate         _lastCenter;
    QString                _currentTempFile;
};
