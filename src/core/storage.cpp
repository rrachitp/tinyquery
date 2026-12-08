#include "storage.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace tq {

namespace {

constexpr char kMagic[16] = "tinyquery db v1";
constexpr std::uint32_t kWalMagic = 0x74715741;  // "AWqt"
constexpr std::uint32_t kWalHeader = 32;
constexpr std::uint32_t kFrameHeader = 24;
constexpr std::uint64_t kFrameSize = kFrameHeader + kPageSize;

std::uint64_t frameOffset(std::uint32_t frame) {
    return kWalHeader + static_cast<std::uint64_t>(frame - 1) * kFrameSize;
}

void checksum(const std::uint8_t* data, std::size_t n, std::uint32_t& s1, std::uint32_t& s2) {
    for (std::size_t i = 0; i + 8 <= n; i += 8) {
        s1 += get32(data + i) + s2;
        s2 += get32(data + i + 4) + s1;
    }
}

std::filesystem::path toPath(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

class OsFile : public File {
public:
    explicit OsFile(const std::string& path) {
        const auto p = toPath(path);
#ifdef _WIN32
        f_ = _wfopen(p.c_str(), L"r+b");
        if (f_ == nullptr) f_ = _wfopen(p.c_str(), L"w+b");
#else
        f_ = std::fopen(p.c_str(), "r+b");
        if (f_ == nullptr) f_ = std::fopen(p.c_str(), "w+b");
#endif
        if (f_ == nullptr) throw StorageError("cannot open " + path);
    }
    ~OsFile() override {
        if (f_ != nullptr) std::fclose(f_);
    }
    OsFile(const OsFile&) = delete;
    OsFile& operator=(const OsFile&) = delete;

    std::size_t read(std::uint64_t offset, std::uint8_t* out, std::size_t n) override {
        seek(offset);
        return std::fread(out, 1, n, f_);
    }
    void write(std::uint64_t offset, const std::uint8_t* data, std::size_t n) override {
        seek(offset);
        if (std::fwrite(data, 1, n, f_) != n) throw StorageError("write failed (disk full?)");
    }
    void sync() override {
        std::fflush(f_);
#ifdef _WIN32
        _commit(_fileno(f_));
#else
        ::fsync(fileno(f_));
#endif
    }
    std::uint64_t size() override {
        std::fflush(f_);
#ifdef _WIN32
        _fseeki64(f_, 0, SEEK_END);
        return static_cast<std::uint64_t>(_ftelli64(f_));
#else
        fseeko(f_, 0, SEEK_END);
        return static_cast<std::uint64_t>(ftello(f_));
#endif
    }
    void truncate(std::uint64_t n) override {
        std::fflush(f_);
#ifdef _WIN32
        _chsize_s(_fileno(f_), static_cast<long long>(n));
#else
        if (::ftruncate(fileno(f_), static_cast<off_t>(n)) != 0) throw StorageError("truncate failed");
#endif
    }

private:
    void seek(std::uint64_t offset) {
#ifdef _WIN32
        _fseeki64(f_, static_cast<long long>(offset), SEEK_SET);
#else
        fseeko(f_, static_cast<off_t>(offset), SEEK_SET);
#endif
    }
    std::FILE* f_ = nullptr;
};

}  // namespace

class MemFile : public File {
public:
    MemFile(MemVfs& vfs, std::shared_ptr<MemVfs::Image> img) : vfs_(vfs), img_(std::move(img)) {}
    std::size_t read(std::uint64_t offset, std::uint8_t* out, std::size_t n) override {
        const auto& c = img_->current;
        if (offset >= c.size()) return 0;
        const auto k = std::min<std::uint64_t>(n, c.size() - offset);
        std::memcpy(out, c.data() + offset, static_cast<std::size_t>(k));
        return static_cast<std::size_t>(k);
    }
    void write(std::uint64_t offset, const std::uint8_t* data, std::size_t n) override {
        if (++vfs_.writes_ > vfs_.failAfterWrites) throw StorageError("simulated crash");
        auto& c = img_->current;
        if (c.size() < offset + n) c.resize(static_cast<std::size_t>(offset + n));
        std::memcpy(c.data() + offset, data, n);
        img_->pending.emplace_back(offset, Bytes(data, data + n));
    }
    void sync() override {
        img_->durable = img_->current;
        img_->pending.clear();
        img_->pendingTruncate = UINT64_MAX;
    }
    std::uint64_t size() override { return img_->current.size(); }
    void truncate(std::uint64_t n) override {
        img_->current.resize(static_cast<std::size_t>(n));
        img_->pendingTruncate = n;
    }

private:
    MemVfs& vfs_;
    std::shared_ptr<MemVfs::Image> img_;
};

std::unique_ptr<File> MemVfs::open(const std::string& path) {
    auto& img = files_[path];
    if (!img) img = std::make_shared<Image>();
    return std::make_unique<MemFile>(*this, img);
}

void MemVfs::crash(std::mt19937& rng) {
    for (auto& [name, img] : files_) {
        Bytes state = img->durable;
        if (img->pendingTruncate != UINT64_MAX && (rng() & 1U) != 0U) state.resize(static_cast<std::size_t>(img->pendingTruncate));
        const auto n = img->pending.size();
        const auto keep = n == 0 ? 0 : static_cast<std::size_t>(rng() % (n + 1));
        for (std::size_t i = 0; i < keep; ++i) {
            auto [off, data] = img->pending[i];
            if (i + 1 == keep && (rng() % 3) == 0) data.resize(static_cast<std::size_t>(rng() % (data.size() + 1)));  // torn write
            if (state.size() < off + data.size()) state.resize(static_cast<std::size_t>(off + data.size()));
            std::memcpy(state.data() + off, data.data(), data.size());
        }
        img->durable = state;
        img->current = state;
        img->pending.clear();
        img->pendingTruncate = UINT64_MAX;
    }
    failAfterWrites = UINT64_MAX;
}

std::unique_ptr<File> OsVfs::open(const std::string& path) {
    return std::make_unique<OsFile>(path);
}

bool OsVfs::exists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::exists(toPath(path), ec);
}

