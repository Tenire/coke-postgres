#include <algorithm>
#include <cerrno>
#include <concepts>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ckpg/postgres.h"
#include "coke/wait.h"

namespace {
using Row = wfpg::protocol::PostgresRow;
using RowView = ckpg::PostgresRowView;
using Result = ckpg::PostgresResult;
using Rows = decltype(ckpg::rows(std::declval<Result&>()));

template<class T>
concept CanReadRows = requires(T&& result) {
    ckpg::rows(std::forward<T>(result));
};

static_assert(CanReadRows<Result&>);
static_assert(CanReadRows<const Result&>);
static_assert(!CanReadRows<Result>);
static_assert(!CanReadRows<const Result>);
static_assert(std::ranges::input_range<Rows>);
static_assert(std::same_as<std::ranges::range_reference_t<Rows>, RowView>);
static_assert(std::same_as<decltype(ckpg::one(std::declval<Result&>())), RowView>);
static_assert(std::same_as<decltype(ckpg::one(std::declval<const Result&>())), RowView>);
static_assert(std::same_as<decltype(ckpg::one(std::declval<Result>())), Row>);
static_assert(std::same_as<decltype(ckpg::one(std::declval<const Result>())), Row>);
static_assert(std::same_as<decltype(ckpg::scalar<int>(std::declval<Result>())), int>);
static_assert(std::same_as<decltype(ckpg::scalar<std::optional<int>>(std::declval<Result>())),
                           std::optional<int>>);

template<class Exception, class F>
bool expect_exception(const char* operation, F run)
{
    try {
        run();
    } catch (const Exception&) {
        return true;
    } catch (const std::exception& e) {
        std::cerr << operation << " threw the wrong exception: " << e.what() << '\n';
        return false;
    }
    std::cerr << operation << " did not throw\n";
    return false;
}
}

coke::Task<int> test_query(ckpg::PostgresClientParams params) {
    ckpg::PostgresClient cli(params);
    
    auto res = co_await cli.request("SELECT 1;");
    if (!res.status().ok()) {
        std::cerr << "Request failed: " << res.status().to_string() << "\n";
        co_return 1;
    }

    auto cursor = res.cursor();
    if (res.response().is_error()) {
        std::cerr << "Query returned error: " << res.response().get_error_msg() << "\n";
        co_return 1;
    }

    std::vector<wfpg::protocol::PostgresCellView> cells;
    int row_count = 0;
    while (cursor.fetch_row(cells) == wfpg::protocol::PostgresFetch::Row) {
        int value = 0;
        if (cells.size() != 1 || !cells[0].try_get(value) || value != 1) {
            std::cerr << "Unexpected result content\n";
            co_return 1;
        }
        row_count++;
    }

    if (cursor.failed()) {
        std::cerr << "Failed while reading result rows\n";
        co_return 1;
    }
    if (row_count != 1) {
        std::cerr << "Unexpected row count\n";
        co_return 1;
    }

    co_return 0;
}

