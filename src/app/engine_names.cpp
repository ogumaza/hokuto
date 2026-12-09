// SPDX-License-Identifier: MIT

#include "app/engine_names.h"

#include <string>

#include "app/engine_rows.h"
#include "format/engines.h"

namespace hokuto::app
{

const char* ConsoleName(format::Engine engine)
{
    // The first engine of each console in format::kEngineFacts has the console's title.
    const format::Platform platform = format::FactsOf(engine).platform;
    for (const format::EngineFacts& facts : format::kEngineFacts)
    {
        if (facts.platform == platform)
        {
            return facts.title.data();
        }
    }

    return format::FactsOf(engine).title.data();
}

const char* DriverName(format::Engine engine)
{
    return format::DriverTitle(engine).data();
}

std::string LibraryName(format::Engine engine)
{
    const EngineRow& row = RowOf(engine);
    return std::string(row.library != nullptr ? row.library : DriverName(engine)) + " on " + row.hardware;
}

bool IsConsoleEngine(format::Engine engine)
{
    const format::Platform platform = format::FactsOf(engine).platform;
    for (const format::EngineFacts& facts : format::kEngineFacts)
    {
        if (facts.platform == platform)
        {
            return facts.engine == engine;
        }
    }

    return true;
}

std::string EngineName(format::Engine engine)
{
    const std::string console = ConsoleName(engine);
    return IsConsoleEngine(engine) ? console : console + " (" + DriverName(engine) + ")";
}

std::string TheEngine(format::Engine engine)
{
    const std::string console = std::string("the ") + ConsoleName(engine) + " engine";
    return IsConsoleEngine(engine) ? console : console + " (" + DriverName(engine) + ")";
}

} // namespace hokuto::app
