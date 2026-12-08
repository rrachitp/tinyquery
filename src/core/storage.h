#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace tq {

constexpr std::uint32_t kPageSize = 4096;
using PageNo = std::uint32_t;
using Bytes = std::vector<std::uint8_t>;
using Page = std::shared_ptr<const Bytes>;

struct StorageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// ---------------------------------------------------------------------------------------------
// Files. A tiny VFS so tests can simulate power loss with a fault-injecting in-memory file system.

class File {
public:
    virtual ~File() = default;
    virtual std::size_t read(std::uint64_t offset, std::uint8_t* out, std::size_t n) = 0;
    virtual void write(std::uint64_t offset, const std::uint8_t* data, std::size_t n) = 0;
    virtual void sync() = 0;
    virtual std::uint64_t size() = 0;
    virtual void truncate(std::uint64_t n) = 0;
};

class Vfs {
public:
    virtual ~Vfs() = default;
    virtual std::unique_ptr<File> open(const std::string& path) = 0;  // creates if missing
    virtual bool exists(const std::string& path) = 0;
};

class OsVfs : public Vfs {
public:
    std::unique_ptr<File> open(const std::string& path) override;
    bool exists(const std::string& path) override;
    static OsVfs& instance();
};

// In-memory files that only keep synced data on crash(). Unsynced writes are applied partially
// (a random prefix of them, and the last one may be torn), which models a power cut.
class MemVfs : public Vfs {
public:
    struct Image {
        Bytes durable;
        Bytes current;
        std::vector<std::pair<std::uint64_t, Bytes>> pending;  // writes since the last sync, in order
        std::uint64_t pendingTruncate = UINT64_MAX;
    };
    std::unique_ptr<File> open(const std::string& path) override;
    bool exists(const std::string& path) override { return files_.count(path) != 0; }
    void crash(std::mt19937& rng);  // drop/tear unsynced writes in every file
    std::uint64_t writes() const { return writes_; }
    std::shared_ptr<Image> image(const std::string& path) { return files_[path]; }
    std::uint64_t failAfterWrites = UINT64_MAX;  // throw StorageError after this many writes (simulated crash point)

private:
    friend class MemFile;
    std::map<std::string, std::shared_ptr<Image>> files_;
    std::uint64_t writes_ = 0;
};

// ---------------------------------------------------------------------------------------------
// Header stored at the start of page 1.

struct Header {
    std::uint32_t pageCount = 2;
    std::uint32_t freeHead = 0;
    std::uint32_t freeCount = 0;
    std::uint32_t schemaRoot = 2;
    std::uint32_t schemaCookie = 0;
    std::uint32_t changeCounter = 0;
    static Header read(const Bytes& page1);
    void write(Bytes& page1) const;
};

struct StorageStats {
    std::uint64_t cacheHits = 0;
    std::uint64_t cacheMisses = 0;
    std::uint64_t pagesWrittenToWal = 0;
    std::uint64_t commits = 0;
    std::uint64_t checkpoints = 0;
    std::uint64_t checkpointsSkipped = 0;
    std::uint32_t walFrames = 0;
    std::uint32_t walPagesDistinct = 0;
    std::uint32_t activeReaders = 0;
    std::uint32_t recoveredFrames = 0;  // committed frames found in the WAL when the file was opened
    std::uint32_t discardedFrames = 0;  // uncommitted or torn frames ignored during recovery
};

struct Snapshot {
    std::uint32_t mxFrame = 0;
    std::uint64_t generation = 0;
};

// Shared state for one database file: the DB file, its write-ahead log and the page cache.
// Readers see the WAL up to their snapshot frame (MVCC through page versions, like SQLite's WAL mode).
// One writer at a time; a checkpoint copies the WAL back into the DB file when no reader needs older pages.
class Storage {
public:
    Storage(Vfs& vfs, const std::string& path);
    ~Storage();