OsVfs& OsVfs::instance() {
    static OsVfs vfs;
    return vfs;
}

Header Header::read(const Bytes& p) {
    Header h;
    if (std::memcmp(p.data(), kMagic, 16) != 0) throw StorageError("not a tinyquery database (bad header)");
    if (get32(p.data() + 16) != kPageSize) throw StorageError("unsupported page size");
    h.pageCount = get32(p.data() + 20);
    h.freeHead = get32(p.data() + 24);
    h.freeCount = get32(p.data() + 28);
    h.schemaRoot = get32(p.data() + 32);
    h.schemaCookie = get32(p.data() + 36);
    h.changeCounter = get32(p.data() + 40);
    return h;
}

void Header::write(Bytes& p) const {
    std::memcpy(p.data(), kMagic, 16);
    put32(p.data() + 16, kPageSize);
    put32(p.data() + 20, pageCount);
    put32(p.data() + 24, freeHead);
    put32(p.data() + 28, freeCount);
    put32(p.data() + 32, schemaRoot);
    put32(p.data() + 36, schemaCookie);
    put32(p.data() + 40, changeCounter);
}

Storage::Storage(Vfs& vfs, const std::string& path) : path_(path) {
    db_ = vfs.open(path);
    wal_ = vfs.open(path + "-wal");
    recover();
}

Storage::~Storage() {
    try {
        std::lock_guard lock(mutex_);
        if (readers_.empty() && mxFrame_ > 0) {
            // Clean shutdown: fold the WAL back into the database file.
            for (auto& [pgno, frames] : walIndex_) {
                const auto page = loadFromFile(pgno, frames.back());
                db_->write(static_cast<std::uint64_t>(pgno - 1) * kPageSize, page->data(), kPageSize);
            }
            db_->sync();
            resetWal();
        }
    } catch (...) {  // NOLINT(bugprone-empty-catch) the WAL stays and is replayed next time
    }
}

