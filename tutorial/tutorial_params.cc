#include <cstdint>
#include <exception>
#include <iostream>
#include <string>

#include "ckpg/postgres.h"
#include "coke/wait.h"

// Demonstrates canonical parameterized queries with automatic type binding
coke::Task<int> demo_parameterized_query(const ckpg::PostgresClientParams &params) {
    ckpg::PostgresClient cli(params);

    std::cout << "--- Demo 1: Parameterized Query ---\n";
    // The argument types supply the PostgreSQL types for $1 through $4.
    try {
        const auto result = co_await cli.request(
            "SELECT $1 AS id, $2 AS name, $3 AS active, $4 AS score;",
            1001, "Alice", true, 98.5);
        auto row = ckpg::one(result);
        auto field = row.begin();
        auto id = (*field++).as<std::int32_t>();
        auto name = (*field++).as<std::string>();
        auto active = (*field++).as<bool>();
        auto score = (*field).as<double>();
        std::cout << "Row: id=" << id
                  << ", name=" << name
                  << ", active=" << (active ? "true" : "false")
                  << ", score=" << score << "\n";
    } catch (const std::exception &error) {
        std::cerr << "Query failed: " << error.what() << "\n";
        co_return 1;
    }
    co_return 0;
}

// Demonstrates safe transaction management with PostgresConnection
coke::Task<int> demo_transaction(const ckpg::PostgresClientParams &params) {
    std::cout << "--- Demo 2: Transaction Session ---\n";
    ckpg::PostgresConnection conn(params);

    // 1. Begin transaction
    auto begin_result = co_await conn.request("BEGIN;");
    if (!begin_result.status().ok()) {
        std::cerr << "BEGIN failed: " << begin_result.status().to_string() << "\n";
        co_return 1;
    }
    std::cout << "In transaction? " << (conn.in_transaction() ? "yes" : "no") << "\n";

    auto table_result = co_await conn.request("CREATE TEMP TABLE ckpg_demo_users (id int, name text);");
    if (!table_result.status().ok()) {
        std::cerr << "CREATE TABLE failed: " << table_result.status().to_string() << "\n";
        auto reset_result = co_await conn.disconnect();
        if (!reset_result.status().ok())
            std::cerr << "disconnect failed: " << reset_result.status().to_string() << "\n";
        co_return 1;
    }
    auto first_insert = co_await conn.request("INSERT INTO ckpg_demo_users VALUES ($1, $2);", 1, "Bob");
    if (!first_insert.status().ok()) {
        std::cerr << "INSERT failed: " << first_insert.status().to_string() << "\n";
        auto reset_result = co_await conn.disconnect();
        if (!reset_result.status().ok())
            std::cerr << "disconnect failed: " << reset_result.status().to_string() << "\n";
        co_return 1;
    }
    auto second_insert = co_await conn.request("INSERT INTO ckpg_demo_users VALUES ($1, $2);", 2, "Charlie");
    if (!second_insert.status().ok()) {
        std::cerr << "INSERT failed: " << second_insert.status().to_string() << "\n";
        auto reset_result = co_await conn.disconnect();
        if (!reset_result.status().ok())
            std::cerr << "disconnect failed: " << reset_result.status().to_string() << "\n";
        co_return 1;
    }

    bool success = true;
    try {
        auto select_result = co_await conn.request("SELECT id, name FROM ckpg_demo_users ORDER BY id;");
        for (auto row : ckpg::rows(select_result)) {
            auto field = row.begin();
            auto id = (*field++).as<std::int32_t>();
            auto name = (*field).as<std::string>();
            std::cout << "User #" << id << ": " << name << "\n";
        }
    } catch (const std::exception &error) {
        std::cerr << "SELECT failed: " << error.what() << "\n";
        success = false;
    }

    if (success) {
        auto commit_result = co_await conn.request("COMMIT;");
        success = commit_result.status().ok();
        if (success)
            std::cout << "After commit, in transaction? " << (conn.in_transaction() ? "yes" : "no") << "\n";
        else
            std::cerr << "COMMIT failed: " << commit_result.status().to_string() << "\n";
    }

    auto disconnect_result = co_await conn.disconnect();
    if (!disconnect_result.status().ok()) {
        std::cerr << "disconnect failed: " << disconnect_result.status().to_string() << "\n";
        co_return 1;
    }

    co_return success ? 0 : 1;
}

int main(int argc, char **argv) {
    ckpg::PostgresClientParams params;
    params.host = "127.0.0.1";
    params.port = 5432;
    params.dbname = "mapauth";
    params.username = "mapauth";
    params.password = "your_password";

    if (argc >= 2) params.host = argv[1];
    if (argc >= 3) params.port = std::stoi(argv[2]);
    if (argc >= 4) params.dbname = argv[3];
    if (argc >= 5) params.username = argv[4];
    if (argc >= 6) params.password = argv[5];

    int ret = coke::sync_wait(demo_parameterized_query(params));
    if (ret != 0) return ret;

    return coke::sync_wait(demo_transaction(params));
}
