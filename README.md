# coke-postgres

English | [简体中文](README_CN.md)

**coke-postgres** is a C++20 coroutine wrapper for [wf-postgres](https://github.com/tenire/wf-postgres), built on top of [coke](https://github.com/kedixa/coke) and [Sogou Workflow](https://github.com/sogou/workflow).

It delivers a modern, high-performance, and memory-safe interface for asynchronous PostgreSQL access with `co_await`, featuring unified status handling, buffer ownership transfer, native parameterized queries, and robust connection/transaction lifecycle management.

---

## ✨ Features

- **Native C++20 Coroutines**: Full `co_await` syntax eliminating callback hell while preserving Workflow's event-driven concurrency.
- **Typed Parameters and Results** bind values with variadic request arguments and read them through `ckpg::rows`, `ckpg::one`, `ckpg::scalar<T>`, and `ckpg::as_optional<T>`.
- **Native Result Access** exposes the owning `PostgresResult`, including query status, cursor metadata, and checked cell conversions.
- **Fixed Session Tracking**: `PostgresConnection` exposes upstream transaction state including `in_transaction()`, `is_transaction_failed()`, and `outcome_unknown()`. Disconnect explicitly to reset continuity before reusing a failed or uncertain session.
---

## 📦 Dependencies

Built with [xmake](https://xmake.io/) and relies on:

- [workflow](https://github.com/sogou/workflow): High-performance asynchronous parallel framework.
- [coke](https://github.com/kedixa/coke): C++20 coroutine wrapper for Workflow tasks.
- [wf-postgres](https://github.com/tenire/wf-postgres): Asynchronous PostgreSQL wire protocol client.
- **OpenSSL**: Secure STARTTLS and authentication cryptography.

---

## 🚀 Quick Start

### 1. Project Integration

Add `coke-postgres` to your `xmake.lua`:

```lua
-- xmake.lua
package("coke_postgres")
    add_deps("coke", "wf_postgres")
    add_urls("https://github.com/tenire/coke-postgres.git")
    on_install("linux", "macosx", function (package)
        import("package.tools.xmake").install(package)
    end)
package_end()

add_requires("coke_postgres")

target("my_app")
    set_kind("binary")
    set_languages("cxx20")
    add_files("src/*.cc")
    add_packages("coke_postgres")
```

### 2. Build and Test Locally

```bash
# Build static library
xmake f -c -y
xmake

# Build tutorials and test suite
xmake f --tutorial=y --tests=y
xmake

# Run unit and integration tests
xmake run test_postgres

# Run parameterized query and transaction tutorial
xmake run tutorial_params
```

---

## 💡 Code Examples

### 3. Basic Query

Use `PostgresClient` for stateless queries. `ckpg::scalar<T>` reads a result with exactly one row and one column.

```cpp
#include <cassert>
#include <cstdint>
#include <exception>
#include <iostream>
#include <optional>
#include <string>

#include "ckpg/postgres.h"
#include "coke/wait.h"

coke::Task<int> hello_postgres(const std::string &database_url) {
    ckpg::PostgresClient cli(database_url);
    try {
        auto greeting = ckpg::scalar<std::string>(
            co_await cli.request("SELECT 'Hello, PostgreSQL!' AS greeting;"));
        std::cout << greeting << "\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << "\n";
        co_return 1;
    }
    co_return 0;
}
```

### 4. Parameterized Query

Bind values, including untrusted input, to `$1`, `$2`, and subsequent placeholders using variadic arguments. Save the awaited result in a local variable and iterate through `ckpg::rows(result)`. Use `ckpg::as_optional<T>` for a column that can contain SQL NULL.

```cpp
coke::Task<int> query_users(ckpg::PostgresClient &cli) {
    try {
        auto result = co_await cli.request(
            "SELECT id, username, is_active, score FROM users "
            "WHERE id = $1 AND role = $2 AND is_active = $3;",
            1001, "admin", true);
        for (auto row : ckpg::rows(result)) {
            auto field = row.begin();
            auto id = (*field++).as<std::int32_t>();
            auto username = (*field++).as<std::string>();
            auto active = (*field++).as<bool>();
            auto score = ckpg::as_optional<double>(*field);
            std::cout << "User: " << id << ", " << username
                      << ", active=" << (active ? "true" : "false") << ", score=";
            if (score)
                std::cout << *score;
            else
                std::cout << "NULL";
            std::cout << "\n";
        }
    } catch (const std::exception &error) {
        std::cerr << error.what() << "\n";
        co_return 1;
    }
    co_return 0;
}
```

### 5. Single Row and Nullable Scalar

`ckpg::one` requires exactly one row. With an lvalue result, including a const result, it returns a borrowed `ckpg::PostgresRowView`. With an rvalue result, it returns an owning `ckpg::PostgresRow` that can outlive the result. Use `ckpg::scalar<std::optional<T>>` when the single cell may be SQL NULL.

```cpp
// Inside a coroutine with a PostgresClient named cli.
const auto result = co_await cli.request("SELECT $1 AS id, $2 AS name;", 1001, "Alice");
auto row = ckpg::one(result);
std::cout << row[0].as<std::int32_t>() << " " << row[1].as<std::string>() << "\n";

auto owned_row = ckpg::one(co_await cli.request("SELECT $1 AS id, $2 AS name;", 1002, "Bob"));
std::cout << owned_row[0].as<std::int32_t>() << " " << owned_row[1].as<std::string>() << "\n";

auto high_score = ckpg::scalar<std::optional<double>>(
    co_await cli.request("SELECT max(score) FROM users WHERE role = $1;", "admin"));
```

### 6. Transaction Session

Use `PostgresConnection` for transactions, temporary tables, and other connection-scoped operations. Each awaited result reports transport or server errors through its native `status()`.

```cpp
coke::Task<int> transfer_funds(const ckpg::PostgresClientParams &params, int from_id, int to_id, double amount) {
    ckpg::PostgresConnection conn(params);

    auto begin = co_await conn.request("BEGIN;");
    if (!begin.status().ok()) {
        std::cerr << begin.status().to_string() << "\n";
        co_return 1;
    }
    assert(conn.in_transaction());

    auto debit = co_await conn.request("UPDATE accounts SET balance = balance - $1 WHERE id = $2;", amount, from_id);
    if (!debit.status().ok()) {
        std::cerr << debit.status().to_string() << "\n";
        auto reset = co_await conn.disconnect();
        if (!reset.status().ok()) std::cerr << reset.status().to_string() << "\n";
        co_return 1;
    }
    auto credit = co_await conn.request("UPDATE accounts SET balance = balance + $1 WHERE id = $2;", amount, to_id);
    if (!credit.status().ok()) {
        std::cerr << credit.status().to_string() << "\n";
        auto reset = co_await conn.disconnect();
        if (!reset.status().ok()) std::cerr << reset.status().to_string() << "\n";
        co_return 1;
    }

    auto commit = co_await conn.request("COMMIT;");
    if (!commit.status().ok()) {
        std::cerr << commit.status().to_string() << "\n";
        co_return 1;
    }
    auto disconnected = co_await conn.disconnect();
    if (!disconnected.status().ok()) {
        std::cerr << disconnected.status().to_string() << "\n";
        co_return 1;
    }
    co_return 0;
}
```

---

## ⚠️ Lifetime & Safety Rules

- `ckpg::rows(result)` takes an lvalue and lazily yields `ckpg::PostgresRowView` objects by value in a single pass. Copies of a row view stay valid after the iterator advances or is destroyed. Keep the result alive, unchanged, and in place while using borrowed rows or cells from `rows`, `one`, or a native cursor. Cell views into an owning `PostgresRow` similarly borrow from that row.
- Indexing a `PostgresRowView` with `row[i]` or `row.at(i)` scans the preceding `i` fields. Repeated indexing across all fields takes quadratic time in the number of columns. Use `for (auto cell : row)` to visit all fields in one linear pass.
- `rows`, `one`, and `scalar` read the first result set and throw `std::runtime_error` for query or fetch failures. `one` and `scalar` throw `std::length_error` when the result has the wrong number of rows or, for `scalar`, columns.
- `as<T>()` and `scalar<T>()` throw `std::invalid_argument` on SQL NULL or an invalid conversion. `as_optional<T>()` and `scalar<std::optional<T>>()` return `std::nullopt` for SQL NULL and throw `std::invalid_argument` for invalid conversions.
- For native access, check `result.status()` and then use `result.cursor()`. The cursor and its cell views borrow the result. Check `ckpg::PostgresFetch::Error` or `cursor.failed()` when fetching, and use `try_get(out)` for checked conversion without exceptions or `value_or(fallback)` for a NULL-only default. The CLI uses the cursor to read the command tag. [CLI example](tutorial/postgres_cli.cc)
- Complete all operations from a `PostgresConnection` before destroying it. Inspect `in_transaction()`, `is_transaction_failed()`, and `outcome_unknown()` to determine session state. Use and check `disconnect()` to reset a failed or uncertain session before reusing it. Determine whether an interrupted operation took effect before retrying it.

---

## 📜 License

Licensed under the same Apache 2.0 license as Coke and Workflow.
