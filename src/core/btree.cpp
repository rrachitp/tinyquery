#include "btree.h"

#include <algorithm>
#include <cstring>

namespace tq {

namespace {

constexpr std::size_t kHeader = 9;
constexpr std::size_t kOverflowData = kPageSize - 4;

bool isLeaf(std::uint8_t type) {
    return type == static_cast<std::uint8_t>(PageType::TableLeaf) || type == static_cast<std::uint8_t>(PageType::IndexLeaf);
}

std::size_t cellCount(const std::uint8_t* p) {
    return get16(p + 1);
}

const std::uint8_t* cellPtr(const std::uint8_t* p, std::size_t i) {
    return p + get16(p + kHeader + 2 * i);
}

const std::uint8_t* pageEnd(const std::uint8_t* p) {
    return p + kPageSize;
}

std::int64_t tableKeyAt(const std::uint8_t* p, std::size_t i, bool leaf) {
    const std::uint8_t* c = cellPtr(p, i);
    if (!leaf) c += 4;
    return unzigzag(getVarint(c, pageEnd(p)));
}

std::uint32_t childAt(const std::uint8_t* p, std::size_t i) {
    return get32(cellPtr(p, i));
}

std::pair<const std::uint8_t*, std::size_t> indexKeyAt(const std::uint8_t* p, std::size_t i, bool leaf) {
    const std::uint8_t* c = cellPtr(p, i);
    if (!leaf) c += 4;
    const auto len = static_cast<std::size_t>(getVarint(c, pageEnd(p)));
    return {c, len};
}

std::size_t keyValueCount(const Bytes& key) {
    const std::uint8_t* p = key.data();
    return static_cast<std::size_t>(getVarint(p, key.data() + key.size()));
}

}  // namespace

struct BTree::Cell {
    std::int64_t rowid = 0;
    Bytes data;  // index key, or the inline part of a table payload
    std::uint64_t total = 0;
    std::uint32_t overflow = 0;
    std::uint32_t child = 0;
};

struct BTree::Node {
    std::uint8_t type = 0;
    std::uint32_t right = 0;
    std::vector<Cell> cells;
    [[nodiscard]] bool leaf() const { return isLeaf(type); }
};

namespace {

Bytes cellBytes(const BTree::Cell& c, std::uint8_t type);  // NOLINT(readability-redundant-declaration)

}  // namespace

PageNo BTree::create(Txn& txn, TreeKind kind) {
    const PageNo pgno = txn.allocate();
    auto& p = txn.modify(pgno);
    p[0] = static_cast<std::uint8_t>(kind == TreeKind::Table ? PageType::TableLeaf : PageType::IndexLeaf);
    return pgno;
}

BTree::Node BTree::load(PageNo pgno) {
    const auto page = txn_.read(pgno);
    const std::uint8_t* p = page->data();
    Node n;
    n.type = p[0];
    if (n.type < 1 || n.type > 4) throw StorageError("corrupt b-tree page " + std::to_string(pgno));
    n.right = get32(p + 3);
    const auto count = cellCount(p);
    n.cells.reserve(count + 1);
    const bool leaf = n.leaf();
    const bool table = n.type <= 2;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* c = cellPtr(p, i);
        Cell cell;
        if (!leaf) {
            cell.child = get32(c);
            c += 4;
        }
        if (table) {
            cell.rowid = unzigzag(getVarint(c, pageEnd(p)));
            if (leaf) {
                cell.total = getVarint(c, pageEnd(p));
                const auto local = static_cast<std::size_t>(std::min<std::uint64_t>(cell.total, kMaxInline));
                cell.data.assign(c, c + local);
                c += local;
                if (cell.total > kMaxInline) cell.overflow = get32(c);
            }
        } else {
            const auto len = static_cast<std::size_t>(getVarint(c, pageEnd(p)));
            cell.data.assign(c, c + len);
        }
        n.cells.push_back(std::move(cell));
    }
    return n;
}

