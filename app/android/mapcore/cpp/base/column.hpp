// A table's column for a loop over its rows: its length is checked once, before the loop, and the loop then reads each
// row it has proven without a check of its own. libc++'s hardening (base/std_check.hpp) checks every index of a span;
// in a loop that reads many columns at one row that is the same comparison many times over.
#pragma once

#include <cstddef>
#include <span>

namespace atlas {

/// `values` to index by any row under `rows`, without a check a read: a column shorter than `rows` stops here, by
/// libc++'s hardening (span::first). Only for a row proven under `rows`: the loop's own counter, or a row from the data
/// after its one check (an index of a span of `rows`, or a test against `rows`).
template <class T>
[[nodiscard]] constexpr T* column(std::span<T> values, std::size_t rows) noexcept {
    return values.first(rows).data();
}

} // namespace atlas
