#pragma once

#include "UnitTest.h"

/// The engine inside the app (EngineHost): its thread, and that it is off unless it was asked for
class EngineHostTest : public UnitTest
{
    Q_OBJECT

private slots:
    void _offByDefault();
    void _offDoesNothing();
    void _runsAndStops();
    void _runsOnlyOnce();
    void _settingCountsOnlyAtTheStart();
    void _doesInOrderWhatWasPostedBeforeTheStop();
    void _sendsNothing();
    void _errorKeepsItOff();
    void _startsAndStopsManyTimes();
};
