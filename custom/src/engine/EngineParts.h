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

    /// StagedParameters waits 15 s for one change. The longest one ends in 13.5 s: read first, write, read back, each 3 times 1.5 s
    static dh::Params::Config paramsConfig()
    {
        dh::Params::Config config;
        config.mostWrites = 3;
        config.mostWriteReads = 3;
        return config;
    }

    asio::io_context &loop;             ///< for the transports
    dh::Engine engine;
    dh::Params params{engine, paramsConfig(), dh::Engine::Clock::now};
    dh::RoundTrip roundTrip{engine};
    dh::Missions missions{engine, roundTrip};
    dh::Commands commands{engine, roundTrip};       ///< the only one for the engine. Orders come from EngineCommands
};
