// The file of a program as it lies there: little-endian numbers, the program headers, the names.
module okbc.front:file;

import std;

namespace okbc::front {

// Little-endian numbers of a file, nothing past its end.
struct File {
    std::vector<std::byte> bytes;

    bool holds(std::uint64_t at, std::uint64_t count) const {
        return at <= bytes.size() && bytes.size() - at >= count;
    }
    std::uint64_t get(std::uint64_t at, int count) const {
        std::uint64_t out = 0;
        if (holds(at, static_cast<std::uint64_t>(count)))
            for (int i = count - 1; i >= 0; --i)
                out = out << 8 |
                      std::to_integer<std::uint8_t>(bytes[at + static_cast<std::uint64_t>(i)]);
        return out;
    }
    void put(std::uint64_t at, std::uint64_t value, int count) {
        if (bytes.size() < at + static_cast<std::uint64_t>(count))
            bytes.resize(at + static_cast<std::uint64_t>(count));
        for (int i = 0; i < count; ++i)
            bytes[at + static_cast<std::uint64_t>(i)] = static_cast<std::byte>(value >> (8 * i));
    }
};

// The types of segments (PT_*) and how they may be used, the tags of the dynamic section (DT_*),
// and the sizes of the entries of the tables.
constexpr std::uint32_t kLoad = 1, kThreadLocal = 7;
constexpr std::uint32_t kNull = 0, kDynamic = 2, kInterp = 3, kNote = 4, kPhdr = 6,
                        kFrameSearch = 0x6474e550;
constexpr std::uint32_t kRead = 4, kWrite = 2, kExecute = 1;
constexpr std::int64_t kNeeded = 1, kHash = 4, kStrtab = 5, kSymtab = 6, kRela = 7, kRelaSize = 8,
                       kRelaEntrySize = 9, kStrSize = 10, kSymbolEntrySize = 11, kSharedName = 14,
                       kVersym = 0x6ffffff0;
constexpr std::uint32_t kHeaderSize = 56, kSectionSize = 64, kSymbolSize = 24;

struct Segment {
    std::uint32_t type{0}, flags{0};
    std::uint64_t offset{0}, address{0}, file_size{0}, size{0}, align{0};
};

// Where a translation can have memory: below 2 GiB.
constexpr std::uint64_t kMostAddress = std::uint64_t{1} << 31;
inline bool within_reach(const Segment& segment) {
    return segment.address <= kMostAddress && segment.size <= kMostAddress - segment.address;
}

inline Segment segment_at(const File& file, std::uint64_t at) {
    return {static_cast<std::uint32_t>(file.get(at, 4)),
            static_cast<std::uint32_t>(file.get(at + 4, 4)),
            file.get(at + 8, 8),
            file.get(at + 16, 8),
            file.get(at + 32, 8),
            file.get(at + 40, 8),
            file.get(at + 48, 8)};
}
inline void put_segment(File& file, std::uint64_t at, const Segment& segment) {
    file.put(at, segment.type, 4), file.put(at + 4, segment.flags, 4),
        file.put(at + 8, segment.offset, 8), file.put(at + 16, segment.address, 8),
        file.put(at + 24, segment.address, 8), file.put(at + 32, segment.file_size, 8),
        file.put(at + 40, segment.size, 8), file.put(at + 48, segment.align, 8);
}

constexpr std::uint16_t kUndefined = 0,
                        kDefined = 1;  // a section index that is neither: defined where it says
constexpr std::uint8_t kGlobal = 1, kWeak = 2, kObject = 1, kFunction = 2, kVariableOfThread = 6;
struct Symbol {
    std::uint32_t name{0};
    std::uint8_t info{0}, other{0};
    std::uint16_t section{0};
    std::uint64_t value{0}, size{0};

    std::uint8_t binding() const {
        return info >> 4;
    }
    std::uint8_t type() const {
        return info & 0xf;
    }
};

// A table of relocations in the file; `of_calls`: of the addresses that calls go by (DT_JMPREL).
struct Relocations {
    std::uint64_t at{0}, size{0};
    bool of_calls{false};
};
constexpr std::uint32_t kRelaEntry = 24;

// What another image offers under a name.
struct Offered {
    bool weak{false};
    std::uint64_t size{0};
};

}  // namespace okbc::front
