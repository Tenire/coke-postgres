#include <iostream>
#include <string>

#include "ckpg/postgres.h"
#include "coke/wait.h"
#include "coke/global.h"

coke::Task<> run(const ckpg::PostgresClientParams &params)
{
    ckpg::PostgresClient cli(params);

    std::string sql;
    while (std::getline(std::cin, sql)) {
        if (sql == "quit" || sql == "\\q")
            break;

        auto result = co_await cli.request(sql);
        if (!result.status().ok()) {
            std::cerr << "Query failed: " << result.status().to_string() << "\n";
            continue;
        }

        // The native cursor also exposes the command tag after fetching.
        auto cursor = result.cursor();
        ckpg::PostgresRowView row;
        int row_count = 0;
        ckpg::PostgresFetch fetch;
        while ((fetch = cursor.fetch_row(row)) == ckpg::PostgresFetch::Row) {
            auto remaining = row.size();
            for (auto cell : row) {
                if (cell.is_null()) {
                    std::cout << "NULL";
                } else {
                    std::string value;
                    if (!cell.try_get(value)) {
                        std::cerr << "Invalid text value in result row\n";
                        break;
                    }
                    std::cout << value;
                }
                if (--remaining != 0) std::cout << "\t|\t";
            }
            std::cout << "\n";
            row_count++;
        }
        if (fetch == ckpg::PostgresFetch::Error || cursor.failed()) {
            std::cerr << "Invalid result data\n";
            continue;
        }
        if (!cursor.get_command_tag().empty()) {
            std::cout << cursor.get_command_tag() << " (" << row_count << " rows)\n";
        } else {
            std::cout << "(" << row_count << " rows)\n";
        }
    }
}

int main(int argc, char **argv)
{
    ckpg::PostgresClientParams params;
    
    // minimal parse: host port dbname user pass
    if (argc >= 2) params.host = argv[1];
    if (argc >= 3) params.port = std::stoi(argv[2]);
    if (argc >= 4) params.dbname = argv[3];
    if (argc >= 5) params.username = argv[4];
    if (argc >= 6) params.password = argv[5];

    coke::sync_wait(run(params));
    return 0;
}