coke::Task<int> test_connection_session(ckpg::PostgresClientParams params) {
    ckpg::PostgresConnection conn(params);

    const char *sqls[] = {
        "BEGIN;",
        "CREATE TEMP TABLE ckpg_tmp_test(v int);",
        "INSERT INTO ckpg_tmp_test VALUES (42);",
        "SELECT v FROM ckpg_tmp_test;",
        "ROLLBACK;"
    };

    for (size_t i = 0; i < 5; ++i) {
        auto res = co_await conn.request(sqls[i]);
        if (!res.status().ok() || res.response().is_error()) {
            std::cerr << "test_connection_session failed on: " << sqls[i] << "\n";
            co_return 1;
        }

        if (i == 3) {
            auto cursor = res.cursor();
            std::vector<wfpg::protocol::PostgresCellView> cells;
            if (cursor.fetch_row(cells) != wfpg::protocol::PostgresFetch::Row || cells.size() != 1 ||
                cells[0].value_or(std::string("")) != "42") {
                std::cerr << "test_connection_session unexpected SELECT result\n";
                co_return 1;
            }
        }
    }
    if (conn.get_backend_pid() <= 0) {
        std::cerr << "test_connection_session expected positive backend pid, got "
                  << conn.get_backend_pid() << "\n";
        co_return 1;
    }

    auto dis = co_await conn.disconnect();
    if (!dis.status().ok()) {
        std::cerr << "test_connection_session disconnect failed\n";
        co_return 1;
    }

    if (conn.get_backend_pid() != 0) {
        std::cerr << "test_connection_session expected backend pid reset to 0 after disconnect, got "
                  << conn.get_backend_pid() << "\n";
        co_return 1;
    }
    co_return 0;
}
coke::Task<int> test_chrono_and_outcome(ckpg::PostgresClientParams params) {
    ckpg::PostgresConnection conn(params);

    auto res_create = co_await conn.request(
        "CREATE TEMP TABLE ckpg_chrono_test(id int, ts timestamptz, note text);"
    );
    if (!res_create.status().ok()) {
        std::cerr << "Failed to create temp table: " << res_create.status().message() << "\n";
        co_return 1;
    }

    // Fixed microsecond instant: 2026-09-25 15:30:45.123456 UTC
    using namespace std::chrono;
    auto test_tp = sys_time<microseconds>(seconds(1790350245) + microseconds(123456));

    // Test parameterized insert with time_point
    auto res_insert = co_await conn.request(
        "INSERT INTO ckpg_chrono_test (id, ts, note) VALUES ($1, $2, $3);",
        1, test_tp, "instant_test"
    );

    if (!res_insert.status().ok()) {
        std::cerr << "Insert failed: " << res_insert.status().message() << "\n";
        co_return 1;
    }

    auto insert_cursor = res_insert.cursor();
    if (insert_cursor.get_affected_rows() != 1) {
        std::cerr << "Expected affected_rows=1, got " << insert_cursor.get_affected_rows() << "\n";
        co_return 1;
    }

    if (insert_cursor.get_command_tag() != "INSERT 0 1") {
        std::cerr << "Unexpected command_tag: " << insert_cursor.get_command_tag() << "\n";
        co_return 1;
    }

    // Query back
    auto res_select = co_await conn.request(
        "SELECT id, ts, note FROM ckpg_chrono_test WHERE id = $1;", 1
    );
    if (!res_select.status().ok()) {
        std::cerr << "Select failed: " << res_select.status().message() << "\n";
        co_return 1;
    }

    auto select_cursor = res_select.cursor();
    std::vector<wfpg::protocol::PostgresCellView> cells;

    if (select_cursor.fetch_row(cells) != wfpg::protocol::PostgresFetch::Row || cells.size() != 3) {
        std::cerr << "Failed to fetch row from ckpg_chrono_test\n";
        co_return 1;
    }

    // Verify strong typed chrono decoder
    auto read_tp = cells[1].as<std::chrono::system_clock::time_point>();
    auto read_us = time_point_cast<microseconds>(read_tp);
    if (read_us != test_tp) {
        std::cerr << "Chrono roundtrip mismatch! Expected "
                  << test_tp.time_since_epoch().count()
                  << " us, got " << read_us.time_since_epoch().count() << " us\n";
        co_return 1;
    }

    auto read_sys = time_point_cast<microseconds>(cells[1].as<std::chrono::system_clock::time_point>());
    if (read_sys != test_tp) {
        std::cerr << "time point mismatch!\n";
        co_return 1;
    }

    if (!cells[1].try_get(read_tp)) {
        std::cerr << "try_get time point failed!\n";
        co_return 1;
    }

    if (cells[2].value_or(std::string("")) != "instant_test") {
        std::cerr << "value_or string failed\n";
        co_return 1;
    }

    // Test UPDATE affected rows
    auto res_update = co_await conn.request(
        "UPDATE ckpg_chrono_test SET note = $1 WHERE id = $2;", "updated", 1
    );
    auto update_cursor = res_update.cursor();
    if (!res_update.status().ok() || update_cursor.get_affected_rows() != 1) {
        std::cerr << "Update failed or affected_rows mismatch\n";
        co_return 1;
    }

    co_await conn.disconnect();
    co_return 0;
}

