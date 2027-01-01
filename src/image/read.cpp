// Reading an image. The file is somebody else's: every offset is held to its size.
module okbc.image;

import std;
import openkal.ld;

namespace okbc::image {

std::array<std::uint8_t, 32> digest_of(std::span<const std::byte> bytes) {
    std::array<std::uint8_t, 32> out{};
    okld_sha256(bytes.data(), bytes.size(), out.data());
    return out;
}

namespace {

// Little-endian numbers out of bytes, nothing past their end.
struct Bytes {
    std::span<const std::byte> all;

    bool holds(std::uint64_t at, std::uint64_t count) const {
        return at <= all.size() && all.size() - at >= count;
    }
    std::uint64_t number(std::uint64_t at, int count) const {
        std::uint64_t out = 0;
        for (int i = count - 1; i >= 0; --i)
            out = out << 8 | std::to_integer<std::uint8_t>(all[at + static_cast<std::uint64_t>(i)]);
        return out;
    }
    std::uint8_t u8(std::uint64_t at) const {
        return static_cast<std::uint8_t>(number(at, 1));
    }
    std::uint16_t u16(std::uint64_t at) const {
        return static_cast<std::uint16_t>(number(at, 2));
    }
    std::uint32_t u32(std::uint64_t at) const {
        return static_cast<std::uint32_t>(number(at, 4));
    }
    std::uint64_t u64(std::uint64_t at) const {
        return number(at, 8);
    }
};

// The kinds of a symbol as okld.h states them, which a module cannot give.
constexpr int kObjectSymbol = 1, kFunctionSymbol = 2;

constexpr std::uint64_t kMostSpan = std::uint64_t{1} << 31;
// What an image takes in memory and does not have in its file, at most: it is made of zeros here.
constexpr std::uint64_t kMostNotInFile = std::uint64_t{1} << 29;
// And what lies between its segments and in neither, at most.
constexpr std::uint64_t kMostBetween = std::uint64_t{1} << 26;
// More than any linker writes of each, so that a damaged image does not make the work of them
// large.
constexpr std::size_t kMostSegments = 64, kMostDynamicEntries = 4096, kMostSoname = 4096,
                      kMostAugmentation = 16, kMostExceptionTable = std::size_t{1} << 22;

struct Header {
    std::uint64_t address{0}, offset{0}, file_size{0}, size{0};
    std::uint32_t type{0}, flags{0};
};
constexpr std::uint32_t kLoad = 1, kDynamic = 2, kNote = 4, kThreadLocal = 7,
                        kFrameSearch = 0x6474e550;
constexpr std::uint32_t kExecutable = 1;

std::unexpected<Refusal> refuse(std::string rule, std::uint64_t address, std::string what) {
    return std::unexpected(Refusal{std::move(rule), address, std::move(what)});
}

// The pointer encodings of `.eh_frame` (DWARF, as the Linux Standard Base states them).
class Frames {
public:
    Frames(const Bytes& memory, std::uint64_t data_base) : memory_{memory}, data_base_{data_base} {}

    std::optional<std::uint64_t> leb(std::uint64_t& at, bool by_sign) const {
        std::uint64_t out = 0;
        int shift = 0;
        for (;;) {
            if (!memory_.holds(at, 1) || shift >= 64)
                return std::nullopt;
            const auto byte = memory_.u8(at++);
            out |= static_cast<std::uint64_t>(byte & 0x7f) << shift;
            shift += 7;
            if (!(byte & 0x80)) {
                if (by_sign && shift < 64 && (byte & 0x40))
                    out |= ~std::uint64_t{0} << shift;
                return out;
            }
        }
    }