namespace {

std::size_t varintLen(std::uint64_t v) {
    std::size_t n = 1;
    while (v >= 0x80) {
        v >>= 7;
        ++n;
    }
    return n;
}

std::size_t cellSize(const BTree::Cell& c, std::uint8_t type) {
    std::size_t n = isLeaf(type) ? 0 : 4;
    if (type <= 2) {
        n += varintLen(zigzag(c.rowid));
        if (isLeaf(type)) n += varintLen(c.total) + c.data.size() + (c.total > kMaxInline ? 4 : 0);
    } else {
        n += varintLen(c.data.size()) + c.data.size();
    }
    return n;
}

Bytes cellBytes(const BTree::Cell& c, std::uint8_t type) {
    Bytes out;
    const bool leaf = isLeaf(type);
    if (!leaf) {
        out.resize(4);
        put32(out.data(), c.child);
    }
    if (type <= 2) {
        putVarint(out, zigzag(c.rowid));
        if (leaf) {
            putVarint(out, c.total);
            out.insert(out.end(), c.data.begin(), c.data.end());
            if (c.total > kMaxInline) {
                const auto at = out.size();
                out.resize(at + 4);
                put32(out.data() + at, c.overflow);
            }
        }
    } else {
        putVarint(out, c.data.size());
        out.insert(out.end(), c.data.begin(), c.data.end());
    }
    return out;
}

std::size_t nodeSize(const BTree::Node& n) {
    std::size_t s = kHeader;
    for (const auto& c : n.cells) s += 2 + cellSize(c, n.type);
    return s;
}

}  // namespace

void BTree::store(PageNo pgno, const Node& node) {
    auto& p = txn_.modify(pgno);
    std::fill(p.begin(), p.end(), 0);
    p[0] = node.type;
    put16(p.data() + 1, static_cast<std::uint16_t>(node.cells.size()));
    put32(p.data() + 3, node.right);
    // Cells are packed from the end of the page towards the pointer array, leaving the free gap in the middle
    // so later inserts can go in place.
    std::size_t off = kPageSize;
    const std::size_t ptrEnd = kHeader + 2 * node.cells.size();
    for (std::size_t i = 0; i < node.cells.size(); ++i) {
        const auto bytes = cellBytes(node.cells[i], node.type);
        if (off < ptrEnd + bytes.size()) throw StorageError("internal error: b-tree page overflow");
        off -= bytes.size();
        put16(p.data() + kHeader + 2 * i, static_cast<std::uint16_t>(off));
        std::memcpy(p.data() + off, bytes.data(), bytes.size());
    }
    put16(p.data() + 7, static_cast<std::uint16_t>(off == kPageSize ? 0 : off));
}

bool BTree::insertInPlace(PageNo pgno, std::size_t pos, const Bytes& bytes) {
    auto& w = txn_.modify(pgno);
    const std::size_t n = get16(w.data() + 1);
    std::size_t content = get16(w.data() + 7);
    if (content == 0) content = kPageSize;
    const std::size_t ptrEnd = kHeader + 2 * (n + 1);
    if (content < ptrEnd + bytes.size()) return false;
    const std::size_t off = content - bytes.size();
    std::memcpy(w.data() + off, bytes.data(), bytes.size());
    std::memmove(w.data() + kHeader + 2 * (pos + 1), w.data() + kHeader + 2 * pos, 2 * (n - pos));
    put16(w.data() + kHeader + 2 * pos, static_cast<std::uint16_t>(off));
    put16(w.data() + 1, static_cast<std::uint16_t>(n + 1));
    put16(w.data() + 7, static_cast<std::uint16_t>(off));
    return true;
}

void BTree::removeInPlace(PageNo pgno, std::size_t pos) {
    auto& w = txn_.modify(pgno);
    const std::size_t n = get16(w.data() + 1);
    std::memmove(w.data() + kHeader + 2 * pos, w.data() + kHeader + 2 * (pos + 1), 2 * (n - pos - 1));
    put16(w.data() + 1, static_cast<std::uint16_t>(n - 1));
    // The cell's bytes stay as garbage until the page is rewritten (split or compaction).
}

std::uint32_t BTree::writeOverflow(const Bytes& payload, std::size_t from) {
    std::uint32_t head = 0;
    std::uint32_t prev = 0;
    for (std::size_t at = from; at < payload.size(); at += kOverflowData) {
        const PageNo pg = txn_.allocate();
        auto& p = txn_.modify(pg);
        const auto n = std::min(kOverflowData, payload.size() - at);
        std::memcpy(p.data() + 4, payload.data() + at, n);
        if (prev != 0)
            put32(txn_.modify(prev).data(), pg);
        else
            head = pg;
        prev = pg;
    }
    return head;
}

void BTree::freeOverflow(std::uint32_t head) {
    while (head != 0) {
        const std::uint32_t next = get32(txn_.read(head)->data());
        txn_.release(head);
        head = next;
    }
}

