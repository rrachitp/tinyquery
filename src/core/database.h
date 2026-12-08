#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "catalog.h"
#include "exec.h"
#include "storage.h"

namespace tq {

struct Result {
    enum class Kind { Query, Change, Schema, Transaction, Explain, Other };
    Kind kind = Kind::Other;
    std::vector<std::string> columns;
    std::vector<Row> rows;
    std::int64_t changes = 0;
    std::string message;
    std::optional<PlanNode> plan;
    bool analyzed = false;
    double ms = 0;
    std::uint64_t rowsRead = 0;
};

struct TableSummary {
    std::string name;
    std::string kind;  // table, view, index
    std::string table;
    std::string sql;
    std::uint64_t entries = 0;
    TreeStats tree;
};

struct PageInfo {
    PageType type = PageType::Free;
    std::string owner;  // table/index name, "schema", "header", "free"
    double fill = 0;
};

// One connection to a database file. Several connections to the same path share the storage
// (and its WAL), so readers keep a consistent snapshot while a writer commits.
class Database {
public:
    static std::unique_ptr<Database> open(const std::string& path, Vfs& vfs = OsVfs::instance());
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    Result execute(std::string_view sql);
    std::vector<Result> executeScript(std::string_view script);  // stops at the first error (throws)

    [[nodiscard]] bool inTransaction() const { return txn_ != nullptr; }
    void interrupt() { interrupt_.store(true); }
    Storage& storage() { return *storage_; }
    std::vector<TableSummary> schema(bool withStats);
    std::vector<PageInfo> pageMap();
    std::vector<std::string> tableNames();
    std::vector<std::string> columnNames(const std::string& table);
    // Releases cached shared storage when no connection uses it (tests).
    static void dropSharedStorage();

private:
    explicit Database(std::shared_ptr<Storage> storage);
    Result run(const struct Statement& st);
    void writeStatement(const std::function<void(Txn&)>& body);

    std::shared_ptr<Storage> storage_;
    std::unique_ptr<Txn> txn_;  // explicit transaction (BEGIN ... COMMIT)
    Catalog catalog_;
    std::atomic<bool> interrupt_{false};
};

}  // namespace tq