coke::Task<int> test_client_url_construction(const std::string &url) {
    ckpg::PostgresClient cli(url);
    auto res = co_await cli.request("SELECT 'url_client_ok' AS msg;");
    if (!res.status().ok()) {
        std::cerr << "URL client query failed: " << res.status().message() << "\n";
        co_return 1;
    }

    ckpg::PostgresConnection conn(url);
    auto conn_res = co_await conn.request("SELECT 'url_conn_ok' AS msg;");
    if (!conn_res.status().ok()) {
        std::cerr << "URL connection query failed: " << conn_res.status().message() << "\n";
        co_return 1;
    }
    co_await conn.disconnect();
    co_return 0;
}

coke::Task<int> test_parameterized_query(ckpg::PostgresClientParams params) {
    ckpg::PostgresClient cli(params);

    auto res = co_await cli.request("SELECT $1, $2, $3, $4;",
                                   42, "coke-postgres", true, 3.14159);
    if (!res.status().ok()) {
        std::cerr << "test_parameterized_query failed: " << res.status().message() << "\n";
        co_return 1;
    }

    auto cursor = res.cursor();
    if (cursor.get_field_count() != 4) {
        std::cerr << "test_parameterized_query invalid result field count\n";
        co_return 1;
    }

    std::vector<wfpg::protocol::PostgresCellView> cells;
    if (cursor.fetch_row(cells) != wfpg::protocol::PostgresFetch::Row || cells.size() != 4) {
        std::cerr << "test_parameterized_query row fetch failed\n";
        co_return 1;
    }

    int int_value = 0;
    std::string string_value;
    bool bool_value = false;
    double double_value = 0;
    if (!cells[0].try_get(int_value) || int_value != 42) {
        std::cerr << "test_parameterized_query checked integer conversion mismatch\n";
        co_return 1;
    }
    if (!cells[1].try_get(string_value) || string_value != "coke-postgres") {
        std::cerr << "test_parameterized_query checked string conversion mismatch\n";
        co_return 1;
    }
    if (!cells[2].try_get(bool_value) || !bool_value) {
        std::cerr << "test_parameterized_query checked bool conversion mismatch\n";
        co_return 1;
    }
    if (!cells[3].try_get(double_value) || double_value < 3.14 || double_value > 3.15) {
        std::cerr << "test_parameterized_query checked double conversion mismatch: " << double_value << "\n";
        co_return 1;
    }

    co_return 0;
}

coke::Task<int> test_transaction_error_and_state(ckpg::PostgresClientParams params) {
    ckpg::PostgresConnection conn(params);

    if (conn.in_transaction() || conn.is_transaction_failed()) {
        std::cerr << "initial transaction state invalid\n";
        co_return 1;
    }

    auto res1 = co_await conn.request("BEGIN;");
    if (!res1.status().ok()) {
        std::cerr << "BEGIN failed\n";
        co_return 1;
    }
    if (!conn.in_transaction() || conn.is_transaction_failed()) {
        std::cerr << "state after BEGIN invalid, in_tx=" << conn.in_transaction() << "\n";
        co_return 1;
    }

    // Intentionally trigger SQL error
    auto res_err = co_await conn.request("SELECT * FROM non_existent_table_ckpg_12345;");
    if (res_err.status().ok() || !res_err.response().is_error()) {
        std::cerr << "expected error but got success\n";
        co_return 1;
    }
    if (res_err.status().sqlstate() != "42P01") {
        std::cerr << "unexpected sqlstate: " << res_err.status().sqlstate() << "\n";
        co_return 1;
    }
    if (!conn.is_transaction_failed()) {
        std::cerr << "expected is_transaction_failed() to be true\n";
        co_return 1;
    }

    // Failed transactions ('E') dispose of the socket to protect session continuity.
    auto res_after = co_await conn.request("ROLLBACK;");
    if (res_after.status().kind() != wfpg::PostgresStatusKind::TRANSPORT_ERROR ||
        res_after.status().transport_error() != ECONNRESET || !conn.is_transaction_failed()) {
        std::cerr << "expected ECONNRESET transport failure while transaction continuity is broken\n";
        co_return 1;
    }

    auto dis = co_await conn.disconnect();
    if (!dis.status().ok()) {
        std::cerr << "disconnect failed\n";
        co_return 1;
    }
    if (conn.in_transaction() || conn.is_transaction_failed() || conn.outcome_unknown()) {
        std::cerr << "state after disconnect invalid\n";
        co_return 1;
    }
    auto res_fresh = co_await conn.request("SELECT 1;");
    if (!res_fresh.status().ok()) {
        std::cerr << "fresh query after disconnect failed\n";
        co_return 1;
    }

    co_return 0;
}