bool BTree::insertCell(Cell cell, bool replace) {
    struct Frame {
        PageNo pgno;
        Node node;
        std::size_t pos;
    };
    const bool table = kind_ == TreeKind::Table;
    auto less = [&](const Cell& a, const Cell& b) {
        if (table) return a.rowid < b.rowid;
        return compareRecords(a.data, b.data) < 0;
    };
    // Binary search on the raw page: first position whose key is >= the new cell's key.
    auto rawLowerBound = [&](const std::uint8_t* p, std::size_t n, bool leaf) {
        std::size_t lo = 0;
        std::size_t hi = n;
        while (lo < hi) {
            const std::size_t mid = (lo + hi) / 2;
            bool smaller = false;
            if (table) {
                smaller = tableKeyAt(p, mid, leaf) < cell.rowid;
            } else {
                const auto [k, len] = indexKeyAt(p, mid, leaf);
                smaller = compareRecords(k, len, cell.data.data(), cell.data.size()) < 0;
            }
            if (smaller)
                lo = mid + 1;
            else
                hi = mid;
        }
        return lo;
    };
    struct RawFrame {
        PageNo pgno;
        std::size_t pos;
        std::size_t count;
    };
    std::vector<RawFrame> rawPath;
    PageNo pg = root_;
    std::size_t leafPos = 0;
    bool exists = false;
    bool append = false;
    while (true) {
        const auto page = txn_.read(pg);
        const std::uint8_t* p = page->data();
        const auto n = cellCount(p);
        if (p[0] < 1 || p[0] > 4) throw StorageError("corrupt b-tree page " + std::to_string(pg));
        const auto pos = rawLowerBound(p, n, isLeaf(p[0]));
        if (isLeaf(p[0])) {
            leafPos = pos;
            if (pos < n) {
                if (table) {
                    exists = tableKeyAt(p, pos, true) == cell.rowid;
                } else {
                    const auto [k, len] = indexKeyAt(p, pos, true);
                    exists = compareRecords(k, len, cell.data.data(), cell.data.size()) == 0;
                }
            }
            // Appending at the right edge of the tree (sequential rowids, ascending keys) gets a lopsided split
            // that leaves the left page full, like SQLite does, instead of two half-empty pages.
            append = pos == n && get32(p + 3) == 0;
            for (const auto& f : rawPath) append = append && f.pos == f.count;
            break;
        }
        rawPath.push_back({pg, pos, n});
        pg = pos < n ? childAt(p, pos) : get32(p + 3);
    }
    if (exists && !replace) return false;
    const auto leafType = static_cast<std::uint8_t>(table ? PageType::TableLeaf : PageType::IndexLeaf);
    if (!exists && insertInPlace(pg, leafPos, cellBytes(cell, leafType))) return true;

    // Slow path: rewrite the leaf (compacting it) and split if it overflows.
    std::vector<Frame> path;
    path.reserve(rawPath.size());
    for (const auto& f : rawPath) path.push_back({f.pgno, Node{}, f.pos});
    Node node = load(pg);
    auto it = std::lower_bound(node.cells.begin(), node.cells.end(), cell, less);
    if (exists) {
        freeOverflow(it->overflow);
        *it = std::move(cell);
        append = false;
    } else {
        node.cells.insert(it, std::move(cell));
    }
    PageNo cur = pg;
    while (true) {
        if (nodeSize(node) <= kPageSize) {
            store(cur, node);
            return true;
        }
        // Split by bytes so both halves fit.
        const std::size_t n = node.cells.size();
        std::size_t total = 0;
        for (const auto& c : node.cells) total += 2 + cellSize(c, node.type);
        std::size_t acc = 0;
        std::size_t m = 0;
        while (m < n && acc + 2 + cellSize(node.cells[m], node.type) <= total / 2) acc += 2 + cellSize(node.cells[m++], node.type);
        const bool leaf = node.leaf();
        if (append) m = leaf ? n - 1 : n - 2;
        m = std::clamp<std::size_t>(m, 1, leaf ? n - 1 : n - 2);
        Node left;
        Node right;
        left.type = right.type = node.type;
        Cell sep;
        if (leaf) {
            left.cells.assign(std::make_move_iterator(node.cells.begin()),
                              std::make_move_iterator(node.cells.begin() + static_cast<std::ptrdiff_t>(m)));
            right.cells.assign(std::make_move_iterator(node.cells.begin() + static_cast<std::ptrdiff_t>(m)),
                               std::make_move_iterator(node.cells.end()));
            sep.rowid = left.cells.back().rowid;
            if (!table) sep.data = left.cells.back().data;
        } else {
            left.cells.assign(std::make_move_iterator(node.cells.begin()),
                              std::make_move_iterator(node.cells.begin() + static_cast<std::ptrdiff_t>(m)));
            left.right = node.cells[m].child;
            sep.rowid = node.cells[m].rowid;
            sep.data = std::move(node.cells[m].data);
            right.cells.assign(std::make_move_iterator(node.cells.begin() + static_cast<std::ptrdiff_t>(m + 1)),
                               std::make_move_iterator(node.cells.end()));
            right.right = node.right;
        }
        const std::uint8_t interiorType = static_cast<std::uint8_t>(table ? PageType::TableInterior : PageType::IndexInterior);
        if (cur == root_) {
            const PageNo a = txn_.allocate();
            const PageNo b = txn_.allocate();
            if (leaf) {
                left.right = b;
                right.right = node.right;
            }
            store(a, left);
            store(b, right);
            Node rootNode;
            rootNode.type = interiorType;
            sep.child = a;
            rootNode.cells.push_back(std::move(sep));
            rootNode.right = b;
            store(root_, rootNode);
            return true;
        }
        const PageNo q = txn_.allocate();
        if (leaf) {
            right.right = node.right;
            left.right = q;
        }
        store(cur, left);
        store(q, right);
        Frame parent = std::move(path.back());
        path.pop_back();
        parent.node = load(parent.pgno);
        Node& pn = parent.node;
        if (parent.pos < pn.cells.size())
            pn.cells[parent.pos].child = q;
        else
            pn.right = q;
        sep.child = cur;
        pn.cells.insert(pn.cells.begin() + static_cast<std::ptrdiff_t>(parent.pos), std::move(sep));
        cur = parent.pgno;
        node = std::move(pn);
    }
}

