#pragma once

// Only for the .cc files of this folder (engine.cmake), before the headers of Qt
#include <asio/io_context.hpp>

#include "Commands.h"
#include "Engine.h"
#include "Missions.h"
#include "Params.h"
#include "RoundTrip.h"

/// What lives on the thread of EngineHost. It is made there, used only there, and goes there
struct EngineParts
{
    EngineParts(asio::io_context &itsLoop, const dh::Engine::Config &config) : loop(itsLoop), engine(config) {}

    asio::io_context &loop;             ///< for the transports
    dh::Engine engine;
    dh::Params params{engine};
    dh::RoundTrip roundTrip{engine};
    dh::Missions missions{engine, roundTrip};
    dh::Commands commands{engine, roundTrip};       ///< the only one for the engine. Orders come from EngineCommands
};