int test_optional_conversion()
{
    ckpg::PostgresCellView null;
    ckpg::PostgresCellView empty("", 0, 25, 0);
    ckpg::PostgresCellView number("0", 1, 23, 0);
    ckpg::PostgresCellView malformed("12x", 3, 23, 0);
    ckpg::PostgresCellView overflow("2147483648", 10, 23, 0);

    if (ckpg::as_optional<int>(null) ||
        ckpg::as_optional<std::string>(empty) != std::optional<std::string>{""} ||
        ckpg::as_optional<int>(number) != 0) {
        std::cerr << "Optional conversion did not preserve NULL, empty text, or zero\n";
        return 1;
    }

    return !(expect_exception<std::invalid_argument>("as_optional with invalid integer", [&] {
        ckpg::as_optional<int>(malformed);
    }) && expect_exception<std::invalid_argument>("as_optional with integer overflow", [&] {
        ckpg::as_optional<int>(overflow);
    }));
}

int test_result_row_fetch()
{
    using namespace std::string_view_literals;

    constexpr auto valid_row = "D\0\0\0\x0b\0\x01\0\0\0\x01" "7"sv;
    constexpr auto second_row = "D\0\0\0\x0b\0\x01\0\0\0\x01" "8"sv;
    // The cell declares one byte of data but supplies none.
    constexpr auto truncated_row = "D\0\0\0\x0a\0\x01\0\0\0\x01"sv;
    // This complete DataRow has zero columns, while RowDescription declares one.
    constexpr auto mismatched_row = "D\0\0\0\x06\0\0"sv;

    const auto make_result = [](std::string_view first, std::string_view second = {})
        -> std::optional<Result> {
        std::string frames("T\0\0\0\x1a\0\x01"
                           "n\0\0\0\0\0\0\0\0\0\0\x17\0\x04\xff\xff\xff\xff\0\0"sv);
        frames.append(first);
        frames.append(second);
        frames.append(second.empty() ? "C\0\0\0\x0d" "SELECT 1\0"sv
                                     : "C\0\0\0\x0d" "SELECT 2\0"sv);
        frames.append("Z\0\0\0\x05" "I"sv);

        ckpg::PostgresResponse response;
        size_t size = frames.size();
        if (response.append_data(frames.data(), &size) != 1 || size != frames.size() ||
            response.is_error()) {
            return std::nullopt;
        }
        return Result(std::move(response));
    };

    auto valid = make_result(valid_row);
    const auto two_rows = make_result(valid_row, second_row);
    if (!valid || !two_rows) {
        std::cerr << "Could not construct the valid row fixtures\n";
        return 1;
    }
    {
        auto valid_rows = ckpg::rows(*valid);
        auto valid_it = valid_rows.begin();
        if (valid_it == valid_rows.end()) {
            std::cerr << "Expected one valid row\n";
            return 1;
        }
        const auto row = *valid_it;
        const auto borrowed = ckpg::one(*valid);
        const auto borrowed_const = ckpg::one(std::as_const(*valid));
        if (row.size() != 1 || row[0].as<int>() != 7 || ++valid_it != valid_rows.end() ||
            borrowed.size() != 1 || borrowed[0].data() != row[0].data() ||
            borrowed_const.size() != 1 || borrowed_const[0].data() != row[0].data() ||
            ckpg::scalar<int>(*valid) != 7) {
            std::cerr << "Expected single-row views borrowing the result's field bytes\n";
            return 1;
        }
    }

    const auto owned = ckpg::one([&]() -> const Result { return std::move(*valid); }());
    if (owned.size() != 1 || owned[0].as<int>() != 7) {
        std::cerr << "Owned row did not outlive the const temporary result\n";
        return 1;
    }

    RowView first;
    {
        auto view = ckpg::rows(*two_rows);
        auto it = view.begin();
        if (it == view.end()) {
            std::cerr << "Expected two valid rows\n";
            return 1;
        }
        first = *it;
        if (++it == view.end()) {
            std::cerr << "Expected a second valid row\n";
            return 1;
        }
        const auto second = *it;
        if (second.size() != 1 || second[0].as<int>() != 8 ||
            first.size() != 1 || first[0].as<int>() != 7 || ++it != view.end()) {
            std::cerr << "Copied row changed during iteration\n";
            return 1;
        }
    }
    if (first.size() != 1 || first[0].as<int>() != 7) {
        std::cerr << "Copied row did not outlive its iterator and range\n";
        return 1;
    }

    const struct {
        const char* description;
        std::string_view first;
        std::string_view second;
    } malformed[] = {
        {"truncated final row", valid_row, truncated_row},
        {"final row with a column count mismatch", valid_row, mismatched_row},
        {"only row with a column count mismatch", mismatched_row, {}},
    };

    for (const auto& fixture : malformed) {
        const auto result = make_result(fixture.first, fixture.second);
        if (!result) {
            std::cerr << "Could not construct the fixture for " << fixture.description << '\n';
            return 1;
        }

        auto view = ckpg::rows(*result);
        bool rows_failed;
        if (fixture.second.empty()) {
            rows_failed = expect_exception<std::runtime_error>("rows on a malformed first row", [&] {
                (void)view.begin();
            });
        } else {
            auto it = view.begin();
            if (it == view.end() || (*it).size() != 1 || (*it)[0].as<int>() != 7) {
                std::cerr << "Could not read the valid row before the " << fixture.description << '\n';
                return 1;
            }
            rows_failed = expect_exception<std::runtime_error>("rows advancing to a malformed row", [&] {
                ++it;
            });
        }

        if (!rows_failed || !expect_exception<std::runtime_error>("one with a malformed row", [&] {
            (void)ckpg::one(*result);
        }) || !expect_exception<std::runtime_error>("scalar with a malformed row", [&] {
            (void)ckpg::scalar<int>(*result);
        }) || !expect_exception<std::runtime_error>("owning one with a malformed row", [&] {
            (void)ckpg::one(std::move(*result));
        })) {
            std::cerr << "Expected fetch errors for " << fixture.description << '\n';
            return 1;
        }
    }
    return 0;
}