bool BTree::insert(std::int64_t rowid, const Bytes& payload, bool replace) {
    Cell c;
    c.rowid = rowid;
    c.total = payload.size();
    if (payload.size() > kMaxInline) {
        c.data.assign(payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(kMaxInline));
        c.overflow = writeOverflow(payload, kMaxInline);
    } else {
        c.data = payload;
    }
    const auto overflow = c.overflow;
    const bool ok = insertCell(std::move(c), replace);
    if (!ok) freeOverflow(overflow);
    return ok;
}

bool BTree::insertKey(const Bytes& key) {
    if (key.size() > kMaxIndexKey) throw StorageError("index key too large (max 1024 bytes)");
    Cell c;
    c.data = key;
    return insertCell(std::move(c), false);
}

bool BTree::erase(std::int64_t rowid) {
    PageNo pg = root_;
    while (true) {
        const auto page = txn_.read(pg);
        const std::uint8_t* p = page->data();
        const auto n = cellCount(p);
        const bool leaf = isLeaf(p[0]);
        std::size_t lo = 0;
        std::size_t hi = n;
        while (lo < hi) {
            const std::size_t mid = (lo + hi) / 2;
            if (tableKeyAt(p, mid, leaf) < rowid)
                lo = mid + 1;
            else
                hi = mid;
        }
        if (!leaf) {
            pg = lo < n ? childAt(p, lo) : get32(p + 3);
            continue;
        }
        if (lo >= n || tableKeyAt(p, lo, true) != rowid) return false;
        const std::uint8_t* c = cellPtr(p, lo);
        getVarint(c, pageEnd(p));
        const auto total = getVarint(c, pageEnd(p));
        const std::uint32_t overflow = total > kMaxInline ? get32(c + kMaxInline) : 0;
        freeOverflow(overflow);
        removeInPlace(pg, lo);  // empty leaves stay linked; cursors skip them
        return true;
    }
}

bool BTree::eraseKey(const Bytes& key) {
    PageNo pg = root_;
    while (true) {
        const auto page = txn_.read(pg);
        const std::uint8_t* p = page->data();
        const auto n = cellCount(p);
        const bool leaf = isLeaf(p[0]);
        std::size_t lo = 0;
        std::size_t hi = n;
        while (lo < hi) {
            const std::size_t mid = (lo + hi) / 2;
            const auto [k, len] = indexKeyAt(p, mid, leaf);
            if (compareRecords(k, len, key.data(), key.size()) < 0)
                lo = mid + 1;
            else
                hi = mid;
        }
        if (!leaf) {
            pg = lo < n ? childAt(p, lo) : get32(p + 3);
            continue;
        }
        if (lo >= n) return false;
        const auto [k, len] = indexKeyAt(p, lo, true);
        if (compareRecords(k, len, key.data(), key.size()) != 0) return false;
        removeInPlace(pg, lo);
        return true;
    }
}