void Storage::recover() {
    std::lock_guard lock(mutex_);
    walIndex_.clear();
    mxFrame_ = 0;
    std::uint8_t hdr[kWalHeader];
    const auto walSize = wal_->size();
    bool valid = walSize >= kWalHeader && wal_->read(0, hdr, kWalHeader) == kWalHeader && get32(hdr) == kWalMagic;
    if (valid) {
        std::uint32_t s1 = 0;
        std::uint32_t s2 = 0;
        checksum(hdr, 24, s1, s2);
        valid = s1 == get32(hdr + 24) && s2 == get32(hdr + 28) && get32(hdr + 8) == kPageSize;
    }
    if (!valid) {
        resetWal();
        return;
    }
    checkpointSeq_ = get32(hdr + 12);
    salt1_ = get32(hdr + 16);
    salt2_ = get32(hdr + 20);
    std::uint32_t s1 = get32(hdr + 24);
    std::uint32_t s2 = get32(hdr + 28);
    std::vector<std::pair<PageNo, std::uint32_t>> pending;
    std::uint32_t frame = 0;
    std::uint32_t total = 0;
    Bytes buf(kFrameSize);
    while (frameOffset(frame + 1) + kFrameSize <= walSize) {
        if (wal_->read(frameOffset(frame + 1), buf.data(), kFrameSize) != kFrameSize) break;
        if (get32(buf.data() + 8) != salt1_ || get32(buf.data() + 12) != salt2_) break;
        std::uint32_t c1 = s1;
        std::uint32_t c2 = s2;
        checksum(buf.data(), 8, c1, c2);
        checksum(buf.data() + kFrameHeader, kPageSize, c1, c2);
        if (c1 != get32(buf.data() + 16) || c2 != get32(buf.data() + 20)) break;
        s1 = c1;
        s2 = c2;
        ++frame;
        ++total;
        pending.emplace_back(get32(buf.data()), frame);
        if (get32(buf.data() + 4) != 0) {
            for (auto& [pgno, f] : pending) walIndex_[pgno].push_back(f);
            pending.clear();
            mxFrame_ = frame;
            cksum1_ = s1;
            cksum2_ = s2;
        }
    }
    stats_.recoveredFrames = mxFrame_;
    stats_.discardedFrames = total - mxFrame_;
    if (mxFrame_ == 0) {
        resetWal();
        return;
    }
    if (total > mxFrame_) wal_->truncate(frameOffset(mxFrame_ + 1));
}

