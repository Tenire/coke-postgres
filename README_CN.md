# coke-postgres

[English](README.md) | 简体中文

**coke-postgres** 是 [wf-postgres](https://github.com/tenire/wf-postgres) 的 C++20 协程包装器，基于 [coke](https://github.com/kedixa/coke) 开发。

它提供了一层高性能、类型安全且内存安全的协程接口封装，使开发者能够使用 `co_await` 进行异步 PostgreSQL 操作，原生支持参数化查询与连接会话/事务生命周期管理。

---

## ✨ 核心特性 (Features)

- **C++20 原生协程支持**：基于 `coke` 协程体系，完全废除回调地狱，支持原生 `co_await` 异步调用。
- **类型化参数与结果**支持通过可变参数绑定值，并通过 `ckpg::rows`、`ckpg::one`、`ckpg::scalar<T>` 和 `ckpg::as_optional<T>` 读取结果。
- **原生结果访问**提供拥有响应数据的 `PostgresResult`，可读取查询状态和游标元数据，也可对单元格执行带检查的转换。
- **固定会话状态**：`PostgresConnection` 暴露上游事务状态，包括 `in_transaction()`、`is_transaction_failed()` 和 `outcome_unknown()`。失败或结果未知的会话需显式 disconnect 重置后再复用。
---

## 📦 依赖组件 (Dependencies)

本项目使用 [xmake](https://xmake.io/) 作为默认构建系统，依赖以下核心组件：

- [workflow](https://github.com/sogou/workflow)：搜狗开源的 C++ 底层异步调度与网络通信框架。
- [coke](https://github.com/kedixa/coke)：针对 workflow 的 C++20 协程封装，提供对原生的 `co_await` 支持。
- [wf-postgres](https://github.com/tenire/wf-postgres)：基于 workflow 纯异步生态完整实现的 PostgreSQL 协议插件。
- **OpenSSL**：用于保障底层的 TLS 加密通信握手。

---

## 🚀 快速上手 (Quick Start)

### 1. 在项目中使用 / Integration

如果您的主项目使用 Xmake，建议通过 `package()` 直接引入本仓库：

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

### 2. 本地编译与测试 / Local Build & Test

```bash
# 默认构建静态库
xmake f -c -y
xmake

# 开启教程和测试的构建
xmake f --tutorial=y --tests=y
xmake

# 运行全套单元测试与离线校验
xmake run test_postgres

# 运行规范示例
xmake run tutorial_params
```

---

## 💡 代码示例 (Code Examples)

### 3. 基础查询示例 (Basic Query)

独立查询可直接使用 `PostgresClient`。`ckpg::scalar<T>` 读取恰好一行一列的结果。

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

### 4. 参数化查询 (Parameterized Query)

将值（包括不可信的输入）作为可变参数绑定到 `$1`、`$2` 等占位符。将查询结果保存在局部变量中，再通过 `ckpg::rows(result)` 遍历。可能包含 SQL NULL 的列可使用 `ckpg::as_optional<T>` 读取。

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

### 5. 单行与可空标量 (Single Row and Nullable Scalar)

`ckpg::one` 要求结果恰好包含一行。传入左值（包括 `const` 左值）时，返回借用结果数据的 `ckpg::PostgresRowView`。传入右值时，返回拥有自身数据的 `ckpg::PostgresRow`，可在原结果销毁后继续使用。唯一的单元格可能为 SQL NULL 时，使用 `ckpg::scalar<std::optional<T>>`。

```cpp
// 在已创建 PostgresClient cli 的协程中使用。
const auto result = co_await cli.request("SELECT $1 AS id, $2 AS name;", 1001, "Alice");
auto row = ckpg::one(result);
std::cout << row[0].as<std::int32_t>() << " " << row[1].as<std::string>() << "\n";

auto owned_row = ckpg::one(co_await cli.request("SELECT $1 AS id, $2 AS name;", 1002, "Bob"));
std::cout << owned_row[0].as<std::int32_t>() << " " << owned_row[1].as<std::string>() << "\n";

auto high_score = ckpg::scalar<std::optional<double>>(
    co_await cli.request("SELECT max(score) FROM users WHERE role = $1;", "admin"));
```

### 6. 事务级会话 (Transaction Session)

事务、临时表等连接级操作使用 `PostgresConnection`。每个 `co_await` 得到的结果都通过原生 `status()` 报告传输或服务端错误。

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

## ⚠️ 生命周期与安全性说明 (Lifetime & Safety)

- `ckpg::rows(result)` 接收左值，按需逐行返回 `ckpg::PostgresRowView` 值，支持单遍迭代。迭代器前进或销毁后，已复制的行视图仍然有效。使用 `rows`、`one` 或原生游标返回的借用行或单元格时，应保留结果对象，且避免移动或修改它。通过拥有数据的 `PostgresRow` 取得的单元格视图同样借用该行的数据。
- 通过 `row[i]` 或 `row.at(i)` 访问 `PostgresRowView` 的列时，需要扫描前面的 `i` 列。逐列使用索引的耗时随列数呈平方增长。使用 `for (auto cell : row)` 可在线性时间内遍历所有列。
- `rows`、`one` 和 `scalar` 读取第一个结果集，查询或读取失败时抛出 `std::runtime_error`。`one` 和 `scalar` 在行数不符时抛出 `std::length_error`，`scalar` 也会在列数不符时抛出此异常。
- `as<T>()` 和 `scalar<T>()` 遇到 SQL NULL 或转换失败时抛出 `std::invalid_argument`。`as_optional<T>()` 和 `scalar<std::optional<T>>()` 遇到 SQL NULL 时返回 `std::nullopt`，转换失败时抛出 `std::invalid_argument`。
- 使用原生接口时，先检查 `result.status()`，再使用 `result.cursor()`。游标及其单元格视图借用结果对象。读取时检查 `ckpg::PostgresFetch::Error` 或 `cursor.failed()`。`try_get(out)` 通过返回值报告转换是否成功，`value_or(fallback)` 仅为 NULL 提供默认值。CLI 通过游标读取命令标签。[CLI 示例](tutorial/postgres_cli.cc)
- 在 `PostgresConnection` 析构前完成该连接上的所有操作。通过 `in_transaction()`、`is_transaction_failed()` 和 `outcome_unknown()` 判断会话状态。复用失败或状态未知的会话前，应执行并检查 `disconnect()` 以重置连接。重试中断的操作前，先确认原操作是否已生效。

---

## 📜 许可证 (License)

本项目采用与 Coke / Workflow 一致的开源协议发行。
