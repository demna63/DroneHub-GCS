#pragma once

#include "UnitTest.h"

/// A map tile that the cache does not have, asked for when the app is already closing
class MapTileReplyTest : public UnitTest
{
    Q_OBJECT

private slots:
    void _cacheAnswersAfterTheNetworkIsGone();
};