void Storage::resetWal() {
    std::mt19937 rng(static_cast<std::uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    salt1_ = static_cast<std::uint32_t>(rng());
    salt2_ = static_cast<std::uint32_t>(rng());
    ++checkpointSeq_;
    std::uint8_t hdr[kWalHeader] = {};
    put32(hdr, kWalMagic);
    put32(hdr + 4, 1);
    put32(hdr + 8, kPageSize);
    put32(hdr + 12, checkpointSeq_);
    put32(hdr + 16, salt1_);
    put32(hdr + 20, salt2_);
    std::uint32_t s1 = 0;
    std::uint32_t s2 = 0;
    checksum(hdr, 24, s1, s2);
    put32(hdr + 24, s1);
    put32(hdr + 28, s2);
    wal_->truncate(0);
    wal_->write(0, hdr, kWalHeader);
    wal_->sync();
    cksum1_ = s1;
    cksum2_ = s2;
    mxFrame_ = 0;
    walIndex_.clear();
}

Snapshot Storage::beginRead() {
    std::lock_guard lock(mutex_);
    readers_[generation_]++;
    return {mxFrame_, generation_};
}

void Storage::endRead(const Snapshot& s) {
    std::lock_guard lock(mutex_);
    auto it = readers_.find(s.generation);
    if (it != readers_.end() && --it->second <= 0) readers_.erase(it);
}

void Storage::cachePut(std::uint64_t key, const Page& page) {
    if (cache_.size() >= cacheCapacity_) {
        // Evict the least recently used quarter in one pass (amortised O(1)).
        std::vector<std::pair<std::uint64_t, std::uint64_t>> ages;
        ages.reserve(cache_.size());
        for (const auto& [k, v] : cache_) ages.emplace_back(v.second, k);
        std::nth_element(ages.begin(), ages.begin() + static_cast<std::ptrdiff_t>(ages.size() / 4), ages.end());
        for (std::size_t i = 0; i < ages.size() / 4; ++i) cache_.erase(ages[i].second);
    }
    cache_[key] = {page, ++tick_};
}

Page Storage::loadFromFile(PageNo pgno, std::uint32_t frame) {
    auto page = std::make_shared<Bytes>(kPageSize, 0);
    if (frame > 0) {
        if (wal_->read(frameOffset(frame) + kFrameHeader, page->data(), kPageSize) != kPageSize) throw StorageError("short read from WAL");
    } else {
        db_->read(static_cast<std::uint64_t>(pgno - 1) * kPageSize, page->data(), kPageSize);
    }
    return page;
}

Page Storage::readPage(PageNo pgno, const Snapshot& s) {
    std::lock_guard lock(mutex_);
    std::uint32_t frame = 0;
    if (auto it = walIndex_.find(pgno); it != walIndex_.end()) {
        const auto& frames = it->second;
        auto ub = std::upper_bound(frames.begin(), frames.end(), s.mxFrame);
        if (ub != frames.begin()) frame = *(ub - 1);
    }
    const std::uint64_t key = (static_cast<std::uint64_t>(pgno) << 32) | frame;
    if (auto it = cache_.find(key); it != cache_.end()) {
        ++stats_.cacheHits;
        it->second.second = ++tick_;
        return it->second.first;
    }
    ++stats_.cacheMisses;
    auto page = loadFromFile(pgno, frame);
    cachePut(key, page);
    return page;
}

Snapshot Storage::commit(const std::map<PageNo, std::shared_ptr<Bytes>>& pages) {
    std::lock_guard lock(mutex_);
    if (pages.empty()) return {mxFrame_, generation_};
    Bytes buf(kFrameSize);
    std::uint32_t frame = mxFrame_;
    std::uint32_t s1 = cksum1_;
    std::uint32_t s2 = cksum2_;
    std::size_t i = 0;
    for (const auto& [pgno, data] : pages) {
        ++frame;
        ++i;
        std::fill(buf.begin(), buf.begin() + kFrameHeader, 0);
        put32(buf.data(), pgno);
        put32(buf.data() + 4, i == pages.size() ? 1U : 0U);
        put32(buf.data() + 8, salt1_);
        put32(buf.data() + 12, salt2_);
        std::memcpy(buf.data() + kFrameHeader, data->data(), kPageSize);
        checksum(buf.data(), 8, s1, s2);
        checksum(buf.data() + kFrameHeader, kPageSize, s1, s2);
        put32(buf.data() + 16, s1);
        put32(buf.data() + 20, s2);
        wal_->write(frameOffset(frame), buf.data(), kFrameSize);
    }
    wal_->sync();  // durability point: the commit frame is on disk
    frame = mxFrame_;
    for (const auto& [pgno, data] : pages) {
        ++frame;
        walIndex_[pgno].push_back(frame);
        cachePut((static_cast<std::uint64_t>(pgno) << 32) | frame, std::make_shared<const Bytes>(*data));
    }
    mxFrame_ = frame;
    cksum1_ = s1;
    cksum2_ = s2;
    stats_.pagesWrittenToWal += pages.size();
    ++stats_.commits;
    const Snapshot result{mxFrame_, generation_};
    if (mxFrame_ >= autoCheckpoint_) {
        if (readers_.empty()) {
            for (auto& [pgno, frames] : walIndex_) {
                const auto page = loadFromFile(pgno, frames.back());
                db_->write(static_cast<std::uint64_t>(pgno - 1) * kPageSize, page->data(), kPageSize);
            }
            db_->sync();
            resetWal();
            cache_.clear();
            ++generation_;
            ++stats_.checkpoints;
        } else {
            ++stats_.checkpointsSkipped;
        }
    }
    return result;
}

bool Storage::checkpoint() {
    std::lock_guard writer(writer_);
    std::lock_guard lock(mutex_);
    if (!readers_.empty()) {
        ++stats_.checkpointsSkipped;
        return false;
    }
    for (auto& [pgno, frames] : walIndex_) {
        const auto page = loadFromFile(pgno, frames.back());
        db_->write(static_cast<std::uint64_t>(pgno - 1) * kPageSize, page->data(), kPageSize);
    }
    db_->sync();
    resetWal();
    cache_.clear();
    ++generation_;
    ++stats_.checkpoints;
    return true;
}

StorageStats Storage::stats() {
    std::lock_guard lock(mutex_);
    auto s = stats_;
    s.walFrames = mxFrame_;
    s.walPagesDistinct = static_cast<std::uint32_t>(walIndex_.size());
    std::uint32_t r = 0;
    for (const auto& [g, n] : readers_) r += static_cast<std::uint32_t>(n);
    s.activeReaders = r;
    return s;
}

std::uint32_t Storage::walFrameCount() {
    std::lock_guard lock(mutex_);
    return mxFrame_;
}

std::vector<PageNo> Storage::walPages() {
    std::lock_guard lock(mutex_);
    std::vector<PageNo> out;
    out.reserve(walIndex_.size());
    for (const auto& [pgno, f] : walIndex_) out.push_back(pgno);
    std::sort(out.begin(), out.end());
    return out;
}

// ---------------------------------------------------------------------------------------------

Txn::Txn(Storage& storage, bool write) : storage_(storage), write_(write) {
    if (write_) storage_.lockWriter();
    snap_ = storage_.beginRead();
}

Txn::~Txn() {
    if (!done_) {
        try {
            rollback();
        } catch (...) {  // NOLINT(bugprone-empty-catch)
        }
    }
}

Page Txn::read(PageNo pgno) {
    if (auto it = dirty_.find(pgno); it != dirty_.end()) return it->second;
    return storage_.readPage(pgno, snap_);
}

Bytes& Txn::modify(PageNo pgno) {
    if (!write_) throw StorageError("attempt to write in a read-only transaction");
    auto it = dirty_.find(pgno);
    if (it != dirty_.end()) {
        auto& epoch = epochOf_[pgno];
        if (epoch != epoch_) {  // first change since the savepoint: keep the old version for undo, write a copy
            if (savepointActive_) undo_.emplace_back(pgno, it->second);
            it->second = std::make_shared<Bytes>(*it->second);
            epoch = epoch_;
        }
        return *it->second;
    }
    if (savepointActive_) undo_.emplace_back(pgno, nullptr);
    auto copy = std::make_shared<Bytes>(*storage_.readPage(pgno, snap_));
    auto& ref = *copy;
    dirty_[pgno] = std::move(copy);
    epochOf_[pgno] = epoch_;
    return ref;
}

Txn::Savepoint Txn::savepoint() {
    ++epoch_;
    undo_.clear();
    savepointActive_ = true;
    return {epoch_};
}

void Txn::restore(Savepoint sp) {
    if (!savepointActive_ || sp.epoch != epoch_) throw StorageError("internal error: stale savepoint");
    for (auto it = undo_.rbegin(); it != undo_.rend(); ++it) {
        if (it->second)
            dirty_[it->first] = it->second;
        else
            dirty_.erase(it->first);
        epochOf_.erase(it->first);
    }
    undo_.clear();
    ++epoch_;
}

Header Txn::header() {
    return Header::read(*read(1));
}

void Txn::setHeader(const Header& h) {
    h.write(modify(1));
}

PageNo Txn::allocate() {
    auto h = header();
    PageNo pgno = 0;
    if (h.freeHead != 0) {
        pgno = h.freeHead;
        h.freeHead = get32(read(pgno)->data());
        --h.freeCount;
    } else {
        pgno = ++h.pageCount;
    }
    setHeader(h);
    auto& page = modify(pgno);
    std::fill(page.begin(), page.end(), 0);
    return pgno;
}

void Txn::release(PageNo pgno) {
    auto h = header();
    auto& page = modify(pgno);
    std::fill(page.begin(), page.end(), 0);
    put32(page.data(), h.freeHead);
    page[4] = 0xFF;  // marks a free page for the storage view
    h.freeHead = pgno;
    ++h.freeCount;
    setHeader(h);
}

void Txn::commit() {
    if (done_) return;
    done_ = true;
    if (!write_ || dirty_.empty()) {
        storage_.endRead(snap_);
        if (write_) storage_.unlockWriter();
        return;
    }
    {
        auto h = Header::read(*read(1));
        ++h.changeCounter;
        h.write(modify(1));
    }
    storage_.endRead(snap_);
    try {
        storage_.commit(dirty_);
    } catch (...) {
        dirty_.clear();
        storage_.unlockWriter();
        throw;
    }
    dirty_.clear();
    storage_.unlockWriter();
}

void Txn::rollback() {
    if (done_) return;
    done_ = true;
    dirty_.clear();
    storage_.endRead(snap_);
    if (write_) storage_.unlockWriter();
}

void Txn::initialise(Storage& storage) {
    Txn t(storage, true);
    const auto page1 = t.read(1);
    if (std::memcmp(page1->data(), kMagic, 16) == 0) {
        t.rollback();
        return;
    }
    const bool blank = std::all_of(page1->begin(), page1->end(), [](std::uint8_t b) { return b == 0; });
    if (!blank) throw StorageError("not a tinyquery database (bad header)");
    Header h;
    h.write(t.modify(1));
    auto& schema = t.modify(2);
    std::fill(schema.begin(), schema.end(), 0);
    schema[0] = 1;  // empty table-leaf page (see btree.h)
    t.commit();
}

}  // namespace tq
