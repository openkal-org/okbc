// The image written from a program of Linux. The program's bytes keep their places; after them come
// the tables that are written anew (the program headers, the note of the format, the search table
// of the functions, the dynamic names and relocations with what is added to them), the front end's
// code, and the words it writes into.
//
// The code of the front end is small and stands between the two ways of starting a program. The
// loader enters the image at a function of no parameters; it hands `okrt_main` the program's way
// in. `okrt_main` calls that with the arguments and the environment; it keeps them and goes to the
// program's `_start`, as Linux would, with a stack that holds none.
// `__libc_start_main`, which `_start` calls, takes them back, calls `main` and ends the program
// with what it gives.
//
// A program linked statically has its `__libc_start_main` within, and its C library: it is begun as
// Linux begins it (statics.cppm).
module okbc.front;

import std;
import openkal.ld;
import okbc.image;
import okbc.aarch64;
import :code;
import :file;
import :system;
import :fixed;
import :statics;

namespace okbc::front {

namespace {

constexpr std::uint64_t kAlign = 65536;
constexpr std::int64_t kVersionDefined = 0x6ffffffc, kVersionNeeded = 0x6ffffffe;  // and + 1
constexpr std::int64_t kGnuHash = 0x6ffffef5;
constexpr std::int64_t kDescriptorStub = 0x6ffffef6, kDescriptorWord = 0x6ffffef7;
constexpr std::int64_t kShortRelaSize = 35;  // DT_RELRSZ
// DT_INIT and DT_FINI, and the arrays of functions: what a loader runs before and after a program.
constexpr std::array<std::int64_t, 8> kBeforeAndAfter{12, 13, 25, 26, 27, 28, 32, 33};
constexpr std::uint32_t kGlobDat = 1025, kJumpSlot = 1026, kRelative = 1027;
constexpr std::uint32_t kNoSuchCall = 38;  // ENOSYS

std::unexpected<Problem> wrong(std::string what) {
    return std::unexpected(Problem{std::move(what)});
}

// The instructions of each piece, and how many words each takes, which is fixed so that addresses
// can be settled first.
constexpr std::uint32_t kEntryWords = 4, kShimWords = 10, kStartWords = 11, kMissingWords = 8,
                        kNothingWords = 2;

void entry(Code& code, std::uint64_t shim, std::uint64_t okrt_main) {
    code.adr(0, shim);
    code.load(16, okrt_main);
    code.word(0xd61f0200);  // br x16
}
// The program's way in as `okrt_main` calls it: the arguments and the environment kept, `_start`
// gone to with a stack that holds no argument.
void shim(Code& code, std::uint64_t saved, std::uint64_t start) {
    code.address(3, saved);
    code.word(0xa9000460);  // stp x0, x1, [x3]
    code.word(0xf9000862);  // str x2, [x3, #16]
    code.word(0xd10083ff);  // sub sp, sp, #32
    code.word(0xa9007fff);  // stp xzr, xzr, [sp]
    code.word(0xa9017fff);  // stp xzr, xzr, [sp, #16]
    code.branch(start);
    while (code.words.size() % kShimWords)
        code.word(0xd4200000);  // brk
}
void start_main(Code& code, std::uint64_t saved, std::uint64_t exit) {
    code.word(0xaa0003f3);  // mov x19, x0
    code.address(3, saved);
    code.word(0xa9400460);  // ldp x0, x1, [x3]
    code.word(0xf9400862);  // ldr x2, [x3, #16]
    code.call_register(19);
    code.load(16, exit);
    code.call_register(16);
    code.word(0xd4200000);  // brk: exit does not come back
    while (code.words.size() % kStartWords)
        code.word(0xd4200000);
}
// What a C library leaves to the files a program begins and ends with, for it tells the images of a
// process apart: a function of each image's own over one of the library's.
struct Over {
    std::string_view name, over;
};
constexpr std::array<Over, 2> kOver{
    {{"atexit", "__cxa_atexit"}, {"pthread_atfork", "__register_atfork"}}};
// `atexit(function)` is `__cxa_atexit(function, 0, 0)`: the argument the function is then given, it
// does not take. `pthread_atfork(before, here, there)` is `__register_atfork` of the three and
// `own`, an address of the image. The library's function has its address at `target`.
void over(Code& code, const Over& which, std::uint64_t target, std::uint64_t own) {
    if (which.name == "atexit") {
        code.word(0xd2800001);  // mov x1, #0
        code.word(0xd2800002);  // mov x2, #0
    } else {
        code.address(3, own);
    }
    code.load(16, target);
    code.word(0xd61f0200);  // br x16
    while (code.words.size() % kMissingWords)
        code.word(0xd4200000);
}
// A function no library has: -1, with ENOSYS in errno where the program has errno.
void missing(Code& code, std::uint64_t errno_location) {
    if (errno_location) {
        code.word(0xa9bf7bfd);  // stp x29, x30, [sp, #-16]!
        code.load(16, errno_location);
        code.call_register(16);
        code.word(0x52800000 | kNoSuchCall << 5 | 1);  // mov w1, #38
        code.word(0xb9000001);                         // str w1, [x0]
        code.word(0x92800000);                         // mov x0, #-1
        code.word(0xa8c17bfd);                         // ldp x29, x30, [sp], #16
    } else {
        code.word(0x92800000);
    }
    code.word(0xd65f03c0);  // ret
    while (code.words.size() % kMissingWords)
        code.word(0xd4200000);
}

// The note of what stands for the system: its head, its owner's name, eight addresses, whether the
// thread pointer is the image's own, one address more, and where the image has to lie.
constexpr std::uint64_t kSystemNote = 12 + 8 + 11 * 8;

// The name under which a library has what musl has under two, `name` being the second of them.
std::string_view first_name(std::string_view name) {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 9> kOthers{
        {{"___environ", "environ"},
         {"_environ", "environ"},
         {"__xpg_basename", "basename"},
         {"__xpg_strerror_r", "strerror_r"},
         {"__posix_getopt", "getopt"},
         {"__progname", "program_invocation_short_name"},
         {"__progname_full", "program_invocation_name"},
         {"__sysv_signal", "signal"},
         {"fpurge", "__fpurge"}}};
    for (const auto& [second, first] : kOthers)
        if (name == second)
            return first;
    for (const std::string_view before : {"__isoc99_", "_IO_"})
        if (name.starts_with(before))
            return name.substr(before.size());
    if (!name.starts_with("__"))
        return {};
    name.remove_prefix(2);  // __environ, __strtod_l, and __strtol_internal
    if (constexpr std::string_view kInner = "_internal"; name.ends_with(kInner))
        name.remove_suffix(kInner.size());
    return name;
}

// Bytes appended with their alignment.
struct Out {
    std::vector<std::byte> bytes;

