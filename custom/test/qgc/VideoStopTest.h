#pragma once

#include "UnitTest.h"

/// The video without GStreamer (QtMultimediaReceiver), when it is stopped while the stream is still being opened
class VideoStopTest : public UnitTest
{
    Q_OBJECT

private slots:
    void init() override;

    void _stopEndsTheOpening();
    void _opensAgainAfterStop();
    void _stopEndsEveryTime();
    void _stopWithoutStart();
    void _onlyUdpOnMacIsOpenedOtherwise_data();
    void _onlyUdpOnMacIsOpenedOtherwise();
};
