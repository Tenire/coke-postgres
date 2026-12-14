#ifndef CKPG_POSTGRES_CLIENT_H
#define CKPG_POSTGRES_CLIENT_H

#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <functional>
#include <type_traits>
#include "coke/basic_awaiter.h"
#include "coke/global.h"
#include "workflow/URIParser.h"
#include "WFPostgresClient.h"

namespace ckpg {

using PostgresRequest = wfpg::protocol::PostgresRequest;
using PostgresResponse = wfpg::protocol::PostgresResponse;
using PostgresParameter = wfpg::protocol::PostgresParameter;
using PostgresStatus = wfpg::PostgresStatus;
using PostgresValue = wfpg::PostgresValue;
using PostgresResult = wfpg::protocol::PostgresResult;
using PostgresResultCursor = wfpg::protocol::PostgresResultCursor;
using PostgresCellView = wfpg::protocol::PostgresCellView;
using PostgresRow = wfpg::protocol::PostgresRow;
using PostgresRowView = wfpg::protocol::PostgresRowView;
using PostgresArray = wfpg::protocol::PostgresArray;
using PostgresFetch = wfpg::protocol::PostgresFetch;

class PostgresAwaiter : public coke::BasicAwaiter<PostgresResult> {
public:
    explicit PostgresAwaiter(wfpg::WFPostgresTask *task) {
        if (!task) {
            PostgresResult res{PostgresStatus::from_transport_error(coke::STATE_SYS_ERROR, 0)};
            this->emplace_result(std::move(res));
            return;
        }

        task->set_callback([info = this->get_info()](wfpg::WFPostgresTask *t) {
            auto *awaiter = info->get_awaiter<PostgresAwaiter>();
            if (awaiter) {
                PostgresResult res{*t};
                awaiter->emplace_result(std::move(res));
                awaiter->done();
            }
        });
        set_task(task);
    }
};

struct PostgresClientParams {
    int retry_max = 0;
    int send_timeout = -1;
    int receive_timeout = -1;
    int keep_alive_timeout = 60 * 1000;

    bool use_ssl = false;
    int port = 5432;
    std::string host;
    std::string username;
    std::string password;
    std::string dbname;
    std::string application_name;

    static PostgresClientParams from_url(std::string_view url);
};

class PostgresClient {
public:
    using ReqType = PostgresRequest;
    using RespType = PostgresResponse;
    using AwaiterType = PostgresAwaiter;

    explicit PostgresClient(const PostgresClientParams &params);
    explicit PostgresClient(std::string_view url);
    PostgresClient(std::string_view url, const PostgresClientParams &defaults);
    virtual ~PostgresClient() = default;
    PostgresClientParams get_params() const { return params; }

    virtual AwaiterType request(const std::string &query);
    virtual AwaiterType request(const std::string &query,
                                const std::vector<PostgresParameter> &params);

    template <typename T, typename... Args,
              typename = typename std::enable_if<!std::is_convertible<typename std::decay<T>::type, std::vector<PostgresParameter>>::value>::type>
    AwaiterType request(const std::string &query, const T &first, const Args &...rest) {
        return request(query, wfpg::bind_params(first, rest...));
    }

protected:
    PostgresClient(const PostgresClientParams &params,
                   bool unique_conn,
                   std::size_t conn_id);

protected:
    bool unique_conn;
    bool valid_uri{false};
    std::size_t conn_id;
    PostgresClientParams params;

    std::string url;
    ParsedURI uri;
};

/**
 * Logical PostgreSQL connection.
 *
 * The object owns a logical transaction routing id. All awaiters created from
 * this connection must complete before the connection is destroyed.
 */
class PostgresConnection : public PostgresClient {
public:
    explicit PostgresConnection(const PostgresClientParams &params);
    explicit PostgresConnection(std::string_view url);
    PostgresConnection(std::string_view url, const PostgresClientParams &defaults);
    ~PostgresConnection() override;

    PostgresConnection(const PostgresConnection&) = delete;
    PostgresConnection& operator=(const PostgresConnection&) = delete;
    PostgresConnection(PostgresConnection&&) = delete;
    PostgresConnection& operator=(PostgresConnection&&) = delete;

    AwaiterType request(const std::string &query) override;
    AwaiterType request(const std::string &query,
                        const std::vector<PostgresParameter> &params) override;

    template <typename T, typename... Args,
              typename = typename std::enable_if<!std::is_convertible<typename std::decay<T>::type, std::vector<PostgresParameter>>::value>::type>
    AwaiterType request(const std::string &query, const T &first, const Args &...rest) {
        return request(query, wfpg::bind_params(first, rest...));
    }

    AwaiterType disconnect();
    AwaiterType cancel();

    char get_last_transaction_state() const;
    bool in_transaction() const;
    bool is_transaction_failed() const;
    bool outcome_unknown() const;
    wfpg::protocol::PostgresError get_transaction_error() const;
    int32_t get_backend_pid() const;
    std::string get_backend_secret_data() const;

private:
    static std::size_t acquire_conn_id();
    static void release_conn_id(std::size_t conn_id);

    std::unique_ptr<wfpg::WFPostgresConnection> conn_;
};

} // namespace ckpg

#endif
