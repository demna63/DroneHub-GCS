#pragma once

#include "EnginePlansFixture.h"

/// Whatever goes wrong with a plan in the engine: it ends, the pilot reads why, and the app never does it itself instead
class EnginePlansErrorsTest : public EnginePlansFixture
{
    Q_OBJECT

private slots:
    void _everyReadingEnds_data();
    void _everyReadingEnds();
    void _neverTheOldWay();
    void _uploadAndEraseAreRefused();
    void _vehicleGoesInTheMiddle();
    void _connectsAlthoughNothingCanBeRead();
};
