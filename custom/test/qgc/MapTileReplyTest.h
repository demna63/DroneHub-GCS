#pragma once

#include "UnitTest.h"

/// A map tile that the cache does not have, when the app is closing
class MapTileReplyTest : public UnitTest
{
    Q_OBJECT

private slots:
    void _cacheAnswersAfterTheNetworkIsGone();
    void _networkIsGoneWhileTheTileIsOnItsWay();
    void _tileGoesWhileItIsOnItsWay();
};