    // The number written at `at` in `encoding`, `at` moved past it. Indirect ones are not followed.
    std::optional<std::uint64_t> read(std::uint64_t& at, std::uint8_t encoding) const {
        if (encoding == 0xff)
            return std::nullopt;
        const auto from = at;
        std::uint64_t value = 0;
        int size = 0;
        bool by_sign = false;
        switch (encoding & 0x0f) {
            case 0x00:
                size = 8;
                break;
            case 0x02:
                size = 2;
                break;
            case 0x03:
                size = 4;
                break;
            case 0x04:
                size = 8;
                break;
            case 0x0a:
                size = 2, by_sign = true;
                break;
            case 0x0b:
                size = 4, by_sign = true;
                break;
            case 0x0c:
                size = 8;
                break;
            case 0x01:
            case 0x09:
                {
                    const auto read = leb(at, (encoding & 0x0f) == 0x09);
                    if (!read)
                        return std::nullopt;
                    value = *read;
                    break;
                }
            default:
                return std::nullopt;
        }
        if (size) {
            if (!memory_.holds(at, static_cast<std::uint64_t>(size)))
                return std::nullopt;
            value = memory_.number(at, size);
            if (by_sign && size < 8 && (value >> (size * 8 - 1) & 1))
                value |= ~std::uint64_t{0} << (size * 8);
            at += static_cast<std::uint64_t>(size);
        }
        switch (encoding & 0x70) {
            case 0x00:
                break;
            case 0x10:
                value += from;
                break;
            case 0x30:
                value += data_base_;
                break;
            default:
                return std::nullopt;
        }
        return value;
    }

    struct Entry {
        std::uint64_t address{0}, size{0};
        bool unwinds{false};
        std::uint64_t lsda{0};
    };

    // The call sites with a landing pad of the table of exceptions at `at`, of the function that
    // begins at `begin` (the Itanium C++ ABI's language-specific data area, as GCC and LLVM write
    // it).
    std::optional<std::vector<CallSite>> sites(std::uint64_t at, std::uint64_t begin) const {
        if (!memory_.holds(at, 2))
            return std::nullopt;
        std::uint64_t base = begin;
        if (const auto encoding = memory_.u8(at++); encoding != 0xff) {
            const auto given = read(at, encoding);
            if (!given)
                return std::nullopt;
            base = *given;
        }
        if (!memory_.holds(at, 1))
            return std::nullopt;
        if (memory_.u8(at++) != 0xff && !leb(at, false))
            return std::nullopt;  // where the table of types lies
        if (!memory_.holds(at, 1))
            return std::nullopt;
        const auto encoding = memory_.u8(at++);
        const auto length = leb(at, false);
        if (!length || *length > kMostExceptionTable || !memory_.holds(at, *length))
            return std::nullopt;
        std::vector<CallSite> out;
        for (const auto end = at + *length; at < end;) {
            const auto from = read(at, encoding), size = read(at, encoding),
                       pad = read(at, encoding);
            if (!from || !size || !pad || !leb(at, false))
                return std::nullopt;  // the last: what to do there
            if (*pad)
                out.push_back({begin + *from, begin + *from + *size, base + *pad});
        }
        return out;
    }

