#ifndef CKPG_POSTGRES_ROWS_H
#define CKPG_POSTGRES_ROWS_H

#include <cstddef>
#include <iterator>
#include <optional>
#include <ranges>
#include <stdexcept>

#include "ckpg/postgres_client.h" // IWYU pragma: export

namespace ckpg {
namespace detail {

inline PostgresResultCursor checked_cursor(const PostgresResult &result) {
    const auto &status = result.status();
    if (!status.ok()) {
        throw std::runtime_error(status.to_string());
    }
    return result.cursor();
}

class PostgresRows : public std::ranges::view_interface<PostgresRows> {
public:
    class Iterator {
    public:
        using iterator_category = std::input_iterator_tag;
        using iterator_concept = std::input_iterator_tag;
        using value_type = PostgresRowView;
        using difference_type = std::ptrdiff_t;
        using reference = value_type;

        explicit Iterator(const PostgresResultCursor &cursor) : cursor_(cursor) {
            ++*this;
        }

        reference operator*() const noexcept { return row_; }
        const value_type *operator->() const noexcept { return &row_; }

        Iterator &operator++() {
            const auto fetched = cursor_.fetch_row(row_);
            at_end_ = fetched != PostgresFetch::Row;
            if (fetched == PostgresFetch::Error) {
                throw std::runtime_error("Failed to fetch PostgreSQL row");
            }
            return *this;
        }

        void operator++(int) { ++*this; }
        bool operator==(std::default_sentinel_t) const noexcept { return at_end_; }

    private:
        PostgresResultCursor cursor_;
        value_type row_;
        bool at_end_ = false;
    };

    explicit PostgresRows(const PostgresResult &result) : cursor_(checked_cursor(result)) {}

    Iterator begin() const { return Iterator(cursor_); }
    std::default_sentinel_t end() const noexcept { return std::default_sentinel; }

private:
    PostgresResultCursor cursor_;
};

} // namespace detail

// Row and cell views survive iterator advancement. Keep the result alive and
// unchanged while using the range, its iterators or any borrowed views.
inline detail::PostgresRows rows(const PostgresResult &result) {
    return detail::PostgresRows(result);
}

detail::PostgresRows rows(const PostgresResult &&) = delete;

template<typename T>
std::optional<T> as_optional(const PostgresCellView &cell) {
    if (cell.is_null()) {
        return std::nullopt;
    }
    return cell.as<T>();
}

} // namespace ckpg

template<>
inline constexpr bool std::ranges::enable_borrowed_range<ckpg::detail::PostgresRows> = true;

#endif
