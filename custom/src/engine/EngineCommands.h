#pragma once

#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QStringList>

#include <functional>
#include <memory>
#include <string>
#include <vector>

struct EngineParts;
class EngineHost;
class Vehicle;

/// The orders of the app to arm, to disarm and to change the mode, given by the engine (dh::Commands). While the engine was switched
/// on at the start nobody else sends them, also not after an error of the engine: QGC asks here first
/// (custom/patches/Vehicle-orders-through-the-engine.patch). Only the emergency stop goes the way of QGC, always.
///
/// The engine arms when the parameters and the plan in the vehicle are the ones that are known. What has changed is shown to the user
/// (EngineArmCard.qml), and only confirm() arms then.
///
/// Main thread only. It has to live longer than the thread of the EngineHost
class EngineCommands : public QObject
{
    Q_OBJECT
    /// Of one vehicle, the first that waits. 0: none
    Q_PROPERTY(int          vehicleId   READ vehicleId      NOTIFY changed)
    Q_PROPERTY(int          number      READ number         NOTIFY changed)     ///< of the question: confirm(), confirmGone()
    Q_PROPERTY(bool         checking    READ checking       NOTIFY changed)     ///< the vehicle is being asked; else the user is
    Q_PROPERTY(QString      title       READ title          NOTIFY changed)
    Q_PROPERTY(int          parametersRead  READ parametersRead     NOTIFY changed)     ///< while `checking`
    Q_PROPERTY(int          parametersCount READ parametersCount    NOTIFY changed)     ///< 0: they are not being read, or it is not known
    Q_PROPERTY(QStringList  toConfirm   READ toConfirm      NOTIFY changed)     ///< "RTL_ALT: 30 -> 10"
    Q_PROPERTY(QStringList  gone        READ gone           NOTIFY changed)     ///< "geofence": uploaded from here, and not in the vehicle any more
    /// Without its mission there is nothing to start, whatever the user says: no confirmGone()
    Q_PROPERTY(bool         missionGone READ missionGone    NOTIFY changed)

public:
    explicit EngineCommands(EngineHost &host, QObject *parent = nullptr);
    ~EngineCommands() override;

    /// The engine was switched on at the start: QGC sends none of these orders itself
    bool gives() const;

    // True: it is taken over, or refused with a text for the user. False: QGC sends it
    bool orderCommand(Vehicle *vehicle, int command, float param1, float param2, float param3);     ///< MAV_CMD
    bool orderMode(Vehicle *vehicle, uint32_t customMode);
    bool orderHold(Vehicle *vehicle);
    bool orderTakeoff(Vehicle *vehicle, double height);         ///< m above where it stands
    bool orderMission(Vehicle *vehicle);

    /// dh::Commands::Reason. Empty: there is no text for it
    static QString causeText(int reason);

    int vehicleId() const;
    int number() const;
    bool checking() const;
    QString title() const;
    int parametersRead() const;
    int parametersCount() const;
    QStringList toConfirm() const;
    QStringList gone() const;
    bool missionGone() const;

    /// The user agrees to toConfirm(), to all of it and to nothing else. `number`: of the question that he has seen. When another one is
    /// shown by now, perhaps of another vehicle, nothing happens
    Q_INVOKABLE void confirm(int number);
    /// The user says that it is right that gone() is not in the vehicle. Then it is checked again, and armed if nothing else is wrong
    Q_INVOKABLE void confirmGone(int number);
    /// Nothing is armed
    Q_INVOKABLE void cancel();

signals:
    void changed();

private:
    enum class What { Arm, TakeOff, Mission };
    struct OnEngine;
    struct Result;
    struct Request
    {
        int vehicleId = 0;
        QPointer<Vehicle> vehicle;
        What what = What::Arm;
        double height = 0;
        int number = 0;
        bool checking = true;
        int parametersRead = 0;
        int parametersCount = 0;
        std::vector<std::string> toConfirm;     ///< as they came: the engine compares them letter by letter
        std::vector<int> gone;                  ///< MAV_MISSION_TYPE
    };

    void _hostChanged();
    void _watch(Vehicle *vehicle);
    void _removed(Vehicle *vehicle);
    void _begin(Vehicle *vehicle, What what, double height, std::vector<std::string> agreed);
    void _reads(int vehicleId, int number, int read, int count);
    void _armEnded(int vehicleId, int number, Result result);
    void _disarm(Vehicle *vehicle);
    void _newer(int vehicleId, const char *why);
    void _drop(int vehicleId);
    /// `late`: here, when the engine has come to it too late and has done nothing. False: it does not run or does not answer, and the user has been told
    bool _post(std::function<void(EngineParts &)> work, std::function<void(const Result &)> late);
    void _answersChanged();
    void _said(Vehicle *vehicle, int command, const Result &result);
    const Request *_shown() const;
    void _changes();                            ///< _requests has changed

    EngineHost &_host;
    std::weak_ptr<OnEngine> _onEngine;          ///< what of it is on the thread of the engine, and only for there
    QHash<int, Request> _requests;              ///< by the id of the vehicle
    int _numbers = 0;
    int _asks = 0;                              ///< the vehicle whose question is shown. It stays until that one is answered
};
