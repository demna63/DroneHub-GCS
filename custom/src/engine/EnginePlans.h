#pragma once

#include <QtCore/QObject>
#include <QtCore/QString>

#include <memory>

#include "PlanTransfer.h"

class EngineHost;

/// The plans of the vehicles, read by the engine (dh::Missions) and given to the plan managers of the app. While it exists they send nothing
/// themselves. When the engine has failed every transfer ends with an error: nobody goes back to the old way.
///
/// It asks the engine for nothing by itself: the engine says when something has changed (dh::Missions::onChange).
///
/// An upload touches only the part that it is for. While one is broken off, or while a vehicle does not answer, Vehicle::planWarning says
/// so. What could not be read is not erased, neither by an empty upload.
class EnginePlans : public QObject, public PlanTransfer
{
    Q_OBJECT

public:
    /// The host has to run already, and no vehicle may be there yet. From now on this is PlanTransfer::instance()
    explicit EnginePlans(EngineHost *host, QObject *parent = nullptr);
    ~EnginePlans() override;

    void load(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, Reply reply) override;
    void write(int vehicleId, MAV_MISSION_TYPE part, const QList<MissionItem *> &items, QObject *receiver, Reply reply) override;
    void clear(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, Reply reply) override;
    void count(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, std::function<void(const Counted &)> counted) override;
    void watch(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, std::function<bool(Items)> changed) override;

    /// The question whether to fly is shown: the engine reads the plan of an ArduPilot now, so that arming need not wait for it (#137).
    /// What is asked for with load() meanwhile comes from the same reading. Nothing is shown when that cannot be done: then the
    /// check before arming reads, as without this
    void readBeforeArm(int vehicleId);

    /// For the user. `reason`: dh::Missions::Cause::Reason; `item` as the user counts, 0 is the home position, below that there is none;
    /// `result`: MAV_MISSION_RESULT, or below 0. Empty when there is no such reason
    static QString causeText(int reason, int item = -1, int result = -1);

    /// The name of a part (MAV_MISSION_TYPE), for the user
    static QString partName(int part);

private:
    struct Private;
    struct Mailbox;

    int _request(int vehicleId, MAV_MISSION_TYPE part, QObject *receiver, Reply reply);
    void _end(int number, const QString &error, Items items);
    void _endLater(int number, const QString &error);
    void _hostChanged();
    void _offerChanges();
    void _counted(int number, const Counted &told);

    std::unique_ptr<Private> _d;
};