    std::uint64_t size() const {
        return bytes.size();
    }
    void align(std::uint64_t to) {
        while (bytes.size() % to)
            bytes.push_back(std::byte{0});
    }
    void put(std::uint64_t value, int count) {
        for (int i = 0; i < count; ++i)
            bytes.push_back(static_cast<std::byte>(value >> (8 * i)));
    }
    void append(std::span<const std::byte> more) {
        bytes.insert(bytes.end(), more.begin(), more.end());
    }
};

std::uint32_t sysv_hash(std::string_view name) {
    std::uint32_t out = 0;
    for (const char each : name) {
        out = (out << 4) + static_cast<std::uint8_t>(each);
        out ^= out >> 24 & 0xf0;
        out &= 0x0fffffff;
    }
    return out;
}

// The names a library defines; of one that several do, the first's.
std::expected<void, Problem> exports_of(std::span<const std::byte> library,
                                        std::map<std::string, Offered>& into) {
    okld_why why{};
    const auto took = okld_dynamic_symbols(
        library.data(), library.size(),
        [](const okld_symbol_entry* each, void* context) {
            if (each->defined)
                static_cast<std::map<std::string, Offered>*>(context)
                    ->try_emplace(each->name, Offered{.weak = each->weak != 0, .size = each->size});
        },
        &into, &why);
    if (took != 0)
        return wrong(std::format("a library cannot be read: {}", why.text));
    return {};
}

}  // namespace

std::expected<Image, Problem> make(const Request& request) {
    File file{{request.program.begin(), request.program.end()}};
    if (!file.holds(0, 64) || file.get(0, 4) != 0x464c457f || file.get(4, 1) != 2 ||
        file.get(5, 1) != 1 || (file.get(16, 2) != 3 && file.get(16, 2) != 2) ||
        file.get(18, 2) != 183)
        return wrong("not an ELF program of aarch64");
    const auto lies = count_from_lowest(file);
    if (!lies)
        return wrong(lies.error());
    std::map<std::string, Offered> exported;
    for (const auto library : request.needed)
        if (const auto done = exports_of(library, exported); !done)
            return std::unexpected(done.error());

    // ── what the program says ──
    const auto headers_at = file.get(32, 8);
    const auto header_count = static_cast<std::uint32_t>(file.get(56, 2));
    if (file.get(54, 2) != kHeaderSize ||
        !file.holds(headers_at, std::uint64_t{header_count} * kHeaderSize))
        return wrong("its program headers cannot be read");
    const auto sections_at = file.get(40, 8), section_count = file.get(60, 2);
    if (!file.holds(sections_at, section_count * kSectionSize))
        return wrong("its section headers cannot be read");
    std::vector<Segment> segments;
    for (std::uint32_t i = 0; i < header_count; ++i)
        segments.push_back(segment_at(file, headers_at + std::uint64_t{i} * kHeaderSize));
    if (!std::ranges::all_of(segments, [](const Segment& each) {
            return each.type != kLoad || within_reach(each);
        }))
        return wrong("a loadable segment of it lies beyond 2 GiB");
    const auto offset_of = [&](std::uint64_t address) -> std::optional<std::uint64_t> {
        for (const auto& each : segments)
            if (each.type == kLoad && address >= each.address &&
                address < each.address + each.file_size)
                return each.offset + (address - each.address);
        return std::nullopt;
    };
    const auto dynamic = std::ranges::find(segments, kDynamic, &Segment::type);
    if (dynamic == segments.end())
        return wrong("it has no dynamic section");
    std::map<std::int64_t, std::uint64_t>
        entry_at;  // of each tag but DT_NEEDED, where its value lies
    std::vector<std::uint64_t> needed_at;
    for (std::uint64_t at = dynamic->offset; file.holds(at, 16) && file.get(at, 8) != 0; at += 16) {
        const auto tag = static_cast<std::int64_t>(file.get(at, 8));
        if (tag == kNeeded)
            needed_at.push_back(at + 8);
        else
            entry_at[tag] = at + 8;
    }
    for (const auto tag : {kStrtab, kStrSize, kSymtab})
        if (!entry_at.contains(tag))
            return wrong("its dynamic section lacks a table of names or strings");
    const auto value_of = [&](std::int64_t tag) { return file.get(entry_at.at(tag), 8); };
    const auto strings_at = offset_of(value_of(kStrtab));
    const auto symbols_at = offset_of(value_of(kSymtab));
    if (!strings_at || !symbols_at)
        return wrong("its dynamic names are not in a loaded segment");
    if (!file.holds(*strings_at, value_of(kStrSize)))
        return wrong("its table of names runs past the file");

    // The number of dynamic symbols: as the section of them says.
    std::uint64_t symbol_count = 0;
    for (std::uint64_t i = 0; i < section_count; ++i)
        if (const auto header = sections_at + i * kSectionSize; file.get(header + 4, 4) == 11)
            symbol_count = file.get(header + 32, 8) / kSymbolSize;  // SHT_DYNSYM
    if (!symbol_count && entry_at.contains(kHash))  // or as its table of hashed names does
        if (const auto at = offset_of(value_of(kHash)))
            symbol_count = file.get(*at + 4, 4);
    if (!symbol_count || !file.holds(*symbols_at, symbol_count * kSymbolSize))
        return wrong("the number of its dynamic names is not recorded");
    std::vector<Symbol> symbols;
    for (std::uint64_t i = 0; i < symbol_count; ++i) {
        const auto at = *symbols_at + i * kSymbolSize;
        symbols.push_back({static_cast<std::uint32_t>(file.get(at, 4)),
                           static_cast<std::uint8_t>(file.get(at + 4, 1)),
                           static_cast<std::uint8_t>(file.get(at + 5, 1)),
                           static_cast<std::uint16_t>(file.get(at + 6, 2)), file.get(at + 8, 8),
                           file.get(at + 16, 8)});
    }
    const std::function<std::string(std::uint32_t)> name_of = [&](std::uint32_t offset) {
        std::string out;
        for (std::uint64_t at = offset; at < value_of(kStrSize) && file.get(*strings_at + at, 1);
             ++at)
            out.push_back(static_cast<char>(file.get(*strings_at + at, 1)));
        return out;
    };
    // Names are bound by the name alone, and the versions of them are left out. That says the same
    // where no name is defined twice, under two versions.
    const bool versioned = entry_at.contains(kVersym);
    if (versioned) {
        std::unordered_set<std::string> defined;
        for (const auto& each : symbols)
            if (each.section != kUndefined && (each.info >> 4) != 0 &&  // not a local one
                !defined.insert(name_of(each.name)).second)
                return wrong("it defines a name under two versions");
    }
    std::vector<std::byte> strings(file.bytes.begin() + static_cast<std::ptrdiff_t>(*strings_at),
                                   file.bytes.begin() + static_cast<std::ptrdiff_t>(
                                                            *strings_at + value_of(kStrSize)));
    const auto add_string = [&](std::string_view text) {
        const auto at = static_cast<std::uint32_t>(strings.size());
        for (const char each : text)
            strings.push_back(static_cast<std::byte>(each));
        strings.push_back(std::byte{0});
        return at;
    };

    // The relocations.
    // A file may have none but those of its calls.
    const bool relocated = entry_at.contains(kRela) && entry_at.contains(kRelaSize);
    const std::uint64_t rela_size = relocated ? value_of(kRelaSize) : 0;
    const auto rela_at = relocated ? offset_of(value_of(kRela)) : std::optional<std::uint64_t>{0};
    if (!rela_at || !file.holds(*rela_at, rela_size))
        return wrong("its relocations cannot be read");
    std::vector<Relocations> relocations{{*rela_at, rela_size}};
    if (entry_at.contains(23) && entry_at.contains(2))  // DT_JMPREL, DT_PLTRELSZ
        if (const auto at = offset_of(value_of(23))) {
            if (!file.holds(*at, value_of(2)))
                return wrong("its relocations cannot be read");
            relocations.push_back({*at, value_of(2), true});
        }

    // A library starts nothing: it has no way in to stand before. It says its name, or has neither
    // an entry nor a loader that it asks for.
    const auto start_name = std::string_view{"__libc_start_main"};
    const bool is_started = std::ranges::any_of(symbols, [&](const Symbol& each) {
        return each.section == kUndefined && name_of(each.name) == start_name;
    });
    const bool has_loader = std::ranges::contains(segments, kInterp, &Segment::type);
    const auto original_entry = file.get(24, 8);
    const bool library =
        !is_started && (entry_at.contains(kSharedName) || (!original_entry && !has_loader));
    const bool is_static =
        !is_started && !library && !has_loader && original_entry && needed_at.empty();

    // ── thread-local variables ──
    auto found = system_of({.file = file,
                            .segments = segments,
                            .symbols = symbols,
                            .relocations = relocations,
                            .name_of = name_of,
                            .offered = exported,
                            .is_library = library,
                            .is_static = is_static});
    if (!found)
        return wrong(found.error());
    auto& system = *found;
    for (const auto& each : system.places)
        if (!offset_of(each.address) || (!each.fixed && !offset_of(each.address + 8)))
            return wrong("a word of a thread-local variable lies outside the file");

    // ── the program's functions ──
    // Where only a GNU hash table says how many names there are, and it holds none of them, the
    // reader takes the number it begins at, which GNU ld writes as 1 for a program that exports
    // nothing. It reads a copy that begins at the number the section of names states.
    File readable = file;
    if (!entry_at.contains(kHash) && entry_at.contains(kGnuHash))
        if (const auto at = offset_of(value_of(kGnuHash)); at && file.holds(*at, 16)) {
            const auto buckets = file.get(*at, 4), words = file.get(*at + 8, 4);
            const auto first = *at + 16 + words * 8;
            bool empty = file.holds(first, buckets * 4);
            for (std::uint64_t i = 0; empty && i < buckets; ++i)
                empty = file.get(first + i * 4, 4) == 0;
            if (empty && file.get(*at + 4, 4) < symbol_count)
                readable.put(*at + 4, symbol_count, 4);
        }
    // It reads no storage of threads either, nor the relocations of it: the front end's own come in
    // their place.
    for (std::uint32_t i = 0; i < header_count; ++i)
        if (segments[i].type == kThreadLocal)
            readable.put(headers_at + std::uint64_t{i} * kHeaderSize, kNull, 4);
    for (const auto& each : system.places)
        readable.put(each.entry + 8, 0, 8);
    auto read = image::read(readable.bytes, false, lies->base);
    if (!read)
        return wrong(std::format("{}: {}", read.error().rule, read.error().what));
    // A segment that is executed may also hold constants: the code is what the sections of
    // instructions hold.
    std::vector<image::Range> instructions;
    for (std::uint64_t i = 0; i < section_count; ++i) {
        const auto header = sections_at + i * kSectionSize;
        const auto flags = file.get(header + 8, 8);
        if ((flags & 0x6) != 0x6)  // allocated and executed
            continue;
        const auto address = file.get(header + 16, 8), size = file.get(header + 32, 8);
        if (address > read->memory.size() || size > read->memory.size() - address)
            return wrong("a section of instructions lies outside what is loaded");
        instructions.push_back({address, address + size});
    }
    if (instructions.empty())
        return wrong("it records no section of instructions");
    std::ranges::sort(instructions, {}, &image::Range::begin);
    for (std::size_t i = 1; i < instructions.size(); ++i)
        if (instructions[i].begin < instructions[i - 1].end)
            return wrong("two of its sections of instructions lie over each other");
    read->code = std::move(instructions);
    const std::function<std::uint32_t(std::uint64_t)> word_of = [&](std::uint64_t at) {
        const auto where = offset_of(at);
        return where ? static_cast<std::uint32_t>(file.get(*where, 4)) : 0;
    };
    for (const auto& range : read->code)
        for (auto at = (range.begin + 3) / 4 * 4; at + 4 <= range.end; at += 4) {
            const auto word = word_of(at);
            if (system.own_pointer && (word & ~0x1fu) == 0xd51bd040)  // msr tpidr_el0
                return wrong("it sets the thread pointer by itself, and has thread-local storage");
            if (is_static && (word & ~0x1fu) == 0xd51bd040)
                system.sets.push_back({at, word & 0x1f});
            if ((system.own_pointer || is_static) && (word & ~0x1fu) == 0xd53bd040)  // mrs
                system.reads.push_back({at, word & 0x1f});
            if (word != 0xd4000001)  // svc #0
                continue;
            system.calls.push_back(at);
            if (is_static && begins_otherwise(word_of, at))
                return wrong("it begins a thread or a process as the C library musl does not");
        }
    auto functions = aarch64::functions_by_descent(*read);

    // ── what is given for what is missing ──
    std::uint32_t started = 0;
    std::vector<std::uint32_t> without;  // of the symbols, functions given by a function that fails
    std::vector<std::uint32_t> data_without;
    std::uint32_t exit_symbol = 0, errno_symbol = 0;
    struct Given {
        Over what;
        std::uint32_t symbol{0}, word{0};
    };
    std::vector<Given> given;  // of `kOver`, those it asks for and the library does not have
    Image out;
    for (std::uint32_t i = 1; i < symbols.size(); ++i) {
        auto& each = symbols[i];
        const auto name = name_of(each.name);
        if (name == "exit")
            exit_symbol = i;
        if (name == "__errno_location")
            errno_symbol = i;
        if (each.section != kUndefined || name.empty() || each.type() == kVariableOfThread)
            continue;
        if (name == start_name) {
            started = i;
        } else if (const auto what = std::ranges::find(kOver, name, &Over::name);
                   what != kOver.end() && !exported.contains(name) &&
                   exported.contains(std::string{what->over})) {
            given.push_back({*what, i});
        } else if (const auto also = first_name(name);
                   !exported.contains(name) && exported.contains(std::string{also})) {
            each.name = add_string(also);
        } else if (!exported.contains(name) && each.binding() != kWeak &&
                   !name.starts_with("kal_") && !name.starts_with("oki_")) {
            (each.type() == kObject ? data_without : without).push_back(i);
            out.missing.push_back(name);
        }
    }
    if (!started && !library && !is_static)
        return wrong("it does not start by __libc_start_main");

    const auto slot_of = [&](std::uint32_t symbol) -> std::uint64_t {
        for (const auto& [at, size, of_calls] : relocations)
            for (std::uint64_t k = at; k + kRelaEntry <= at + size; k += kRelaEntry) {
                const auto info = file.get(k + 8, 8);
                if ((info >> 32) == symbol && symbol &&
                    (static_cast<std::uint32_t>(info) == kJumpSlot ||
                     static_cast<std::uint32_t>(info) == kGlobDat))
                    return file.get(k, 8);
            }
        return 0;
    };

    // ── the front end's own: names added, words of memory, code ──
    std::vector<std::pair<std::uint32_t, std::uint32_t>>
        bound;                // (word of the front end's memory, symbol)
    std::uint32_t words = 3;  // the arguments and the environment
    const auto bind = [&](std::string_view name, std::uint32_t symbol) -> std::uint32_t {
        if (!symbol) {
            symbol = static_cast<std::uint32_t>(symbols.size());
            symbols.push_back({add_string(name),
                               static_cast<std::uint8_t>(kGlobal << 4 | kFunction), 0, kUndefined,
                               0, 0});
        }
        bound.push_back({words, symbol});
        return words++;
    };
    const auto main_word = library ? 0 : bind("okrt_main", 0);
    const auto exit_slot = slot_of(exit_symbol);
    const auto exit_word = !started || exit_slot ? 0 : bind("exit", exit_symbol);
    const auto errno_slot = slot_of(errno_symbol);
    for (auto& each : given)
        each.word = bind(each.what.over, 0);
    const std::uint32_t zero_words = static_cast<std::uint32_t>(data_without.size()) * 2;
    const auto zeros_at = words;
    words += zero_words;

    // What a thread's variables are kept by, and those that are found by a name: the names of the
    // functions that give their addresses.
    SystemWords system_words;
    std::array<std::uint32_t, kSystemNames.size()> system_named{};  // the word of each name
    const std::uint32_t once_word = words;
    words += system.has_area;
    for (std::size_t k = 0; k < kSystemNames.size(); ++k) {
        const auto& [name, whom] = kSystemNames[k];
        const bool is_there = exported.contains(std::string{name});
        const bool is_needed = whom == NeededBy::threads   ? system.has_area
                               : whom == NeededBy::calls   ? !system.calls.empty()
                               : whom == NeededBy::statics ? is_static
                                                           : is_there;
        if (!is_needed)
            continue;
        if (!is_there && !name.starts_with("kal_"))
            return wrong(std::format("no library given has {}, by which {}", name,
                                     whom == NeededBy::threads ? "a thread's variables are kept"
                                     : whom == NeededBy::calls
                                         ? "its system calls are made"
                                         : "a program linked statically begins and has threads"));
        std::uint32_t symbol = 0;
        for (std::uint32_t i = 1; i < symbols.size() && !symbol; ++i)
            if (symbols[i].section == kUndefined && name_of(symbols[i].name) == name)
                symbol = i;
        system_named[k] = bind(name, symbol);
    }
    for (std::uint32_t i = 1; i < symbols.size(); ++i)
        if (auto& each = symbols[i]; each.type() == kVariableOfThread) {
            const bool is_named = each.section == kUndefined ||
                                  std::ranges::contains(system.offers, i, &System::Offer::symbol);
            each.name = is_named ? add_string(name_of_variable(name_of(each.name))) : 0;
            each.info = static_cast<std::uint8_t>(each.info & 0xf0) | kFunction;
        }
    const std::uint32_t told_words = words;  // what Linux tells a program
    words += is_static ? 2 * kTags.size() : 0;
    const std::uint32_t pair_words = words;
    for (const auto& each : system.pairs)
        bound.push_back({words, each.symbol}), words += 2;

    // ── the needed libraries ──
    const auto c_library = [&]() -> std::expected<std::uint32_t, Problem> {
        for (const auto& each : request.names)
            if (each.starts_with("libokrt"))
                return add_string(each);
        return wrong("no C library is given for it to run over (libokrt)");
    };
    std::uint32_t added_library = 0;  // that a program linked statically needs, and does not say
    if (is_static) {
        const auto name = c_library();
        if (!name)
            return std::unexpected(name.error());
        added_library = *name;
    }
    for (std::size_t i = 0; i < needed_at.size(); ++i) {
        const auto name = name_of(static_cast<std::uint32_t>(file.get(needed_at[i], 8)));
        // musl's own names for itself, and the one a distribution gives it.
        if ((name != "libc.so" && !name.starts_with("libc.musl")) ||
            std::ranges::contains(request.names, name))
            continue;
        const auto given_name = c_library();
        if (!given_name)
            return std::unexpected(given_name.error());
        file.put(needed_at[i], *given_name, 8);
    }

    // ── the layout ──
    std::uint64_t highest = 0, lowest = ~0ull;
    for (const auto& each : segments)
        if (each.type == kLoad)
            highest = std::max(highest, each.address + each.size),
            lowest = std::min(lowest, each.address);
    const auto round = [](std::uint64_t value, std::uint64_t to) {
        return (value + to - 1) / to * to;
    };
    // Of a program, its way in; of a library with nothing missing, a function that does nothing,
    // for a segment of code to hold.
    // The functions that stand for the system take as many words wherever they lie.
    Code counted;
    const auto system_functions = write_system(counted, system, system_words).functions.size();
    if (is_static)
        write_way_in(counted, system_words, 0, 0, lies->base);
    const std::uint64_t code_words =
        (library     ? (without.empty() && given.empty() ? kNothingWords : 0)
         : is_static ? kEntryWords
                     : kEntryWords + kShimWords + kStartWords) +
        std::uint64_t{without.size() + given.size()} * kMissingWords + counted.words.size();
    std::vector<std::uint64_t> pieces;  // the front end's functions, in order

    // What is written lies behind all there is, in the file and in the memory, each counted by
    // itself: memory that begins as zeros is not in the file. A loader finds the program headers in
    // memory by the segment that holds them in the file.
    const std::uint64_t tables_address = round(highest, kAlign);
    const std::uint64_t tables_offset = round(file.bytes.size(), kAlign);
    // The tables first, their size found by writing them with addresses that are not yet right.
    const auto rela_count =
        rela_size / kRelaEntry + bound.size() +
        std::ranges::count_if(system.places,
                              [](const System::Place& each) {
                                  return !each.fixed && each.among_calls;
                              }) +
        std::ranges::count_if(system.places,
                              [](const System::Place& each) { return each.pair.has_value(); }) +
        (is_static ? 2 : 0);
    const auto new_headers =
        header_count + 4 +
        (std::ranges::contains(segments, kFrameSearch, &Segment::type) ? 0u : 1u);
    const std::uint64_t headers_size = std::uint64_t{new_headers} * kHeaderSize;
    std::vector<std::pair<std::uint64_t, std::uint64_t>>
        described;  // (function, its FDE where the program has one)
    const auto search = std::ranges::find(segments, kFrameSearch, &Segment::type);
    if (search != segments.end()) {
        const auto at = offset_of(search->address);
        if (at && file.get(*at, 1) == 1 && file.get(*at + 2, 1) == 0x03 &&
            file.get(*at + 3, 1) == 0x3b) {
            const auto count = file.get(*at + 8, 4);
            for (std::uint64_t i = 0; i < count && file.holds(*at + 12 + i * 8, 8); ++i) {
                const auto where = static_cast<std::int32_t>(file.get(*at + 12 + i * 8, 4));
                const auto entry = static_cast<std::int32_t>(file.get(*at + 16 + i * 8, 4));
                described.push_back(
                    {search->address + static_cast<std::uint64_t>(static_cast<std::int64_t>(where)),
                     search->address +
                         static_cast<std::uint64_t>(static_cast<std::int64_t>(entry))});
            }
        }
    }
    // Every function of the program that has code or an entry of the search table, and the front
    // end's.
    std::vector<std::uint64_t> original = functions;
    for (const auto& [function, entry] : described)
        original.push_back(function);
    std::ranges::sort(original);
    original.erase(std::ranges::unique(original).begin(), original.end());
    const std::uint64_t own_functions = (library     ? (without.empty() && given.empty() ? 1 : 0)
                                         : is_static ? 2
                                                     : 3) +
                                        given.size() + without.size() + system_functions;
    const std::uint64_t total_functions = original.size() + own_functions;
    const std::uint64_t frames_size = 20 + total_functions * 20 + 4;
    const std::uint64_t table_size = 12 + total_functions * 8;
    const bool has_note = system.any() || system_named[Named::told];
    const std::uint64_t note_size = 12 + 8 + 16 + (has_note ? kSystemNote : 0);
    std::uint64_t size = headers_size;
    const auto place = [&](std::uint64_t length) {
        size = round(size, 8);
        const auto at = size;
        size += length;
        return tables_address + at;
    };
    const auto note_address = place(note_size);
    const auto frames_address = place(frames_size);
    const auto table_address = place(table_size);
    const auto symbols_address = place(symbols.size() * kSymbolSize);
    const auto strings_address = place(strings.size());
    const std::size_t buckets = symbols.size() / 2 + 1;
    const auto hash_address = place(8 + (buckets + symbols.size()) * 4);
    const auto relocations_address = place(rela_count * kRelaEntry);
    const std::uint64_t code_address = round(tables_address + size, kAlign);
    const std::uint64_t data_address = round(code_address + code_words * 4, kAlign);
    // The dynamic section is written anew after the words: it gains a table of hashed names, which
    // says how many there are, so that those added are counted.
    std::vector<std::pair<std::int64_t, std::uint64_t>> entries;
    for (std::uint64_t at = dynamic->offset; file.holds(at, 16) && file.get(at, 8) != 0; at += 16)
        entries.push_back({static_cast<std::int64_t>(file.get(at, 8)), at});
    const std::uint64_t dynamic_size =
        (entries.size() + 12) * 16;  // with room for what is added here and by a translation
    const std::uint64_t data_size = std::uint64_t{words} * 8 + dynamic_size;
    const auto word_at = [&](std::uint32_t word) { return data_address + std::uint64_t{word} * 8; };

    // ── the code ──
    auto entry_address = original_entry;
    Code code{.at = code_address, .words = {}};
    system_words.once = word_at(once_word);
    for (std::size_t k = 0; k < kSystemNames.size(); ++k)
        system_words.functions[k] = system_named[k] ? word_at(system_named[k]) : 0;
    if (is_static) {
        entry_address = code_address;
        const auto way_in = entry_address + kEntryWords * 4;
        entry(code, way_in, word_at(main_word));
        write_way_in(code, system_words, word_at(told_words), original_entry, lies->base);
        pieces = {entry_address, way_in};
    } else if (!library) {
        const auto exit_address = exit_slot ? exit_slot : word_at(exit_word);
        entry_address = code_address;
        const auto shim_address = entry_address + kEntryWords * 4;
        const auto start_address = shim_address + kShimWords * 4;
        entry(code, shim_address, word_at(main_word));
        {
            Code part{.at = code.at, .words = {}};
            shim(part, word_at(0), original_entry);
            code.words.append_range(part.words), code.at = part.at;
        }
        {
            Code part{.at = code.at, .words = {}};
            start_main(part, word_at(0), exit_address);
            code.words.append_range(part.words), code.at = part.at;
        }
        pieces = {entry_address, shim_address, start_address};
        symbols[started].section = kDefined, symbols[started].value = start_address,
        symbols[started].size = kStartWords * 4;
    } else if (without.empty() && given.empty()) {
        pieces.push_back(code.at);
        code.word(0xd65f03c0), code.word(0xd4200000);  // ret, brk
    }
    for (const auto& each : given) {
        const auto at = code.at;
        Code part{.at = at, .words = {}};
        over(part, each.what, word_at(each.word), word_at(0));
        code.words.append_range(part.words), code.at = part.at;
        pieces.push_back(at);
        symbols[each.symbol].section = kDefined, symbols[each.symbol].value = at,
        symbols[each.symbol].size = kMissingWords * 4;
    }
    for (const auto symbol : without) {
        const auto at = code.at;
        Code part{.at = at, .words = {}};
        missing(part, errno_slot);
        code.words.append_range(part.words), code.at = part.at;
        pieces.push_back(at);
        symbols[symbol].section = kDefined, symbols[symbol].value = at,
        symbols[symbol].size = kMissingWords * 4;
    }
    const auto system_code = write_system(code, system, system_words);
    std::vector<std::uint64_t> taken;  // the instructions in whose place there is a branch
    for (const auto& each : system.reads)
        taken.push_back(each.at);
    taken.append_range(system.calls);
    for (const auto& each : system.sets)
        taken.push_back(each.at);
    pieces.append_range(system_code.functions);
    for (std::size_t i = 0; i < system.offers.size(); ++i) {
        const auto& offer = system.offers[i];
        auto& symbol = symbols[offer.symbol];
        symbol.info = static_cast<std::uint8_t>((offer.weak ? kWeak : kGlobal) << 4 | kFunction);
        symbol.section = kDefined, symbol.value = system_code.offered[i], symbol.size = offer.size;
    }
    auto stands = system_code.places;
    for (const auto at : taken) {
        const auto branch = branch_from(at, stands);
        if (!branch)
            return wrong("its code is too large: a branch does not reach past it");
        file.put(*offset_of(at), *branch, 4);
        stands += kPlaceWords * 4;
    }
    for (std::uint32_t i = 0; i < data_without.size(); ++i) {
        symbols[data_without[i]].section = kDefined,
        symbols[data_without[i]].value = word_at(zeros_at + 2 * i),
        symbols[data_without[i]].size = 16;
    }

    // ── the tables ──
    Out tables;
    tables.bytes.assign(headers_size, std::byte{0});
    bool misplaced = false;  // a table that does not fit where it was placed: a fault of okbc's
    const auto at_address = [&](std::uint64_t address) {
        misplaced |= tables.size() > address - tables_address;
        while (tables.size() < address - tables_address)
            tables.bytes.push_back(std::byte{0});
    };
    at_address(note_address);
    tables.put(8, 4), tables.put(16, 4), tables.put(1, 4);  // the note of requirements
    for (const char each : std::string_view{"OPENKAL\0", 8})
        tables.put(static_cast<std::uint8_t>(each), 1);
    tables.put(1, 4), tables.put(1, 4),
        tables.put(0, 8);  // version 1.1 of the format, no interface of its own
    // Where the functions that stand for the system are, for a translation (docs/spec/images.md).
    if (has_note) {
        tables.put(5, 4), tables.put(kSystemNote - 20, 4), tables.put(1, 4);
        for (const char each : std::string_view{"okbc\0\0\0\0", 8})
            tables.put(static_cast<std::uint8_t>(each), 1);
        for (const auto each :
             {system_code.find, system_code.leave, system_code.own, system_code.named,
              system_code.call, system_code.apart, system_code.places, system_code.end,
              std::uint64_t{system.own_pointer}, system_words.functions[Named::told], lies->base})
            tables.put(each, 8);
    }

    // The search table: the program's own entries where it has them, and one for each function
    // without.
    std::map<std::uint64_t, std::uint64_t> frame_of;
    for (const auto& [function, entry] : described)
        frame_of[function] = entry;
    std::vector<std::uint64_t> all = original;
    all.append_range(pieces);
    std::ranges::sort(all);
    all.erase(std::ranges::unique(all).begin(), all.end());
    const auto end_of = [&](std::size_t i) {
        std::uint64_t end = i + 1 < all.size() ? all[i + 1] : code.at;
        for (const auto& range : read->code)
            if (range.holds(all[i]))
                end = std::min(end, range.end);
        return end;
    };
    at_address(frames_address);
    // The entry common to all: augmented "zR", pointers relative to their place in 4 bytes, the
    // stack as it was.
    tables.put(16, 4), tables.put(0, 4), tables.put(1, 1), tables.put('z', 1), tables.put('R', 1),
        tables.put(0, 1), tables.put(4, 1), tables.put(0x78, 1), tables.put(30, 1),
        tables.put(1, 1), tables.put(0x1b, 1), tables.put(0x0c, 1), tables.put(31, 1),
        tables.put(0, 1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (frame_of.contains(all[i]))
            continue;
        const auto here = tables_address + tables.size();
        frame_of[all[i]] = here;
        tables.put(16, 4);
        tables.put(here + 4 - frames_address, 4);
        tables.put(all[i] - (here + 8), 4);
        tables.put(end_of(i) - all[i], 4);
        tables.put(0, 4);  // no augmentation, and padding
    }
    tables.put(0, 4);
    at_address(table_address);
    tables.put(1, 1), tables.put(0x1b, 1), tables.put(0x03, 1), tables.put(0x3b, 1);
    tables.put(frames_address - (table_address + 4), 4);
    tables.put(all.size(), 4);
    for (const auto function : all)
        tables.put(function - table_address, 4), tables.put(frame_of[function] - table_address, 4);
    at_address(symbols_address);
    for (const auto& each : symbols)
        tables.put(each.name, 4), tables.put(each.info, 1), tables.put(each.other, 1),
            tables.put(each.section, 2), tables.put(each.value, 8), tables.put(each.size, 8);
    at_address(strings_address);
    tables.append(strings);
    // Every defined name, by its hash. Names are counted by this table, and looked up by it where
    // the program has no GNU hash table.
    at_address(hash_address);
    tables.put(buckets, 4), tables.put(symbols.size(), 4);
    std::vector<std::uint32_t> head(buckets, 0), chain(symbols.size(), 0);
    for (std::uint32_t i = 1; i < symbols.size(); ++i) {
        if (symbols[i].section == kUndefined)
            continue;
        std::string name;
        for (std::size_t at = symbols[i].name; at < strings.size() && strings[at] != std::byte{0};
             ++at)
            name.push_back(static_cast<char>(strings[at]));
        auto& first = head[sysv_hash(name) % buckets];
        chain[i] = first, first = i;
    }
    for (const auto first : head)
        tables.put(first, 4);
    for (const auto next : chain)
        tables.put(next, 4);
    // Where code comes to a thread's variable: the offset in the place of its relocation, or a
    // descriptor's function, by a relocation in the same place, and its word.
    const auto describes = [&](const System::Place& each) {
        return each.pair ? system_code.named : system_code.own;
    };
    for (const auto& each : system.places) {
        const bool stays = !each.fixed && !each.among_calls;
        file.put(each.entry + 8, stays ? kRelative : 0, 8);
        file.put(each.entry + 16, stays ? describes(each) : 0, 8);
        if (!each.pair)
            file.put(*offset_of(each.address + (each.fixed ? 0 : 8)), each.offset, 8);
    }
    at_address(relocations_address);
    tables.append(std::span(file.bytes).subspan(*rela_at, rela_size / kRelaEntry * kRelaEntry));
    const auto relative = [&](std::uint64_t at, std::uint64_t to) {
        tables.put(at, 8), tables.put(kRelative, 8), tables.put(to, 8);
    };
    for (const auto& each : system.places) {
        if (!each.fixed && each.among_calls)
            relative(each.address, describes(each));
        if (each.pair)
            relative(each.address + 8,
                     word_at(pair_words + 2 * static_cast<std::uint32_t>(*each.pair)));
    }
    // What Linux tells a program of itself: where its headers are, and its entry.
    if (is_static) {
        const auto within = std::ranges::find_if(segments, [&](const Segment& each) {
            return each.type == kLoad && each.offset <= lies->headers &&
                   lies->headers + std::uint64_t{lies->count} * kHeaderSize <=
                       each.offset + each.file_size;
        });
        if (within == segments.end())
            return wrong("its program headers are not in a loaded segment");
        const auto value = [&](Told tag) {
            const auto at = std::ranges::find(kTags, std::uint64_t{tag}) - kTags.begin();
            return word_at(told_words + 2 * static_cast<std::uint32_t>(at) + 1);
        };
        relative(value(at_headers), within->address + (lies->headers - within->offset));
        relative(value(at_entry), original_entry);
    }
    for (const auto& [word, symbol] : bound)
        tables.put(word_at(word), 8), tables.put(std::uint64_t{symbol} << 32 | kGlobDat, 8),
            tables.put(0, 8);
    if (misplaced || tables.size() > size)
        return wrong("okbc itself: a table does not fit where it was placed");

    file.put(entry_at.at(kSymtab), symbols_address, 8);
    file.put(entry_at.at(kStrtab), strings_address, 8);
    file.put(entry_at.at(kStrSize), strings.size(), 8);
    if (relocated) {
        file.put(entry_at.at(kRela), relocations_address, 8);
        file.put(entry_at.at(kRelaSize), rela_count * kRelaEntry, 8);
    }
    if (entry_at.contains(kHash))
        file.put(entry_at.at(kHash), hash_address, 8);  // the old one counts the names there were
    Out moved;                                          // the dynamic section, at its new place
    for (const auto& [tag, at] : entries)
        if (!(is_static && std::ranges::contains(kBeforeAndAfter, tag)) && tag != kVersym &&
            tag != kVersionDefined && tag != kVersionDefined + 1 && tag != kVersionNeeded &&
            tag != kVersionNeeded + 1 && tag != kDescriptorStub && tag != kDescriptorWord)
            moved.put(static_cast<std::uint64_t>(tag), 8), moved.put(file.get(at + 8, 8), 8);
    if (!entry_at.contains(kHash))
        moved.put(kHash, 8), moved.put(hash_address, 8);
    if (!relocated)
        moved.put(kRela, 8), moved.put(relocations_address, 8), moved.put(kRelaSize, 8),
            moved.put(rela_count * kRelaEntry, 8), moved.put(kRelaEntrySize, 8),
            moved.put(kRelaEntry, 8);
    if (is_static) {
        moved.put(kNeeded, 8), moved.put(added_library, 8);
        // Its C library relocates it once more as it begins, by the old section, where a loader has
        // done so: that says there is nothing to relocate.
        for (const auto tag : {kRelaSize, kShortRelaSize})
            if (entry_at.contains(tag))
                file.put(entry_at.at(tag), 0, 8);
    }
    while (moved.size() < dynamic_size)
        moved.put(0, 8);
    const auto dynamic_address = data_address + std::uint64_t{words} * 8;
    // The sections of the dynamic names, for what reads them by the sections.
    for (std::uint64_t i = 0; i < section_count; ++i) {
        const auto header = sections_at + i * kSectionSize;
        const auto type = file.get(header + 4, 4);
        if (versioned && type >= 0x6ffffffd && type <= 0x6fffffff)
            file.put(header + 4, 0, 4);  // the sections of the versions
        if (type != 11)
            continue;
        file.put(header + 16, symbols_address, 8),
            file.put(header + 24, tables_offset + (symbols_address - tables_address), 8),
            file.put(header + 32, symbols.size() * kSymbolSize, 8);
        if (file.get(header + 40, 4) >= section_count)
            return wrong("its section of names names no section of strings");
        const auto linked = sections_at + file.get(header + 40, 4) * kSectionSize;
        file.put(linked + 16, strings_address, 8),
            file.put(linked + 24, tables_offset + (strings_address - tables_address), 8),
            file.put(linked + 32, strings.size(), 8);
    }

    // ── the headers ──
    const std::uint64_t code_offset = tables_offset + (code_address - tables_address),
                        data_offset = tables_offset + (data_address - tables_address);
    std::vector<Segment> written = segments;
    for (auto& each : written) {
        if (each.type == kInterp || each.type == kThreadLocal)
            each = {.type = kNull,
                    .flags = 0,
                    .offset = 0,
                    .address = 0,
                    .file_size = 0,
                    .size = 0,
                    .align = 0};
        if (each.type == kPhdr)
            each = {kPhdr, kRead, tables_offset, tables_address, headers_size, headers_size, 8};
        if (each.type == kFrameSearch)
            each = {kFrameSearch,
                    kRead,
                    tables_offset + (table_address - tables_address),
                    table_address,
                    table_size,
                    table_size,
                    4};
        if (each.type == kDynamic)
            each = {kDynamic,
                    kRead | kWrite,
                    data_offset + std::uint64_t{words} * 8,
                    dynamic_address,
                    dynamic_size,
                    dynamic_size,
                    8};
    }
    auto last_load = written.begin();
    for (auto each = written.begin(); each != written.end(); ++each)
        if (each->type == kLoad)
            last_load = each;
    written.insert(std::next(last_load),
                   {
                       Segment{kLoad, kRead, tables_offset, tables_address, tables.size(),
                               tables.size(), kAlign},
                       Segment{kLoad, kRead | kExecute, code_offset, code_address,
                               code.words.size() * 4, code.words.size() * 4, kAlign},
                       Segment{kLoad, kRead | kWrite, data_offset, data_address, data_size,
                               data_size, kAlign},
                   });
    written.push_back({kNote, kRead, tables_offset + (note_address - tables_address), note_address,
                       note_size, note_size, 4});
    if (search == segments.end())
        written.push_back({kFrameSearch, kRead, tables_offset + (table_address - tables_address),
                           table_address, table_size, table_size, 4});
    File headers;
    for (std::size_t i = 0; i < written.size(); ++i)
        put_segment(headers, i * kHeaderSize, written[i]);
    std::ranges::copy(headers.bytes, tables.bytes.begin());

    // ── the file ──
    file.put(24, entry_address, 8);
    file.put(32, tables_offset, 8);
    file.put(56, written.size(), 2);
    for (std::size_t i = 0; i < 7; ++i)
        file.put(9 + i, static_cast<std::uint8_t>("OPENKAL"[i]), 1);  // the mark of an image
    file.bytes.resize(tables_offset);
    file.bytes.insert(file.bytes.end(), tables.bytes.begin(), tables.bytes.end());
    file.bytes.resize(code_offset);
    for (const auto word : code.words)
        file.put(file.bytes.size(), word, 4);
    if (is_static)
        for (std::uint32_t i = 0; i < kTags.size(); ++i) {
            const auto value = kTags[i] == at_header_size    ? std::uint64_t{kHeaderSize}
                               : kTags[i] == at_header_count ? std::uint64_t{lies->count}
                                                             : 0;
            const auto at = data_offset + (told_words + 2 * i) * 8;
            file.put(at, kTags[i], 8), file.put(at + 8, value, 8);
        }
    for (std::size_t i = 0; i < system.pairs.size(); ++i)
        file.put(data_offset + (pair_words + 2 * i + 1) * 8, system.pairs[i].addend, 8);
    file.bytes.resize(data_offset + std::uint64_t{words} * 8);
    file.bytes.insert(file.bytes.end(), moved.bytes.begin(), moved.bytes.end());
    file.bytes.resize(data_offset + data_size);
    out.functions = static_cast<std::uint32_t>(all.size());
    out.bytes = std::move(file.bytes);
    return out;
}

}  // namespace okbc::front