coke::Task<int> test_result_helpers(ckpg::PostgresClientParams params)
{
    ckpg::PostgresClient cli(params);

    auto result = co_await cli.request(
        "SELECT n, label FROM (VALUES (1, 'first'), (2, NULL), (3, '')) AS v(n, label) "
        "ORDER BY n; SELECT 99, 'second result set';");
    const std::optional<std::string> labels[]{"first", std::nullopt, ""};
    int row_index = 0;
    for (auto row : ckpg::rows(result)) {
        if (row_index == 3 || row.size() != 2) {
            std::cerr << "Unexpected row or field count in the first result set\n";
            co_return 1;
        }
        auto field = row.begin();
        const auto number = (*field).as<int>();
        const auto label = ckpg::as_optional<std::string>(*++field);
        if (number != row_index + 1 || label != labels[row_index]) {
            std::cerr << "Unexpected row in the first result set\n";
            co_return 1;
        }
        ++row_index;
    }
    if (row_index != 3 || std::ranges::count_if(ckpg::rows(result), [](RowView row) {
            return !ckpg::as_optional<std::string>(row[1]);
        }) != 1) {
        std::cerr << "Unexpected range row count or SQL NULL count\n";
        co_return 1;
    }

    ckpg::PostgresCellView first_label;
    {
        auto view = ckpg::rows(result);
        auto it = view.begin();
        first_label = (*it)[1];
        ++it;
    }
    if (first_label.as<std::string>() != "first") {
        std::cerr << "Copied cell did not outlive its row iterator\n";
        co_return 1;
    }

    auto empty = co_await cli.request("SELECT 1 WHERE false; SELECT 2;");
    auto empty_rows = ckpg::rows(empty);
    if (empty_rows.begin() != empty_rows.end()) {
        std::cerr << "The first result set should be empty\n";
        co_return 1;
    }
    if (!expect_exception<std::length_error>("one with no rows", [&] {
        (void)ckpg::one(empty);
    }) || !expect_exception<std::length_error>("nullable scalar with no rows", [&] {
        (void)ckpg::scalar<std::optional<int>>(empty);
    })) {
        co_return 1;
    }

    auto multiple_rows = co_await cli.request("VALUES (1), (2);");
    auto multiple_columns = co_await cli.request("SELECT 1, 2;");
    auto no_columns = co_await cli.request("SELECT FROM (VALUES (1)) AS v(n);");
    if (!expect_exception<std::length_error>("one with multiple rows", [&] {
        (void)ckpg::one(multiple_rows);
    }) || !expect_exception<std::length_error>("scalar with multiple rows", [&] {
        (void)ckpg::scalar<int>(multiple_rows);
    }) || !expect_exception<std::length_error>("scalar with multiple columns", [&] {
        (void)ckpg::scalar<int>(multiple_columns);
    }) || !expect_exception<std::length_error>("scalar with no columns", [&] {
        (void)ckpg::scalar<int>(no_columns);
    })) {
        co_return 1;
    }

    auto null = co_await cli.request("SELECT NULL::int; SELECT 1;");
    auto invalid = co_await cli.request("SELECT 'not-an-int'::text;");
    const auto null_row = ckpg::one(null);
    if (null_row.size() != 1 || !null_row[0].is_null() ||
        ckpg::scalar<std::optional<int>>(null) ||
        !expect_exception<std::invalid_argument>("non-nullable scalar with SQL NULL", [&] {
            (void)ckpg::scalar<int>(null);
        }) || !expect_exception<std::invalid_argument>("nullable scalar with an invalid integer", [&] {
            (void)ckpg::scalar<std::optional<int>>(invalid);
        })) {
        std::cerr << "Unexpected scalar behavior for NULL or invalid data\n";
        co_return 1;
    }

    const auto owned = ckpg::one(co_await cli.request(
        "SELECT repeat('x', 80), 42; SELECT 1, 2;"));
    const auto value = ckpg::scalar<int>(co_await cli.request("SELECT $1::int;", 42));
    const auto optional = ckpg::scalar<std::optional<int>>(
        co_await cli.request("SELECT 7; SELECT 8;"));
    if (owned.size() != 2 || owned[0].as<std::string>() != std::string(80, 'x') ||
        owned[1].as<int>() != 42 || value != 42 || optional != 7) {
        std::cerr << "Unexpected values after the temporary results were destroyed\n";
        co_return 1;
    }

    auto error = co_await cli.request("SELECT 1 / 0;");
    if (error.status().sqlstate() != "22012") {
        std::cerr << "Expected PostgreSQL division-by-zero error\n";
        co_return 1;
    }
    if (!expect_exception<std::runtime_error>("rows on a failed query", [&] {
        auto failed_rows = ckpg::rows(error);
        failed_rows.begin();
    }) || !expect_exception<std::runtime_error>("one on a failed query", [&] {
        (void)ckpg::one(error);
    }) || !expect_exception<std::runtime_error>("scalar on a failed query", [&] {
        (void)ckpg::scalar<int>(error);
    })) {
        co_return 1;
    }

    co_return 0;
}

