#pragma once

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QString>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>

class Vehicle;

/// dronehub.ge Cloud backend telemetry forwarder service.
/// Periodically posts JSON telemetry over HTTPS/REST with bearer token authentication.
/// Only https:// endpoints are accepted (the bearer token must never travel in clear text);
/// each request has a transfer timeout, at most one request is in flight, and disabling
/// aborts the pending request.
class DroneHubCloudForwarder : public QObject
{
    Q_OBJECT
public:
    explicit DroneHubCloudForwarder(QObject* parent = nullptr);
    ~DroneHubCloudForwarder() override;

    void setEnabled(bool enabled);
    bool enabled() const { return _enabled; }

    void setServerUrl(const QString& url);
    QString serverUrl() const { return _serverUrl; }

    void setApiKey(const QString& key);
    QString apiKey() const { return _apiKey; }

    void setRateHz(double hz);
    double rateHz() const { return _rateHz; }

    /// Human-readable, translated state for Settings → Telemetry (never contains the token).
    QString status() const { return _status; }

signals:
    void statusChanged(const QString& status);

private slots:
    void _tick();

private:
    QByteArray _buildPayload(Vehicle* v) const;
    void _sendPayload(const QByteArray& payload);
    /// Re-derives the idle status (off / bad URL / no token / waiting) — called on every
    /// setting change; upload results overwrite it until the next change.
    void _updateIdleStatus();
    void _setStatus(const QString& status);

    bool                    _enabled = false;
    QString                 _serverUrl = QStringLiteral("https://api.dronehub.ge/v1/telemetry");
    QString                 _apiKey;
    double                  _rateHz = 1.0;
    QTimer                  _timer;
    QNetworkAccessManager   _nam;
    QPointer<QNetworkReply> _reply;     ///< in-flight request (null when idle)
    QString                 _status;
    bool                    _urlRejected = false;  ///< last setServerUrl() input was not https
    bool                    _uploadResultShown = false;

    static constexpr int    kTransferTimeoutMs = 5000;
};
