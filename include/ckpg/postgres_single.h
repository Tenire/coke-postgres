#ifndef CKPG_POSTGRES_SINGLE_H
#define CKPG_POSTGRES_SINGLE_H

#include <optional>
#include <stdexcept>

#include "ckpg/postgres_rows.h"

namespace ckpg {
namespace detail {

inline void require_fetch(PostgresFetch actual, PostgresFetch expected) {
    if (actual == PostgresFetch::Error)
        throw std::runtime_error("Failed to fetch PostgreSQL row");
    if (actual != expected)
        throw std::length_error("Expected exactly one PostgreSQL row");
}

template<typename T>
inline constexpr bool is_optional = false;

template<typename T>
inline constexpr bool is_optional<std::optional<T>> = true;

inline PostgresRowView read_one(PostgresResultCursor& cursor) {
    PostgresRowView row, extra;
    require_fetch(cursor.fetch_row(row), PostgresFetch::Row);
    require_fetch(cursor.fetch_row(extra), PostgresFetch::End);
    return row;
}

} // namespace detail

// Named results must remain alive and unchanged while the view is in use.
[[nodiscard]] inline PostgresRowView one(const PostgresResult& result) {
    auto cursor = detail::checked_cursor(result);
    return detail::read_one(cursor);
}

// Both mutable and const temporaries need independent storage.
[[nodiscard]] inline PostgresRow one(const PostgresResult&& result) {
    const auto view = one(result);
    PostgresRow row;
    for (auto cell : view)
        row.append(cell);
    return row;
}

template<typename T>
[[nodiscard]] T scalar(const PostgresResult& result) {
    auto cursor = detail::checked_cursor(result);
    PostgresCellView cell;
    if (cursor.get_field_count() == 1) {
        detail::require_fetch(cursor.fetch_cell(cell), PostgresFetch::Row);
        PostgresCellView extra;
        detail::require_fetch(cursor.fetch_cell(extra), PostgresFetch::End);
    } else {
        // COPY can yield a synthetic cell without a single declared field.
        // For DataRows, distinguish wrong cardinality from malformed input.
        const auto row = detail::read_one(cursor);
        if (row.size() != 1)
            throw std::length_error("Expected exactly one PostgreSQL column");
        cell = row[0];
    }
    if constexpr (detail::is_optional<T>)
        return as_optional<typename T::value_type>(cell);
    else
        return cell.as<T>();
}

} // namespace ckpg

#endif
