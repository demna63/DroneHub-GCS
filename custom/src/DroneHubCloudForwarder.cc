#include "DroneHubCloudForwarder.h"
#include "ForwarderUtils.h"

#include "Vehicle.h"
#include "MultiVehicleManager.h"
#include "QmlObjectListModel.h"
#include "FactGroup.h"
#include "Fact.h"
#include "VehicleLinkManager.h"
#include "VehicleGPSFactGroup.h"

#include <QtCore/QDateTime>
#include <QtCore/QTime>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLoggingCategory>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkRequest>
#include <QtNetwork/QNetworkReply>

#include <algorithm>

Q_LOGGING_CATEGORY(DroneHubCloudLog, "DroneHubCloudLog")

namespace {
double factVal(FactGroup* fg, const QString& name, double fallback = 0.0)
{
    if (!fg) {
        return fallback;
    }
    Fact* f = fg->getFact(name);
    return (f && f->rawValue().isValid()) ? f->rawValue().toDouble() : fallback;
}
}

DroneHubCloudForwarder::DroneHubCloudForwarder(QObject* parent)
    : QObject(parent)
{
    _timer.setInterval(1000);
    connect(&_timer, &QTimer::timeout, this, &DroneHubCloudForwarder::_tick);
    _updateIdleStatus();
}

DroneHubCloudForwarder::~DroneHubCloudForwarder()
{
    setEnabled(false);
}

void DroneHubCloudForwarder::setEnabled(bool enabled)
{
    if (_enabled == enabled) {
        return;
    }
    _enabled = enabled;
    if (_enabled) {
        _timer.start(std::max(100, static_cast<int>(1000.0 / std::max(0.1, _rateHz))));
    } else {
        _timer.stop();
        if (_reply) {
            _reply->abort();   // finished() fires synchronously → _reply cleared, deleteLater
        }
    }
    _uploadResultShown = false;
    _updateIdleStatus();
}

void DroneHubCloudForwarder::_setStatus(const QString& status)
{
    if (status != _status) {
        _status = status;
        emit statusChanged(_status);
    }
}

void DroneHubCloudForwarder::_updateIdleStatus()
{
    if (!_enabled) {
        _setStatus(tr("Off"));
    } else if (_urlRejected || _serverUrl.isEmpty()) {
        _setStatus(tr("Not sending: the server URL must start with https://"));
    } else if (_apiKey.isEmpty()) {
        _setStatus(tr("Not sending: the API token is empty"));
    } else if (!_uploadResultShown) {
        _setStatus(tr("On — waiting for a vehicle position"));
    }
}

void DroneHubCloudForwarder::setServerUrl(const QString& url)
{
    const QString trimmed = url.trimmed();
    _urlRejected = false;
    _uploadResultShown = false;
    if (trimmed.isEmpty()) {
        _serverUrl.clear();
        _updateIdleStatus();
        return;
    }
    const QUrl u = DroneHub::ForwarderUtils::validateHttpsUrl(trimmed);
    if (!u.isValid()) {
        // Never send the bearer token over a non-TLS or malformed endpoint.
        _serverUrl.clear();
        _urlRejected = true;
        qCWarning(DroneHubCloudLog) << "DroneHubCloud: rejected server URL (https:// required):"
                                    << QUrl(trimmed).toDisplayString(QUrl::RemoveUserInfo);
        _updateIdleStatus();
        return;
    }
    _serverUrl = u.toString(QUrl::FullyEncoded);
    _updateIdleStatus();
}

void DroneHubCloudForwarder::setApiKey(const QString& key)
{
    const QString trimmed = key.trimmed();
    if (trimmed != _apiKey) {
        _apiKey = trimmed;
        _uploadResultShown = false;
        _updateIdleStatus();
    }
}

void DroneHubCloudForwarder::setRateHz(double hz)
{
    _rateHz = std::max(0.1, std::min(10.0, hz));
    if (_timer.isActive()) {
        _timer.setInterval(std::max(100, static_cast<int>(1000.0 / _rateHz)));
    }
}

void DroneHubCloudForwarder::_tick()
{
    // No token → do not post at all (the backend rejects anonymous uploads; the status says why).
    if (!_enabled || _serverUrl.isEmpty() || _apiKey.isEmpty() || _reply) {
        return;
    }

    MultiVehicleManager* mvm = MultiVehicleManager::instance();
    if (!mvm) {
        return;
    }

    Vehicle* v = mvm->activeVehicle();
    if (!v || !v->coordinate().isValid()) {
        return;
    }
    if (qFuzzyIsNull(v->coordinate().latitude()) && qFuzzyIsNull(v->coordinate().longitude())) {
        return;
    }

    VehicleLinkManager* lm = v->vehicleLinkManager();
    if (lm && lm->communicationLost()) {
        return;
    }

    const QByteArray payload = _buildPayload(v);
    if (!payload.isEmpty()) {
        _sendPayload(payload);
    }
}

