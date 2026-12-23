// SPDX-License-Identifier: GPL-3.0-or-later
// The number of elements of an array whose shape comes from a file. The
// sizes there may be anything, so the product is checked.
#pragma once

#include <QtGlobal>

#include <cstddef>
#include <limits>
#include <optional>
#include <vector>

namespace feusz {

// The most dimensions of an array, as in numpy. Code that goes through an
// array calls itself for each dimension.
inline constexpr size_t maxDimensions = 64;

// The product of `shape` (C order; 1 for no dimensions), or nullopt if a
// size is negative, or the array has too many dimensions or cannot be held. An array with a dimension
// of 0 has no elements, but its other sizes are still looped over (its
// rows) or allocated (its indices), so they are limited too.
inline std::optional<qsizetype> arraySize(const std::vector<qsizetype>& shape) {
    constexpr qsizetype max = std::numeric_limits<qsizetype>::max();
    constexpr qsizetype maxEmptyRows = qsizetype(1) << 20;
    constexpr qsizetype maxEmptyDimension = qsizetype(1) << 28;
    qsizetype size = 1; // (of the dimensions other than 0)
    qsizetype rows = 1; // (of those before the first 0)
    qsizetype largest = 0;
    bool empty = false;
    if (shape.size() > maxDimensions)
        return std::nullopt;
    for (qsizetype n : shape) {
        if (n < 0)
            return std::nullopt;
        if (n == 0) {
            empty = true;
            continue;
        }
        if (n > max / size)
            return std::nullopt;
        size *= n;
        if (!empty)
            rows = size;
        if (n > largest)
            largest = n;
    }
    if (!empty)
        return size;
    if (rows > maxEmptyRows || largest > maxEmptyDimension)
        return std::nullopt;
    return 0;
}

} // namespace feusz