int test_native_checked_access_and_row_ownership()
{
    wfpg::protocol::PostgresCellView null_cell;
    int value = 19;
    if (null_cell.try_get(value) || value != 19)
        return 1;
    if (null_cell.value_or(23) != 23)
        return 2;

    wfpg::protocol::PostgresCellView malformed_integer("not-an-int", 9, 23, 0);
    if (malformed_integer.try_get(value) || value != 19)
        return 3;
    wfpg::protocol::PostgresCellView valid_text("text", 4, 25, 0);
    if (valid_text.as<std::string>() != "text")
        return 4;

    char source[] = "borrowed";
    Row owned_row;
    owned_row.append(wfpg::protocol::PostgresCellView(source, sizeof(source) - 1, 25, 0));
    source[0] = 'X';
    if (owned_row.size() != 1 || owned_row[0].as<std::string>() != "borrowed")
        return 5;

    return 0;
}
int test_url_parsing()
{
    std::string url = "postgresqls://alice:secret%3Apass@db.example.com:5433/production_db?application_name=my_service&sslmode=require";
    auto params = ckpg::PostgresClientParams::from_url(url);

    if (!params.use_ssl) return 1;
    if (params.host != "db.example.com") return 2;
    if (params.port != 5433) return 3;
    if (params.username != "alice") return 4;
    if (params.password != "secret:pass") return 5;
    if (params.dbname != "production_db") return 6;
    if (params.application_name != "my_service") return 7;

    // Test default port and postgres:// scheme
    std::string url2 = "postgres://bob@127.0.0.1/testdb";
    auto p2 = ckpg::PostgresClientParams::from_url(url2);
    if (p2.use_ssl) return 8;
    if (p2.port != 5432) return 9;
    if (p2.username != "bob") return 10;
    if (!p2.password.empty()) return 11;
    if (p2.dbname != "testdb") return 12;

    return 0;
}


