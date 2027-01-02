#pragma once

#include <QtCore/QHash>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QVariantMap>

class EngineHost;
class EngineLink;
class EngineLinks;
class LinkInterface;
class Vehicle;

/// What the engine knows of the links to the vehicles, for the screen and for QGC (VehicleLinkManager): on which of them the autopilot
/// is heard, on which messages go to it, and what stops them. All of it is a state: it is shown until its cause is gone.
///
/// Only bad news is certain. That the vehicle is not deaf does not say that it hears us: it is "seen", and "answers" only while an
/// answer of the last seconds is known. Nothing here ever says that a link is good (docs/E1_LINK_PLAN_ka.md, 5.3).
///
/// Main thread only. Made by EngineLinks, and lives as long
class EngineState : public QObject
{
    Q_OBJECT
    /// By the id of the vehicle: `warning` (empty: none), and `ways`, all links on which something of it was heard, each with
    /// `name`, `main` (messages go there), `heard`, `loss` (% of what it sends there, -1: not known) and `text`
    Q_PROPERTY(QVariantMap  vehicles    READ vehicles   NOTIFY changed)
    /// Of all vehicles, with the number of the vehicle when there are several
    Q_PROPERTY(QStringList  warnings    READ warnings   NOTIFY changed)
    /// The packet rates of ExpressLRS that a link can be set to (ElrsRates). Empty while the engine is switched off: only it obeys them
    Q_PROPERTY(QStringList  elrsRates   READ elrsRates  CONSTANT)

public:
    EngineState(EngineHost &host, EngineLinks &links);
    ~EngineState() override;

    QVariantMap vehicles() const { return _vehicles; }
    QStringList warnings() const { return _warnings; }
    static QStringList elrsRates();

signals:
    void changed();

private:
    struct Way
    {
        int link = 0;                   ///< its number in the engine
        bool heard = false;
        bool answers = false;           ///< in the last seconds
        double loss = -1;
    };
    struct Told
    {
        int id = 0;
        int link = 0;                   ///< on which messages go to it
        bool lost = false;
        bool sameId = false;
        bool twoAddresses = false;
        bool deaf = false;
        bool silent = false;            ///< the engine itself says nothing: then nothing of the above is known
        QList<Way> ways;
    };
    struct OnEngine;

    void _hostChanged();
    void _ask();
    void _told(const QList<Told> &all);
    void _engineIsSilent();
    void _switched(int vehicleId, int link);
    void _wanted(int vehicleId, LinkInterface *link);           ///< The user has chosen it
    QString _warning(const Told &told) const;
    QVariantList _ways(const Told &told, Vehicle &vehicle) const;
    QString _named(int vehicleId, const QString &text) const;

    EngineHost &_host;
    EngineLinks &_links;
    QTimer _timer;
    int _unanswered = 0;                ///< questions since the engine has last told anything
    QVariantMap _vehicles;
    QStringList _warnings;
    QHash<int, QString> _said;          ///< the warning of a vehicle that was read out
};
