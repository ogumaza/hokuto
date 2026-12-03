// SPDX-License-Identifier: MIT

// The checks of the warnings that an edit or an import gives, which the tests of the imports and of Another Console
// share.

#pragma once

#include <algorithm>
#include <span>
#include <string>

namespace hokuto::testing
{

// Whether a warning of `warnings` contains `text`.
inline bool Warns(std::span<const std::string> warnings, const std::string& text)
{
    const auto contains = [&text](const std::string& warning)
    {
        return warning.find(text) != std::string::npos;
    };
    return std::ranges::any_of(warnings, contains);
}

} // namespace hokuto::testing
