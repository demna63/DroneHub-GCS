#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>

#include "MissionDraft.h"

/// The mission that Claude drafted and the user has not looked at yet.
///
/// A draft does nothing by itself. open() is for the button that the user presses: it puts the draft
/// into Plan View, where the user checks it and uploads it as any other plan. The geofence and the rally
/// points of the open plan stay, otherwise the next upload would erase them on the vehicle.
class PlanDraft : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString reason READ reason NOTIFY changed)
    /// "return", "land" or "hold"
    Q_PROPERTY(QString finish READ finish NOTIFY changed)
    Q_PROPERTY(int waypointCount READ waypointCount NOTIFY changed)
    Q_PROPERTY(double distance READ distance NOTIFY changed)    ///< m
    Q_PROPERTY(double farthest READ farthest NOTIFY changed)    ///< m from home
    Q_PROPERTY(double highest READ highest NOTIFY changed)      ///< m above home
    Q_PROPERTY(double speed READ speed NOTIFY changed)          ///< m/s, 0 = the vehicle's own

public:
    explicit PlanDraft(QObject *parent = nullptr) : QObject(parent) {}

    bool available() const { return _state == QLatin1String("waiting for the user"); }
    QString title() const { return _draft.title(); }
    QString reason() const { return _draft.reason(); }
    QString finish() const;
    int waypointCount() const { return _draft.waypointCount(); }
    double distance() const { return _draft.distance(); }
    double farthest() const { return _draft.farthest(); }
    double highest() const { return _draft.highest(); }
    double speed() const { return _draft.speed(); }
    /// For Claude: what became of the last draft
    QString state() const { return _state; }

    void set(const MissionDraft &draft);

    /// Saves the draft in the missions folder and loads it into Plan View.
    /// @param planMasterController the one of Plan View
    /// @return a translated line when it did not work, else empty
    Q_INVOKABLE QString open(QObject *planMasterController);
    Q_INVOKABLE void discard();

signals:
    void changed();

private:
    void _setState(const QString &state);

    MissionDraft _draft;
    QString      _state = QStringLiteral("none");
};