std::optional<Bytes> BTree::find(std::int64_t rowid) {
    Cursor c(txn_, root_, TreeKind::Table);
    c.seekRowid(rowid);
    if (!c.valid() || c.rowid() != rowid) return std::nullopt;
    return c.payload();
}

bool BTree::containsPrefix(const Bytes& prefix) {
    Cursor c(txn_, root_, TreeKind::Index);
    c.seekKey(prefix);
    if (!c.valid()) return false;
    const auto k = c.key();
    return compareRecords(k, prefix, keyValueCount(prefix)) == 0;
}

std::optional<std::int64_t> BTree::maxIn(PageNo pgno) {
    const auto page = txn_.read(pgno);
    const std::uint8_t* p = page->data();
    const auto n = cellCount(p);
    if (isLeaf(p[0])) {
        if (n == 0) return std::nullopt;
        return tableKeyAt(p, n - 1, true);
    }
    if (auto r = maxIn(get32(p + 3))) return r;
    for (std::size_t i = n; i-- > 0;)
        if (auto r = maxIn(childAt(p, i))) return r;
    return std::nullopt;
}

std::optional<std::int64_t> BTree::maxRowid() {
    return maxIn(root_);
}

void BTree::freeSubtree(PageNo pgno, bool keepRoot) {
    const auto page = txn_.read(pgno);
    const std::uint8_t* p = page->data();
    const auto n = cellCount(p);
    const std::uint8_t type = p[0];
    if (isLeaf(type)) {
        if (type == static_cast<std::uint8_t>(PageType::TableLeaf)) {
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint8_t* c = cellPtr(p, i);
                getVarint(c, pageEnd(p));
                const auto total = getVarint(c, pageEnd(p));
                if (total > kMaxInline) freeOverflow(get32(c + kMaxInline));
            }
        }
    } else {
        std::vector<PageNo> children;
        for (std::size_t i = 0; i < n; ++i) children.push_back(childAt(p, i));
        children.push_back(get32(p + 3));
        for (auto c : children) freeSubtree(c, false);
    }
    if (keepRoot) {
        auto& w = txn_.modify(pgno);
        std::fill(w.begin(), w.end(), 0);
        w[0] = static_cast<std::uint8_t>(kind_ == TreeKind::Table ? PageType::TableLeaf : PageType::IndexLeaf);
    } else {
        txn_.release(pgno);
    }
}

void BTree::clear() {
    freeSubtree(root_, true);
}

void BTree::destroy() {
    freeSubtree(root_, false);
}

void BTree::visitPage(PageNo pgno, int depth, TreeStats* stats, const std::function<void(PageNo, PageType, std::size_t)>* fn) {
    const auto page = txn_.read(pgno);
    const std::uint8_t* p = page->data();
    const auto n = cellCount(p);
    const auto type = static_cast<PageType>(p[0]);
    std::size_t used = kHeader + 2 * n;
    // Measure the used bytes as the end of the last cell (cells are packed in order).
    if (n > 0) {
        const auto node = load(pgno);
        used = nodeSize(node);
    }
    if (stats != nullptr) stats->depth = std::max(stats->depth, depth);
    if (fn != nullptr) (*fn)(pgno, type, used);
    if (isLeaf(p[0])) {
        if (stats != nullptr) {
            ++stats->leaves;
            stats->cells += n;
            stats->usedBytes += used;
        }
        if (p[0] == static_cast<std::uint8_t>(PageType::TableLeaf)) {
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint8_t* c = cellPtr(p, i);
                getVarint(c, pageEnd(p));
                const auto total = getVarint(c, pageEnd(p));
                if (total <= kMaxInline) continue;
                std::uint32_t ov = get32(c + kMaxInline);
                while (ov != 0) {
                    if (stats != nullptr) ++stats->overflow;
                    if (fn != nullptr) (*fn)(ov, PageType::Overflow, kPageSize);
                    ov = get32(txn_.read(ov)->data());
                }
            }
        }
        return;
    }
    if (stats != nullptr) ++stats->interior;
    std::vector<PageNo> children;
    for (std::size_t i = 0; i < n; ++i) children.push_back(childAt(p, i));
    children.push_back(get32(p + 3));
    for (auto c : children) visitPage(c, depth + 1, stats, fn);
}

