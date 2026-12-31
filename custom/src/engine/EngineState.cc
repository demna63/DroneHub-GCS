#include "EngineState.h"
#include "EngineHost.h"
#include "EngineLinks.h"

// Nothing is told yet: the tests of the state fail here
EngineState::EngineState(EngineHost &host, EngineLinks &links)
    : QObject(&links)
    , _host(host)
    , _links(links)
{
}

EngineState::~EngineState() = default;