    // The frame description at `at`, read with what its common entry says of how it is written.
    std::optional<Entry> entry(std::uint64_t at) const {
        if (!memory_.holds(at, 8))
            return std::nullopt;
        std::uint64_t length = memory_.u32(at);
        at += 4;
        if (length == 0xffff'ffff) {
            if (!memory_.holds(at, 8))
                return std::nullopt;
            at += 8;
        }
        const auto back = memory_.u32(at);
        if (back == 0 || back > at)
            return std::nullopt;  // a common entry, not a description
        const auto common = this->common(at - back);
        if (!common)
            return std::nullopt;
        at += 4;
        const auto begin = read(at, common->pointers);
        const auto size = read(at, common->pointers & 0x0f);
        if (!begin || !size)
            return std::nullopt;
        Entry out{*begin, *size, false};
        if (common->augmented) {
            const auto length_of = leb(at, false);
            if (length_of && common->lsda != 0xff) {
                auto from = at;
                const auto lsda = read(from, common->lsda);
                out.unwinds = lsda && *lsda != 0 && !(common->lsda == 0x00 && *lsda == 0);
                if (out.unwinds)
                    out.lsda = *lsda;
            }
        }
        return out;
    }
private:
    struct Common {
        std::uint8_t pointers{0}, lsda{0xff};
        bool augmented{false};
    };
    std::optional<Common> common(std::uint64_t at) const {
        if (!memory_.holds(at, 9))
            return std::nullopt;
        if (memory_.u32(at) == 0xffff'ffff)
            at += 8;
        at += 4;
        if (memory_.u32(at) != 0)
            return std::nullopt;
        at += 4;
        const auto version = memory_.u8(at++);
        std::string augmentation;
        while (memory_.holds(at, 1) && memory_.u8(at) && augmentation.size() < kMostAugmentation)
            augmentation += static_cast<char>(memory_.u8(at++));
        ++at;
        if (!leb(at, false) || !leb(at, true))
            return std::nullopt;
        if (version == 1)
            ++at;
        else if (!leb(at, false))
            return std::nullopt;
        Common out;
        if (augmentation.starts_with('z')) {
            out.augmented = true;
            if (!leb(at, false))
                return std::nullopt;
            for (const char each : augmentation.substr(1)) {
                if (!memory_.holds(at, 1))
                    return std::nullopt;
                if (each == 'L')
                    out.lsda = memory_.u8(at++);
                else if (each == 'R')
                    out.pointers = memory_.u8(at++);
                else if (each == 'P') {
                    const auto encoding = memory_.u8(at++);
                    if (!read(at, encoding & 0x7f))
                        return std::nullopt;
                }
            }
        }
        return out;
    }

    const Bytes& memory_;
    std::uint64_t data_base_;
};

// Every entry of the search table of `.eh_frame_hdr`, at `at`.
std::optional<std::vector<Frames::Entry>> search_table(const Bytes& memory, std::uint64_t at) {
    if (!memory.holds(at, 4) || memory.u8(at) != 1)
        return std::nullopt;
    const auto frame_encoding = memory.u8(at + 1), count_encoding = memory.u8(at + 2),
               table_encoding = memory.u8(at + 3);
    const Frames frames{memory, at};
    auto from = at + 4;
    if (!frames.read(from, frame_encoding))
        return std::nullopt;
    const auto count = frames.read(from, count_encoding);
    if (!count || table_encoding == 0xff || *count > memory.all.size() / 4)
        return std::nullopt;
    std::vector<Frames::Entry> out;
    for (std::uint64_t i = 0; i < *count; ++i) {
        const auto begin = frames.read(from, table_encoding);
        const auto where = frames.read(from, table_encoding);
        if (!begin || !where)
            return std::nullopt;
        auto entry = frames.entry(*where);
        if (!entry)
            return std::nullopt;
        if (entry->address != *begin)
            return std::nullopt;
        out.push_back(*entry);
    }
    return out;
}

struct Gathered {
    Image image;
    std::unordered_map<std::string, std::uint32_t> numbers;       // of the imports
    std::unordered_map<std::uint32_t, std::uint32_t> import_at;   // by the symbol's number
    std::unordered_map<std::uint32_t, Definition> definition_at;  // likewise
    std::unordered_map<std::string, std::uint32_t> weak;          // numbers of the weak names
    std::unordered_map<std::uint64_t, std::string> names;         // of addresses, by symbols
    std::string wrong;  // the first thing that did not hold while walking
};

std::uint32_t import_of(Gathered& gathered, std::string_view name, std::string_view version,
                        bool weak, bool object) {
    const auto [at, made] =
        gathered.numbers.try_emplace(std::format("{}@{}", name, version),
                                     static_cast<std::uint32_t>(gathered.image.imports.size()));
    if (made)
        gathered.image.imports.push_back({.name = std::string{name},
                                          .weak = weak,
                                          .object = object,
                                          .version = std::string{version},
                                          .own = {}});
    return at->second;
}

// The note of okbc's front end, where a segment of notes has it: the functions that stand for the
// system. Where the thread pointer was read or set, or a system call made, there is a branch to
// what only a processor goes through; it is read here as the instruction that it stands for. What
// is wrong with it, or nothing.
std::string take_note(Image& image, std::span<const std::byte> bytes, std::uint64_t at,
                      std::uint64_t size) {
    constexpr std::uint64_t kHead = 12, kOwner = 8, kNumbers = 11, kPlaceWords = 5;
    constexpr std::uint32_t kPointerRead = 0xd53bd040, kTaken = 0xaa0003e0;   // mrs; mov xN, x0
    constexpr std::uint32_t kPointerSet = 0xd51bd040, kGiven = 0xaa0003e0;    // msr; mov x0, xN
    constexpr std::uint32_t kSystemCall = 0xd4000001, kNothing = 0xd503201f;  // svc #0; nop
    const Bytes file{bytes}, memory{image.memory};
    const auto end = at + size;
    for (; file.holds(at, kHead) && at + kHead <= end;) {
        const std::uint64_t owner = file.u32(at), length = file.u32(at + 4);
        const auto type = file.u32(at + 8);
        const auto told = at + kHead + (owner + 3) / 4 * 4;
        at = told + (length + 3) / 4 * 4;
        if (owner != 5 || type != 1 || !file.holds(told - kOwner, kOwner + length) ||
            file.u64(told - kOwner) != 0x6362'6b6f)  // "okbc"
            continue;
        if (length != kNumbers * 8)
            return "its front end was another version of okbc: the image is to be made again";
        if (!image.systems.empty())
            return "it has two notes of okbc's front end";
        const auto number = [&](std::uint64_t i) { return file.u64(told + 8 * i); };
        System system{.image = {0, image.memory.size()},
                      .find = number(0),
                      .leave = number(1),
                      .own = number(2),
                      .named = number(3),
                      .call = number(4),
                      .pointed = number(8) != 0,
                      .told = number(9)};
        image.only_at = number(10);
        if (image.only_at % 65536 || image.only_at > kMostSpan)
            return "the note of okbc's front end has it lie where no image can";
        if (system.told % 8 || !memory.holds(system.told, 8))
            return "the note of okbc's front end names a word where none is";
        for (const auto each : {system.find, system.leave, system.own, system.named, system.call})
            if (each && (!image.in_code(each) || each % 4))
                return "the note of okbc's front end names a function where no code is";
        if (!system.find && (system.leave || system.own || system.pointed))
            return "the note of okbc's front end has no function that finds a thread's variables";
        const auto apart = number(5), places = number(6), last = number(7);
        if (last) {
            const auto range = std::ranges::find_if(image.code, [&](const Range& each) {
                return each.holds(apart);
            });
            if (range == image.code.end() || apart % 4 || places % 4 || places < apart ||
                last < places || last != range->end || (last - places) % (4 * kPlaceWords))
                return "the note of okbc's front end names code where there is none";
            for (auto from = places; from < last; from += 4 * kPlaceWords) {
                const auto given = memory.u32(from + 4), taken = memory.u32(from + 8),
                           back = memory.u32(from + 16);
                const auto behind = from + 16 +
                                    static_cast<std::uint64_t>(static_cast<std::int64_t>(
                                        static_cast<std::int32_t>(back << 6) >> 4));
                const auto place = behind - 4;
                const auto there = 0x14000000 | ((from - place) >> 2 & 0x3ffffff);
                const bool reads = (taken & ~0x1fu) == kTaken && system.find,
                           calls = taken == kNothing && system.call,
                           sets = taken >> 26 == 0x25 && system.find &&  // bl
                                  (given & ~0x1f0000u) == kGiven;
                if ((!reads && !calls && !sets) || back >> 26 != 5 || !image.in_code(place) ||
                    !memory.holds(place, 4) || memory.u32(place) != there)
                    return "the note of okbc's front end names an instruction that is not there";
                const auto stood = calls  ? kSystemCall
                                   : sets ? kPointerSet | (given >> 16 & 0x1f)
                                          : kPointerRead | (taken & 0x1f);
                std::memcpy(image.memory.data() + place, &stood, 4);
            }
            range->end = apart;
        }
        image.systems.push_back(system);
    }
    return {};
}

// An image that holds at one address has no relocations for its own: a word that reads as an
// address of the image there is taken for one. It stays what it is, the image being nowhere else;
// what is learned is where functions and the cases of switches are. No two instructions read so,
// for the second would be 0.
void find_addresses(Image& image) {
    std::unordered_set<std::uint64_t> known;
    for (const auto& each : image.pointers)
        known.insert(each.at);
    const Bytes memory{image.memory};
    for (std::uint64_t at = 0; memory.holds(at, 8); at += 8) {
        const auto value = memory.u64(at) - image.only_at;
        if (value >= image.memory.size() || known.contains(at) ||
            (image.in_code(value) && value % 4))
            continue;
        image.pointers.push_back({.at = at, .value = value});
    }
}

// A linker that goes round an erratum of a processor moves an instruction out of line: a branch
// stands in its place, to the instruction and a branch back. It is read here where it was.
void take_back_moved(Image& image) {
    const Bytes memory{image.memory};
    const auto goes = [&](std::uint64_t at) -> std::optional<std::uint64_t> {
        const auto word = memory.holds(at, 4) ? memory.u32(at) : 0;
        if (word >> 26 != 5)  // B
            return std::nullopt;
        return at + static_cast<std::uint64_t>(
                        static_cast<std::int64_t>(static_cast<std::int32_t>(word << 6) >> 4));
    };
    for (const auto& range : image.code)
        for (auto at = (range.begin + 3) / 4 * 4; at + 4 <= range.end; at += 4) {
            const auto there = goes(at);
            if (!there || !image.in_code(*there) || goes(*there + 4) != at + 4)
                continue;
            // One that means the same wherever it stands: no branch, and no address counted from
            // its own.
            const auto moved = memory.u32(*there);
            const bool branches = (moved & 0x1c000000) == 0x14000000,
                       counts =
                           (moved & 0x1f000000) == 0x10000000 || (moved & 0x3b000000) == 0x18000000;
            if (!branches && !counts)
                std::memcpy(image.memory.data() + at, &moved, 4);
        }
}

}  // namespace

std::expected<Image, Refusal> read(std::span<const std::byte> bytes, bool recorded_only,
                                   std::uint64_t only_at) {
    const Bytes file{bytes};
    okld_why why{};
    okld_info info{};
    if (okld_read(bytes.data(), bytes.size(), &info, &why) != 0)
        return refuse("", 0, why.text);
    if (info.machine != 183 || !file.holds(0, 64) || file.u8(4) != 2 || file.u8(5) != 1)
        return refuse("", 0, "it is not an image of aarch64");
    if (file.u16(16) != 3)
        return refuse("T-2", 0, "it is not position-independent (ET_DYN)");

    const auto headers_at = file.u64(32), header_size = std::uint64_t{file.u16(54)},
               header_count = std::uint64_t{file.u16(56)};
    if (header_size < 56 || !file.holds(headers_at, header_size * header_count))
        return refuse("", 0, "its program headers do not lie in the file");
    std::vector<Header> headers;
    for (std::uint64_t i = 0; i < header_count; ++i) {
        const auto at = headers_at + i * header_size;
        headers.push_back({.address = file.u64(at + 16),
                           .offset = file.u64(at + 8),
                           .file_size = file.u64(at + 32),
                           .size = file.u64(at + 40),
                           .type = file.u32(at),
                           .flags = file.u32(at + 4)});
    }

    Gathered gathered;
    auto& image = gathered.image;
    image.digest = digest_of(bytes);
    image.openkal = info.has_requirements != 0;
    image.only_at = only_at;

    std::uint64_t span = 0, not_in_file = 0;
    std::size_t segments = 0;
    for (const auto& each : headers) {
        if (each.type == kThreadLocal && each.size)
            return refuse("", each.address,
                          "it has thread-local storage of its own, which an image does not");
        if (each.type != kLoad)
            continue;
        if (each.file_size > each.size || !file.holds(each.offset, each.file_size) ||
            each.address > kMostSpan || each.size > kMostSpan)
            return refuse("", each.address,
                          "a loadable segment does not lie in the file, or lies beyond 2 GiB");
        span = std::max(span, each.address + each.size);
        not_in_file += each.size - each.file_size;
        if (not_in_file > kMostNotInFile)
            return refuse("", each.address, "more than 512 MiB of it is not in the file");
        if (++segments > kMostSegments)
            return refuse("", each.address, "it has more than 64 loadable segments");
    }
    if (span == 0 || span > kMostSpan)
        return refuse("", 0, "it has nothing to load, or more than 2 GiB of it");
    if (span > bytes.size() + not_in_file + kMostBetween)
        return refuse("", 0, "more than 64 MiB lies between its segments");
    image.memory.assign(span, std::byte{0});
    for (const auto& each : headers) {
        if (each.type != kLoad)
            continue;
        std::ranges::copy(bytes.subspan(each.offset, each.file_size),
                          image.memory.begin() + static_cast<std::ptrdiff_t>(each.address));
        if (each.flags & kExecutable)
            image.code.push_back({each.address, each.address + each.file_size});
    }
    // Who finds the image in memory has no file: its header there says where the program headers
    // lie from its base (M-2).
    if (span >= 64 && std::ranges::equal(std::span(image.memory).first(64), bytes.first(64)))
        for (const auto& each : headers)
            if (each.type == kLoad && headers_at >= each.offset &&
                headers_at - each.offset < each.file_size) {
                const auto at = each.address + (headers_at - each.offset);
                std::memcpy(image.memory.data() + 32, &at, 8);
                break;
            }
    for (const auto& each : headers)
        if (each.type == kNote)
            if (const auto said = take_note(image, bytes, each.offset, each.file_size);
                !said.empty())
                return refuse("", each.address, said);
    take_back_moved(image);
    const Bytes memory{image.memory};

    // The dynamic table: what runs before and after, and whether anything writes the code.
    std::unordered_map<std::uint64_t, std::uint64_t> dynamic;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> entries_of;  // of the table, as written
    const auto table = std::ranges::find(headers, kDynamic, &Header::type);
    if (table != headers.end())
        for (auto at = table->address;
             memory.holds(at, 16) && memory.u64(at) != 0 && entries_of.size() < kMostDynamicEntries;
             at += 16)
            entries_of.push_back({memory.u64(at), memory.u64(at + 8)});
    for (const auto& [tag, value] : entries_of)
        dynamic.try_emplace(tag, value);
    constexpr std::uint64_t kNeeded = 1, kStringTable = 5, kInit = 12, kFini = 13, kSharedName = 14,
                            kTextRelocations = 22, kInitArray = 25, kFiniArray = 26,
                            kInitArraySize = 27, kFiniArraySize = 28, kFlags = 30;
    if (dynamic.contains(kTextRelocations) || (dynamic.contains(kFlags) && dynamic[kFlags] & 4))
        return refuse("T-2", 0, "its code is written by relocations");
    const auto string_at = [&](std::uint64_t offset) {
        std::string out;
        for (auto at = dynamic[kStringTable] + offset;
             memory.holds(at, 1) && memory.u8(at) && out.size() < kMostSoname; ++at)
            out.push_back(static_cast<char>(memory.u8(at)));
        return out;
    };
    if (dynamic.contains(kSharedName))
        image.soname = string_at(dynamic[kSharedName]);
    // The table lies within what is loaded, whatever its header says of its size.
    if (table != headers.end() && table->address < image.memory.size())
        image.dynamic = table->address,
        image.dynamic_size =
            std::min<std::uint64_t>(table->size, image.memory.size() - table->address);
    for (const auto& [tag, value] : entries_of)
        if (tag == kNeeded)
            image.needed.push_back(string_at(value));

    // Names: the dynamic ones, and the symbol table's where there is one.
    if (okld_dynamic_symbols(
            bytes.data(), bytes.size(),
            [](const okld_symbol_entry* entry, void* context) {
                auto& into = *static_cast<Gathered*>(context);
                if (!*entry->name)
                    return;
                const std::string_view version = entry->version ? entry->version : "";
                if (!entry->defined) {
                    into.import_at[entry->number] =
                        import_of(into, entry->name, version, entry->weak != 0,
                                  entry->kind == kObjectSymbol);
                    return;
                }
                const Definition made{.address = entry->value, .weak = entry->weak != 0};
                into.definition_at[entry->number] = made;
                if (!version.empty())
                    into.image.defined.try_emplace(std::format("{}@{}", entry->name, version),
                                                   made);
                if (!entry->hidden)
                    into.image.defined.try_emplace(entry->name, made);
                if (entry->kind == kFunctionSymbol && into.image.in_code(entry->value) &&
                    !entry->hidden) {
                    into.image.exports.push_back({entry->name, entry->value});
                    into.names.try_emplace(entry->value, entry->name);
                }
            },
            &gathered, &why) != 0)
        return refuse("", 0, why.text);
    okld_symbols(
        bytes.data(), bytes.size(),
        [](okld_u64 value, okld_u64, const char* name, void* context) {
            auto& into = *static_cast<Gathered*>(context);
            // `$x` and `$d` mark what lies there, and name nothing.
            if (*name != '$' && into.image.in_code(value))
                into.names.try_emplace(value, name);
        },
        &gathered);

    if (okld_relocations(
            bytes.data(), bytes.size(),
            [](const okld_relocation_entry* entry, void* context) {
                auto& into = *static_cast<Gathered*>(context);
                auto& image = into.image;
                if (image.memory.size() < 8 || entry->address > image.memory.size() - 8) {
                    into.wrong = "a relocation writes past the image";
                    return;
                }
                for (const auto& range : image.code)
                    if (range.holds(entry->address))
                        into.wrong = "a relocation writes the code";
                Pointer made{.at = entry->address, .value = entry->addend};
                if (entry->symbol && !*entry->symbol)
                    made.absolute = true;
                else if (entry->symbol) {
                    const auto own = into.definition_at.find(entry->number);
                    const auto other = into.import_at.find(entry->number);
                    if (own != into.definition_at.end()) {
                        made.value = own->second.address + entry->addend;
                        if (own->second.weak && image.defined.contains(entry->symbol)) {
                            const auto [at, is_new] =
                                into.weak.try_emplace(entry->symbol, static_cast<std::uint32_t>(
                                                                         image.weak.size()));
                            if (is_new)
                                image.weak.emplace_back(entry->symbol);
                            made.weak = at->second;
                        }
                    } else {
                        made.import_index = other != into.import_at.end()
                                                ? other->second
                                                : import_of(into, entry->symbol, "", false, false);
                    }
                }
                image.pointers.push_back(made);
            },
            &gathered, &why) != 0)
        return refuse("", 0, why.text);
    if (!gathered.wrong.empty())
        return refuse("T-2", 0, gathered.wrong);
    if (image.only_at)
        find_addresses(image);

    // Where the functions begin.
    const auto search = std::ranges::find(headers, kFrameSearch, &Header::type);
    if (recorded_only && search == headers.end())
        return refuse("T-1", 0, "it has no search table of .eh_frame_hdr");
    const auto entries = search == headers.end()
                             ? std::optional<std::vector<Frames::Entry>>{std::in_place}
                             : search_table(memory, search->address);
    if (!entries)
        return refuse("T-1", search->address, "the search table of .eh_frame_hdr cannot be read");
    std::map<std::uint64_t, Function> functions;
    std::vector<Range> recorded;
    for (const auto& each : *entries) {
        const auto in = std::ranges::find_if(image.code, [&](const Range& code) {
            return code.holds(each.address);
        });
        if (in == image.code.end())
            continue;
        if (each.size > in->end - each.address)
            return refuse("T-1", each.address, "the record of a function reaches past its code");
        functions[each.address] = {.address = each.address,
                                   .size = each.size,
                                   .name = {},
                                   .unwinds = each.unwinds,
                                   .pads = {},
                                   .sites = {}};
        if (each.lsda) {
            auto sites = Frames{memory, search->address}.sites(each.lsda, each.address);
            if (!sites)
                return refuse("T-1", each.address,
                              "the table of exceptions of a function cannot be read");
            auto& function = functions[each.address];
            for (const auto& site : *sites)
                function.pads.push_back(site.pad);
            std::ranges::sort(function.pads);
            function.pads.erase(std::ranges::unique(function.pads).begin(), function.pads.end());
            function.sites = std::move(*sites);
        }
        recorded.push_back({each.address, each.address + each.size});
    }
    std::ranges::sort(recorded, {}, &Range::begin);
    const auto within_recorded = [&](std::uint64_t address) {
        const auto after = std::ranges::upper_bound(recorded, address, {}, &Range::begin);
        return after != recorded.begin() && std::prev(after)->holds(address);
    };
    const auto begins = [&](std::uint64_t address) {
        if (address && image.in_code(address))
            functions.try_emplace(address, Function{.address = address, .size = 0, .name = {}});
    };
    // What the dynamic table and the dynamic names say begins a function.
    image.entry = info.entry;
    begins(info.entry);
    for (const auto tag : {kInit, kFini})
        if (dynamic.contains(tag))
            begins(dynamic[tag]);
    for (const auto& each : image.exports)
        begins(each.address);
    std::unordered_map<std::uint64_t, std::size_t> pointer_at;
    for (std::size_t i = 0; i < image.pointers.size(); ++i)
        pointer_at[image.pointers[i].at] = i;
    for (const auto [array, size] :
         {std::pair{kInitArray, kInitArraySize}, std::pair{kFiniArray, kFiniArraySize}}) {
        if (!dynamic.contains(array))
            continue;
        const auto count = std::min<std::uint64_t>(dynamic[size], image.memory.size()) / 8;
        for (std::uint64_t i = 0, at = dynamic[array]; i < count; ++i, at += 8)
            if (const auto found = pointer_at.find(at); found != pointer_at.end())
                begins(image.pointers[found->second].value);
    }
    // A pointer of data into code that no description covers is to a function that has none. Only
    // where the described functions of a segment lie: a segment that is executed may also hold
    // constants (a library of Linux does), which are no code, and there may be more than one such
    // segment.
    std::vector<Range> described;
    for (const auto& segment : image.code) {
        Range spans{segment.end, segment.begin};
        for (const auto& each : recorded)
            if (segment.holds(each.begin))
                spans.begin = std::min(spans.begin, each.begin),
                spans.end = std::max(spans.end, each.end);
        if (spans.begin < spans.end)
            described.push_back(spans);
    }
    for (const auto& each : image.pointers) {
        if (image.only_at)
            break;  // which of them are is not known
        if (each.import_index != kNone || each.absolute || each.value % 4 ||
            within_recorded(each.value))
            continue;
        if (std::ranges::any_of(described,
                                [&](const Range& spans) { return spans.holds(each.value); }))
            begins(each.value);
    }

    for (auto& [address, function] : functions) {
        if (const auto found = gathered.names.find(address); found != gathered.names.end())
            function.name = found->second;
        image.functions.push_back(std::move(function));
    }
    gathered.image.names = std::move(gathered.names);
    return std::move(gathered.image);
}

}  // namespace okbc::image
