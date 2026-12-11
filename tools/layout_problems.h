// SPDX-License-Identifier: MIT

// The problems that hokuto_check_ds_layout, hokuto_check_dse_layout and hokuto_check_rockstar count, their check of a
// file's forms and their loop over the files.

#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

#include "xsflib/elapsed.h"
#include "xsflib/files.h"

#include "format/file.h"
#include "format/text.h"

namespace hokuto::tools::layout
{

// The problems that the check found.
inline int problems = 0;

// Prints `message` about `what`, and counts a problem.
inline void Problem(const std::string& what, const std::string& message)
{
    std::printf("%s: %s\n", what.c_str(), message.c_str());
    problems++;
}

// The forms of `file`: the binary form, and the text form with `text`.
inline void CheckForms(const std::string& what, const format::File& file, bool text)
{
    if (format::Read(format::Write(file)) != file)
    {
        Problem(what, "the binary form doesn't give the file back");
    }
    if (text && format::ReadText(format::WriteText(file)) != file)
    {
        Problem(what, "the text form doesn't give the file back");
    }
}

// Runs `check` on the path and the bytes of each file of `paths`. A file that can't be read, and an exception from
// `check`, count as a problem of the file. Prints the time that each file takes, then the count of problems. Returns
// the tool's exit status: 0 without a problem, and 1 otherwise.
template <typename Check>
int CheckFiles(const std::vector<std::string>& paths, Check check)
{
    for (const std::string& path : paths)
    {
        const auto start = std::chrono::steady_clock::now();
        try
        {
            std::vector<uint8_t> bytes;
            if (!xsflib::ReadFile(xsflib::PathFromUtf8(path), bytes))
            {
                throw std::runtime_error("the file can't be read");
            }
            check(path, bytes);
        }
        catch (const std::exception& error)
        {
            Problem(path, error.what());
        }
        std::printf("  %.1f s\n", xsflib::SecondsSince(start));
        std::fflush(stdout);
    }

    std::printf("%d problem%s\n", problems, problems == 1 ? "" : "s");
    return problems == 0 ? 0 : 1;
}

} // namespace hokuto::tools::layout
