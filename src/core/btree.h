#pragma once

#include <functional>
#include <optional>

#include "record.h"
#include "storage.h"

namespace tq {

// B+tree pages (4 KiB):
//   [0] type  [1..2] cell count  [3..6] right child (interior) or next leaf (leaf)  [7..8] reserved
//   [9..] u16 cell offsets, then the cells.
// Table trees are keyed by a 64-bit rowid and hold records; index trees hold encoded keys that end with the rowid.
enum class PageType : std::uint8_t { TableLeaf = 1, TableInterior = 2, IndexLeaf = 3, IndexInterior = 4, Free = 0xFF, Overflow = 0xFE };
enum class TreeKind { Table, Index };

constexpr std::size_t kMaxInline = 1024;    // payload bytes kept in a leaf cell before spilling to overflow pages
constexpr std::size_t kMaxIndexKey = 1024;  // larger index keys are rejected

struct TreeStats {
    int depth = 0;
    std::uint32_t leaves = 0;
    std::uint32_t interior = 0;
    std::uint32_t overflow = 0;
    std::uint64_t cells = 0;
    std::uint64_t usedBytes = 0;  // bytes used in leaf pages
    [[nodiscard]] double leafFill() const {
        return leaves == 0 ? 0.0 : static_cast<double>(usedBytes) / (static_cast<double>(leaves) * kPageSize);
    }
};

class BTree {
public:
    BTree(Txn& txn, PageNo root, TreeKind kind) : txn_(txn), root_(root), kind_(kind) {}
    static PageNo create(Txn& txn, TreeKind kind);

    // Table trees.
    bool insert(std::int64_t rowid, const Bytes& payload, bool replace = false);
    bool erase(std::int64_t rowid);
    std::optional<Bytes> find(std::int64_t rowid);
    std::optional<std::int64_t> maxRowid();

    // Index trees.
    bool insertKey(const Bytes& key);
    bool eraseKey(const Bytes& key);
    bool containsPrefix(const Bytes& prefix);  // any key whose first values equal prefix's values

    void clear();    // removes every entry but keeps the root page
    void destroy();  // frees every page including the root
    TreeStats stats();
    double estimateEntries();  // cheap estimate from the leftmost path (no full scan)
    // Calls fn(pgno, type, usedBytes) for every page reachable from the root.
    void visit(const std::function<void(PageNo, PageType, std::size_t)>& fn);

    [[nodiscard]] PageNo root() const { return root_; }
    [[nodiscard]] TreeKind kind() const { return kind_; }

    struct Cell;
    struct Node;

private:
    Node load(PageNo pgno);
    void store(PageNo pgno, const Node& node);
    bool insertCell(Cell cell, bool replace);
    bool insertInPlace(PageNo pgno, std::size_t pos, const Bytes& cellBytes);
    void removeInPlace(PageNo pgno, std::size_t pos);
    void freeOverflow(std::uint32_t head);
    std::uint32_t writeOverflow(const Bytes& payload, std::size_t from);
    void freeSubtree(PageNo pgno, bool keepRoot);
    std::optional<std::int64_t> maxIn(PageNo pgno);
    void visitPage(PageNo pgno, int depth, TreeStats* stats, const std::function<void(PageNo, PageType, std::size_t)>* fn);

    Txn& txn_;
    PageNo root_;
    TreeKind kind_;
};

class Cursor {
public:
    Cursor(Txn& txn, PageNo root, TreeKind kind) : txn_(txn), root_(root), kind_(kind) {}
    void first();
    void seekRowid(std::int64_t rowid);                  // first entry with rowid >= value
    void seekKey(const Bytes& key, bool after = false);  // first key >= key (or > key) comparing key's values only
    [[nodiscard]] bool valid() const { return valid_; }
    void next();
    [[nodiscard]] std::int64_t rowid() const;
    [[nodiscard]] Bytes payload() const;  // table trees (follows overflow pages)
    [[nodiscard]] Bytes key() const;      // index trees
    [[nodiscard]] std::uint64_t steps() const { return steps_; }

private:
    void descend(const std::function<std::size_t(const std::uint8_t* page, std::size_t n, bool leaf)>& choose);
    void settle();
    Txn& txn_;
    PageNo root_;
    TreeKind kind_;
    Page leaf_;
    std::size_t idx_ = 0;
    bool valid_ = false;
    std::uint64_t steps_ = 0;
};

}  // namespace tq