    Snapshot beginRead();
    void endRead(const Snapshot& s);
    Page readPage(PageNo pgno, const Snapshot& s);
    // Appends the pages as one transaction and makes them visible. Returns the new snapshot.
    Snapshot commit(const std::map<PageNo, std::shared_ptr<Bytes>>& pages);
    bool checkpoint();  // returns false when readers are active
    void lockWriter() { writer_.lock(); }
    void unlockWriter() { writer_.unlock(); }
    StorageStats stats();
    void setAutoCheckpoint(std::uint32_t frames) { autoCheckpoint_ = frames; }
    [[nodiscard]] const std::string& path() const { return path_; }
    std::uint32_t walFrameCount();
    // Page numbers whose newest version lives in the WAL (for the storage view).
    std::vector<PageNo> walPages();

private:
    void recover();
    void resetWal();
    Page loadFromFile(PageNo pgno, std::uint32_t frame);
    void cachePut(std::uint64_t key, const Page& page);

    std::mutex mutex_;
    std::mutex writer_;
    std::unique_ptr<File> db_;
    std::unique_ptr<File> wal_;
    std::string path_;
    std::uint32_t salt1_ = 0;
    std::uint32_t salt2_ = 0;
    std::uint32_t checkpointSeq_ = 0;
    std::uint32_t mxFrame_ = 0;
    std::uint32_t cksum1_ = 0;
    std::uint32_t cksum2_ = 0;
    std::uint64_t generation_ = 1;
    std::unordered_map<PageNo, std::vector<std::uint32_t>> walIndex_;
    std::map<std::uint64_t, int> readers_;  // generation -> count
    // LRU cache keyed by (pgno << 32 | frame); frame 0 = DB file version.
    std::unordered_map<std::uint64_t, std::pair<Page, std::uint64_t>> cache_;
    std::uint64_t tick_ = 0;
    std::size_t cacheCapacity_ = 2048;
    std::uint32_t autoCheckpoint_ = 1000;
    StorageStats stats_;
};

// A read or write transaction over a snapshot. Writes are copy-on-write pages kept private until commit.
class Txn {
public:
    Txn(Storage& storage, bool write);
    ~Txn();
    Txn(const Txn&) = delete;
    Txn& operator=(const Txn&) = delete;

    [[nodiscard]] bool writable() const { return write_; }
    Page read(PageNo pgno);
    Bytes& modify(PageNo pgno);  // copy-on-write
    PageNo allocate();
    void release(PageNo pgno);
    Header header();
    void setHeader(const Header& h);
    void commit();
    void rollback();
    [[nodiscard]] bool finished() const { return done_; }
    [[nodiscard]] std::size_t dirtyPages() const { return dirty_.size(); }

    // Statement-level savepoints (cheap: copies the dirty-page map of shared pointers).
    // Statement-level savepoints: an undo log of the first change to each page since the savepoint.
    struct Savepoint {
        std::uint64_t epoch = 0;
    };
    Savepoint savepoint();
    void restore(Savepoint sp);

    static void initialise(Storage& storage);  // writes page 1 and the empty schema tree if the file is new

private:
    Storage& storage_;
    Snapshot snap_;
    bool write_;
    bool done_ = false;
    std::map<PageNo, std::shared_ptr<Bytes>> dirty_;
    std::map<PageNo, std::uint64_t> epochOf_;  // pages written since the last savepoint are private
    std::uint64_t epoch_ = 1;
    std::vector<std::pair<PageNo, std::shared_ptr<Bytes>>> undo_;  // (page, version before the savepoint or null)
    bool savepointActive_ = false;
};

// Little-endian helpers.
inline std::uint32_t get32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}
inline void put32(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v);
    p[1] = static_cast<std::uint8_t>(v >> 8);
    p[2] = static_cast<std::uint8_t>(v >> 16);
    p[3] = static_cast<std::uint8_t>(v >> 24);
}
inline std::uint16_t get16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}
inline void put16(std::uint8_t* p, std::uint16_t v) {
    p[0] = static_cast<std::uint8_t>(v);
    p[1] = static_cast<std::uint8_t>(v >> 8);
}

}  // namespace tq
