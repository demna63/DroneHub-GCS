#pragma once

// Only for the .cc files of this folder (engine.cmake), before the headers of Qt
#include <asio/io_context.hpp>

#include <memory>

#include "Commands.h"
#include "Engine.h"
#include "MissionMarks.h"
#include "Missions.h"
#include "Params.h"
#include "RoundTrip.h"

/// What lives on the thread of EngineHost. It is made there, used only there, and goes there
struct EngineParts
{
    /// `itsMarks` may be null: then it is forgotten with the program that an upload was broken off
    EngineParts(asio::io_context &itsLoop, const dh::Engine::Config &config, std::unique_ptr<dh::MissionMarkStore> itsMarks)
        : loop(itsLoop), marks(std::move(itsMarks)), engine(config)
    {
        params.measureWith(roundTrip);
    }

    /// StagedParameters waits 15 s for one change. The longest one ends in 13.5 s: read first, write, read back, each 3 times 1.5 s
    static dh::Params::Config paramsConfig()
    {
        dh::Params::Config config;
        config.mostWrites = 3;
        config.mostWriteReads = 3;
        return config;
    }

    asio::io_context &loop;             ///< for the transports
    const std::unique_ptr<dh::MissionMarkStore> marks;      ///< of the uploads, on the disk
    dh::Engine engine;
    dh::RoundTrip roundTrip{engine};
    dh::Params params{engine, paramsConfig(), dh::Engine::Clock::now};
    dh::Missions missions{engine, roundTrip, dh::Engine::Clock::now, marks.get()};
    dh::Commands commands{engine, roundTrip};       ///< the only one for the engine. Orders come from EngineCommands
};
