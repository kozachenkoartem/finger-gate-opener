#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace event_journal {
enum class Result { Ok, Invalid, Corrupt, Unavailable };
struct Cursor { uint32_t epoch = 0; uint64_t sequence = 0; };

inline constexpr size_t kSectorSize = 4096;
inline constexpr size_t kRecordSize = 512;
inline constexpr size_t kRecordSectors = 64;
inline constexpr size_t kRecordCapacity = 512;
inline constexpr size_t kDataOffset = 2 * kSectorSize;
inline constexpr size_t kPartitionSize = 67 * kSectorSize;

struct Record {
    Cursor id;
    std::array<uint8_t, kRecordSize> bytes{};
};
struct Page {
    std::vector<Record> events;
    Cursor next_after;
    bool has_more = false;
};

class Storage {
public:
    virtual ~Storage() = default;
    virtual size_t size() const = 0;
    virtual Result read(size_t offset, void* data, size_t size) const = 0;
    virtual Result write(size_t offset, const void* data, size_t size) = 0;
    virtual Result erase(size_t offset, size_t size) = 0;
};

class MemoryStorage final : public Storage {
public:
    MemoryStorage();
    size_t size() const override;
    Result read(size_t offset, void* data, size_t size) const override;
    Result write(size_t offset, const void* data, size_t size) override;
    Result erase(size_t offset, size_t size) override;
    void fail_after_write_bytes(size_t bytes);
    void fail_next_append() { fail_after_write_bytes(0); }
    void fail_next_commit() { fail_after_write_bytes(0); }
    void fail_after_erase_operations(size_t operations);
    void fail_next_erase() { fail_after_erase_operations(0); }
    void corrupt_byte(size_t offset);
private:
    static constexpr size_t kNoFailure = static_cast<size_t>(-1);
    std::vector<uint8_t> bytes_;
    size_t write_bytes_before_failure_ = kNoFailure;
    size_t erase_operations_before_failure_ = kNoFailure;
};

// Сравнение получает проверенные записи и не должно вызывать методы Store.
using Matcher = bool (*)(const Record&, const Record&);
using RecordSink = void (*)(const Record&, void*);
using ReserveSink = void (*)(size_t, void*);

class Store {
public:
    static constexpr size_t kSectorSize = event_journal::kSectorSize;
    static constexpr size_t kRecordSize = event_journal::kRecordSize;
    static constexpr size_t kRecordSectors = event_journal::kRecordSectors;
    static constexpr size_t kRecordCapacity = event_journal::kRecordCapacity;
    static constexpr size_t kDataOffset = event_journal::kDataOffset;
    static constexpr size_t kPartitionSize = event_journal::kPartitionSize;
    explicit Store(Storage& storage) : storage_(storage) {}
    Result initialize();
    Result append(Record* record);
    Result append_with_record(Record* record) { return append(record); }
    Result append_once(Record* record, Matcher matcher, bool* inserted);
    Result read_after(Cursor after, size_t limit, Page* page);
    Result visit_after(Cursor after, size_t limit, RecordSink sink, ReserveSink reserve, void* context,
                       Cursor* next_after, bool* has_more);
    Result clear();
private:
    struct Metadata;
    struct StoredRecord;
    Result load_records(std::vector<StoredRecord>* records) const;
    Result write_metadata(bool clearing, uint32_t epoch, uint64_t reserved_next);
    Result complete_clear();
    Result write_record(size_t offset, Record& record);
    Result append_locked(Record* record);
    bool initialized_ = false;
    bool clearing_ = false;
    uint32_t epoch_ = 0;
    uint64_t next_sequence_ = 0;
    uint64_t reserved_next_ = 0;
    uint64_t metadata_generation_ = 0;
    int metadata_slot_ = -1;
    Storage& storage_;
};
}