TreeStats BTree::stats() {
    TreeStats s;
    visitPage(root_, 1, &s, nullptr);
    return s;
}

double BTree::estimateEntries() {
    double est = 1;
    PageNo pg = root_;
    for (int guard = 0; guard < 32; ++guard) {
        const auto page = txn_.read(pg);
        const std::uint8_t* p = page->data();
        const auto n = cellCount(p);
        if (isLeaf(p[0])) return est * static_cast<double>(n == 0 && est > 1 ? 1 : n);
        est *= static_cast<double>(n + 1);
        pg = n > 0 ? childAt(p, n / 2) : get32(p + 3);
    }
    return est;
}

void BTree::visit(const std::function<void(PageNo, PageType, std::size_t)>& fn) {
    visitPage(root_, 1, nullptr, &fn);
}

// ---------------------------------------------------------------------------------------------

void Cursor::descend(const std::function<std::size_t(const std::uint8_t*, std::size_t, bool)>& choose) {
    PageNo pg = root_;
    while (true) {
        auto page = txn_.read(pg);
        ++steps_;
        const std::uint8_t* p = page->data();
        const auto n = cellCount(p);
        if (isLeaf(p[0])) {
            leaf_ = std::move(page);
            idx_ = choose(p, n, true);
            valid_ = true;
            settle();
            return;
        }
        const auto i = choose(p, n, false);
        pg = i < n ? childAt(p, i) : get32(p + 3);
    }
}

void Cursor::settle() {
    while (valid_ && idx_ >= cellCount(leaf_->data())) {
        const PageNo next = get32(leaf_->data() + 3);
        if (next == 0) {
            valid_ = false;
            leaf_.reset();
            return;
        }
        leaf_ = txn_.read(next);
        ++steps_;
        idx_ = 0;
    }
}

void Cursor::first() {
    descend([](const std::uint8_t*, std::size_t, bool) { return std::size_t{0}; });
}

void Cursor::seekRowid(std::int64_t rowid) {
    descend([rowid](const std::uint8_t* p, std::size_t n, bool leaf) {
        std::size_t lo = 0;
        std::size_t hi = n;
        while (lo < hi) {
            const std::size_t mid = (lo + hi) / 2;
            if (tableKeyAt(p, mid, leaf) < rowid)
                lo = mid + 1;
            else
                hi = mid;
        }
        return lo;
    });
}

void Cursor::seekKey(const Bytes& key, bool after) {
    const auto prefix = keyValueCount(key);
    descend([&key, after, prefix](const std::uint8_t* p, std::size_t n, bool leaf) {
        std::size_t lo = 0;
        std::size_t hi = n;
        while (lo < hi) {
            const std::size_t mid = (lo + hi) / 2;
            const auto [k, len] = indexKeyAt(p, mid, leaf);
            const int c = compareRecords(k, len, key.data(), key.size(), prefix == 0 ? 0 : prefix);
            const bool goRight = after ? c <= 0 : c < 0;
            if (goRight)
                lo = mid + 1;
            else
                hi = mid;
        }
        return lo;
    });
}

void Cursor::next() {
    if (!valid_) return;
    ++idx_;
    settle();
}

std::int64_t Cursor::rowid() const {
    return tableKeyAt(leaf_->data(), idx_, true);
}

Bytes Cursor::payload() const {
    const std::uint8_t* p = leaf_->data();
    const std::uint8_t* c = cellPtr(p, idx_);
    getVarint(c, pageEnd(p));
    const auto total = static_cast<std::size_t>(getVarint(c, pageEnd(p)));
    const auto local = std::min(total, kMaxInline);
    Bytes out(c, c + local);
    if (total > kMaxInline) {
        std::uint32_t ov = get32(c + kMaxInline);
        out.reserve(total);
        while (ov != 0 && out.size() < total) {
            const auto page = txn_.read(ov);
            const auto n = std::min(kOverflowData, total - out.size());
            out.insert(out.end(), page->data() + 4, page->data() + 4 + n);
            ov = get32(page->data());
        }
        if (out.size() != total) throw StorageError("corrupt overflow chain");
    }
    return out;
}

Bytes Cursor::key() const {
    const auto [k, len] = indexKeyAt(leaf_->data(), idx_, true);
    return {k, k + len};
}

}  // namespace tq
