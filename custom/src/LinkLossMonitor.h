#pragma once

#include <QtCore/QObject>
#include <QtCore/QTimer>

#include "LinkLossWindow.h"

class Vehicle;

/// Message loss of the active vehicle over the last seconds, for the toolbar, the engineer panel and Claude.
/// Main thread only, read once a second.
class LinkLossMonitor : public QObject
{
    Q_OBJECT
    Q_PROPERTY(double lossPercent READ lossPercent NOTIFY lossPercentChanged)   ///< 0...100, NaN: too little to judge

public:
    explicit LinkLossMonitor(QObject *parent = nullptr);

    void init();
    double lossPercent() const { return _lossPercent; }

signals:
    void lossPercentChanged();

private:
    void _restart(Vehicle *vehicle);
    void _sample();
    void _set(double lossPercent);

    QTimer _timer;
    DroneHub::LinkLossWindow _window;
    double _lossPercent = qQNaN();
};