QByteArray DroneHubCloudForwarder::_buildPayload(Vehicle* v) const
{
    QJsonObject root;
    root[QStringLiteral("sysid")] = v->id();
    root[QStringLiteral("timestamp")] = QDateTime::currentMSecsSinceEpoch();
    root[QStringLiteral("flight_mode")] = v->flightMode();
    root[QStringLiteral("armed")] = v->armed();
    root[QStringLiteral("flying")] = v->flying();

    // Battery
    QJsonObject batObj;
    QmlObjectListModel* batts = v->batteries();
    if (batts && batts->count() > 0) {
        if (FactGroup* bg = qobject_cast<FactGroup*>(batts->get(0))) {
            batObj[QStringLiteral("voltage")] = factVal(bg, QStringLiteral("voltage"), 0.0);
            batObj[QStringLiteral("current")] = factVal(bg, QStringLiteral("current"), 0.0);
            batObj[QStringLiteral("percent")] = factVal(bg, QStringLiteral("percentRemaining"), 0.0);
        }
    }
    root[QStringLiteral("battery")] = batObj;

    // Position
    FactGroup* vg = v->vehicleFactGroup();
    QJsonObject gpsObj;
    gpsObj[QStringLiteral("lat")] = v->coordinate().latitude();
    gpsObj[QStringLiteral("lon")] = v->coordinate().longitude();
    gpsObj[QStringLiteral("alt_rel")] = factVal(vg, QStringLiteral("altitudeRelative"), 0.0);
    gpsObj[QStringLiteral("alt_msl")] = factVal(vg, QStringLiteral("altitudeAMSL"), 0.0);

    FactGroup* gpsg = v->gpsFactGroup();
    if (gpsg) {
        gpsObj[QStringLiteral("hdop")] = factVal(gpsg, QStringLiteral("hdop"), 0.0);
        gpsObj[QStringLiteral("satellites")] = static_cast<int>(factVal(gpsg, QStringLiteral("count"), 0.0));
        gpsObj[QStringLiteral("fix_type")] = static_cast<int>(factVal(gpsg, QStringLiteral("lock"), 0.0));
    }
    root[QStringLiteral("gps")] = gpsObj;

    // Motion
    QJsonObject motionObj;
    motionObj[QStringLiteral("ground_speed")] = factVal(vg, QStringLiteral("groundSpeed"), 0.0);
    motionObj[QStringLiteral("air_speed")] = factVal(vg, QStringLiteral("airSpeed"), 0.0);
    motionObj[QStringLiteral("climb_rate")] = factVal(vg, QStringLiteral("climbRate"), 0.0);
    motionObj[QStringLiteral("heading")] = factVal(vg, QStringLiteral("heading"), 0.0);
    root[QStringLiteral("motion")] = motionObj;

    // Link quality
    QJsonObject linkObj;
    FactGroup* radio = v->radioStatusFactGroup();
    if (radio) {
        Fact* lrssi = radio->getFact(QStringLiteral("lrssi"));
        if (lrssi && lrssi->rawValue().isValid()) {
            linkObj[QStringLiteral("telemetry_rssi_dbm")] = lrssi->rawValue().toInt();
        }
    }
    if (vg) {
        Fact* rc = vg->getFact(QStringLiteral("rcRSSI"));
        if (rc && rc->rawValue().isValid()) {
            const int rcPct = rc->rawValue().toInt();
            if (rcPct >= 0 && rcPct <= 100) {
                linkObj[QStringLiteral("rc_rssi_pct")] = rcPct;
            }
        }
    }
    root[QStringLiteral("link")] = linkObj;

    const QJsonDocument doc(root);
    return doc.toJson(QJsonDocument::Compact);
}

void DroneHubCloudForwarder::_sendPayload(const QByteArray& payload)
{
    const QUrl url(_serverUrl);
    if (!url.isValid() || url.scheme() != QLatin1String("https")) {
        return;
    }

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("User-Agent", "DroneHub-GCS/1.1");
    if (!_apiKey.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + _apiKey.toUtf8());
    }

    request.setTransferTimeout(kTransferTimeoutMs);
    // Redirects only to https (never downgrade and leak the token).
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    QNetworkReply* reply = _nam.post(request, payload);
    _reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (_reply == reply) {
            _reply.clear();
        }
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QNetworkReply::NetworkError err = reply->error();
        if (!_enabled) {
            // Aborted by setEnabled(false): the "Off" status already stands.
            reply->deleteLater();
            return;
        }
        _uploadResultShown = true;
        const QString time = QTime::currentTime().toString(QStringLiteral("HH:mm:ss"));
        if (err == QNetworkReply::NoError) {
            _setStatus(tr("Last upload OK at %1 (HTTP %2)").arg(time).arg(http));
        } else if (http == 401 || http == 403) {
            _setStatus(tr("Server rejected the API token (HTTP %1) at %2").arg(http).arg(time));
        } else if (http > 0) {
            _setStatus(tr("Upload failed: HTTP %1 at %2").arg(http).arg(time));
        } else if (err == QNetworkReply::OperationCanceledError) {
            _setStatus(tr("Upload timed out at %1").arg(time));
        } else {
            // errorString() names the host / TLS problem; it never contains request headers.
            _setStatus(tr("Server unreachable at %1: %2").arg(time, reply->errorString()));
        }
        if (err != QNetworkReply::NoError) {  // includes transfer timeout (OperationCanceledError)
            qCDebug(DroneHubCloudLog) << "DroneHubCloud upload failed:" << http << reply->errorString();
        }
        reply->deleteLater();
    });
}
