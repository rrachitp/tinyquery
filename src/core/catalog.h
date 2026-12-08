#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "ast.h"
#include "storage.h"
#include "value.h"

namespace tq {

struct Column {
    std::string name;
    std::string type;
    Affinity affinity = Affinity::Blob;
    bool notNull = false;
    bool primaryKey = false;
    ExprPtr defaultValue;
};

struct IndexInfo {
    std::string name;
    std::string table;
    std::vector<int> columns;
    bool unique = false;
    bool automatic = false;  // created for PRIMARY KEY / UNIQUE constraints
    PageNo root = 0;
    std::string sql;
    // From ANALYZE: average number of rows that share the first k+1 key columns.
    std::vector<double> avgRowsPerKey;
};

struct TableInfo {
    std::string name;
    std::vector<Column> columns;
    PageNo root = 0;
    int rowidAlias = -1;  // INTEGER PRIMARY KEY column
    std::vector<std::shared_ptr<IndexInfo>> indexes;
    std::string sql;
    double analyzedRows = -1;  // from ANALYZE, -1 when unknown
    [[nodiscard]] int find(std::string_view column) const;
};

struct ViewInfo {
    std::string name;
    SelectPtr select;
    std::vector<std::string> columns;
    std::string sql;
};

std::string lower(std::string_view s);

// In-memory copy of the schema table (page 2), reloaded when the schema cookie changes.
class Catalog {
public:
    void load(class Txn& txn);
    [[nodiscard]] std::uint32_t cookie() const { return cookie_; }
    std::shared_ptr<TableInfo> table(std::string_view name) const;
    std::shared_ptr<IndexInfo> index(std::string_view name) const;
    std::shared_ptr<ViewInfo> view(std::string_view name) const;
    [[nodiscard]] const std::map<std::string, std::shared_ptr<TableInfo>>& tables() const { return tables_; }
    [[nodiscard]] const std::map<std::string, std::shared_ptr<ViewInfo>>& views() const { return views_; }
    [[nodiscard]] const std::map<std::string, std::shared_ptr<IndexInfo>>& indexes() const { return indexes_; }

    // Schema table rows: (type, name, tbl_name, rootpage, sql)
    static void addEntry(Txn& txn, const std::string& type, const std::string& name, const std::string& table, PageNo root,
                         const std::string& sql);
    static void removeEntries(Txn& txn, const std::string& name, bool includeIndexesOfTable);
    static void setRoot(Txn& txn, const std::string& name, PageNo root);
    static void bumpCookie(Txn& txn);

private:
    std::map<std::string, std::shared_ptr<TableInfo>> tables_;
    std::map<std::string, std::shared_ptr<IndexInfo>> indexes_;
    std::map<std::string, std::shared_ptr<ViewInfo>> views_;
    std::uint32_t cookie_ = UINT32_MAX;
};

}  // namespace tq