int main(int argc, char **argv) {
    if (test_native_checked_access_and_row_ownership() != 0) {
        std::cerr << "test_native_checked_access_and_row_ownership failed\n";
        return 1;
    }
    std::cout << "[Test 1/6] test_native_checked_access_and_row_ownership passed\n";
    if (test_url_parsing() != 0) {
        std::cerr << "test_url_parsing failed\n";
        return 1;
    }
    std::cout << "[Test 2/6] test_url_parsing passed\n";
    if (test_optional_conversion() != 0 || test_result_row_fetch() != 0)
        return 1;
    std::cout << "[Extra] result helper conversion and fetch error tests passed\n";

    const char* host = getenv("COKE_POSTGRES_HOST");
    if (!host) {
        std::cout << "Skipped database test because COKE_POSTGRES_HOST is not set.\n";
        return 0;
    }

    ckpg::PostgresClientParams params;
    params.host = host;
    
    if (const char* port = getenv("COKE_POSTGRES_PORT")) {
        params.port = std::stoi(port);
    }
    if (const char* user = getenv("COKE_POSTGRES_USER")) {
        params.username = user;
    }
    if (const char* pass = getenv("COKE_POSTGRES_PASSWORD")) {
        params.password = pass;
    }
    if (const char* db = getenv("COKE_POSTGRES_DB")) {
        params.dbname = db;
    }

    int ret = coke::sync_wait(test_query(params));
    if (ret != 0)
        return ret;
    std::cout << "[Test 3/6] test_query passed\n";

    int conn_ret = coke::sync_wait(test_connection_session(params));
    if (conn_ret != 0)
        return conn_ret;
    std::cout << "[Test 4/6] test_connection_session passed\n";

    int param_ret = coke::sync_wait(test_parameterized_query(params));
    if (param_ret != 0)
        return param_ret;
    std::cout << "[Test 5/6] test_parameterized_query passed\n";

    int chrono_ret = coke::sync_wait(test_chrono_and_outcome(params));
    if (chrono_ret != 0)
        return chrono_ret;
    std::cout << "[Test 6/6] test_chrono_and_outcome passed\n";

    // Construct URL and test URL-based client & connection
    std::string conn_url = "postgresql://" + params.username + ":" + params.password +
                           "@" + params.host + ":" + std::to_string(params.port) +
                           "/" + params.dbname;
    int url_cli_ret = coke::sync_wait(test_client_url_construction(conn_url));
    if (url_cli_ret != 0)
        return url_cli_ret;
    std::cout << "[Extra] test_client_url_construction passed\n";

    int tx_err_ret = coke::sync_wait(test_transaction_error_and_state(params));
    if (tx_err_ret != 0)
        return tx_err_ret;
    std::cout << "[Extra] test_transaction_error_and_state passed\n";

    if (coke::sync_wait(test_result_helpers(params)) != 0)
        return 1;
    std::cout << "[Extra] test_result_helpers passed\n";

    std::cout << "All unit and integration tests passed successfully!\n";
    return 0;
}
