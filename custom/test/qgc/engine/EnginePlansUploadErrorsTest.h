#pragma once

#include "EnginePlansFixture.h"

/// An upload or an erasure that is refused, breaks off or gets no answer: what the pilot reads, and what is not sent
class EnginePlansUploadErrorsTest : public EnginePlansFixture
{
    Q_OBJECT

private slots:
    void _armedIsRefused();
    void _refusedItemIsNamed();
    void _brokenOffIsSaidUntilTheNextUpload();
    void _unreadIsNotErased();
    void _silentVehicleIsSaid();
};
