// How a program comes to its threads' variables, and the functions that find them (system.cppm).
module okbc.front;

import std;
import :code;
import :file;
import :system;
import :statics;

namespace okbc::front {

namespace {

// Relocations of thread-local variables: by `__tls_get_addr`, by an offset from the thread pointer,
// and by a descriptor.
constexpr std::uint32_t kModuleOfVariable = 1028, kOffsetOfVariable = 1029, kFixedOffset = 1030,
                        kDescriptor = 1031;
constexpr std::uint64_t kOfSystem = 16;  // what the ABI leaves to a system before the variables
constexpr std::uint64_t kMostSize = std::uint64_t{1} << 30, kMostAlign = 65536;

constexpr std::uint64_t round(std::uint64_t value, std::uint64_t to) {
    return (value + to - 1) / to * to;
}

// ── the instructions of the functions ──

// What a function that keeps every register has past its frame: x1 … x18, the word it was called
// with, the flags, q0 … q31.
constexpr unsigned kGiven = 144, kFlags = 152, kVectors = 160, kStack = kVectors + 32 * 16;

void pair(Code& code, std::uint32_t operation, unsigned one, unsigned two, unsigned offset,
          unsigned scale) {
    code.word(operation | (offset / scale) << 15 | two << 10 | 31u << 5 | one);
}
// x1 … x18 and q0 … q31 stored, or loaded back.
void keep(Code& code, bool back) {
    for (unsigned r = 1; r <= 17; r += 2)
        pair(code, back ? 0xa9400000 : 0xa9000000, r, r + 1, (r - 1) * 8, 8);
    for (unsigned r = 0; r < 32; r += 2)
        pair(code, back ? 0xad400000 : 0xad000000, r, r + 1, kVectors + r * 16, 16);
}
void store(Code& code, unsigned reg, unsigned offset) {
    code.word(0xf9000000 | (offset / 8) << 10 | 31u << 5 | reg);
}
void load(Code& code, unsigned reg, unsigned offset) {
    code.word(0xf9400000 | (offset / 8) << 10 | 31u << 5 | reg);
}
struct Writing {
    Code& code;
    const System& system;
    const SystemWords& words;

    void call_of(Named which) const {
        code.load(16, words.functions[which]);
        code.call_register(16);
    }
    void goes_to(Named which) const {
        code.load(16, words.functions[which]);
        code.word(0xd61f0200);  // br x16
    }

    // For each thread that ends, as the destructor of the key: the area is there through every
    // round of the destructors, which may use its variables still, and goes in the last.
    void leave() const {
        constexpr std::uint32_t kRounds = 4;    // PTHREAD_DESTRUCTOR_ITERATIONS
        code.word(0xf9400008);                  // ldr x8, [x0]: the system's first word, for us
        code.word(0x91000508);                  // add x8, x8, #1
        code.word(0xf9000008);                  // str x8, [x0]
        code.word(0xf100011f | kRounds << 10);  // cmp x8, #kRounds
        const auto is_last = code.branches(kHigherOrSame);
        code.word(0xaa0003e1);  // mov x1, x0
        code.address(16, words.once);
        code.word(0xb9400600);  // ldr w0, [x16, #4]
        code.word(0x51000400);  // sub w0, w0, #1
        goes_to(set_kept);
        code.arrives(is_last);
        code.constant(1, system.size);
        code.constant(2, system.align);
        goes_to(release);
    }

    // Makes the key: run once, by `pthread_once`.
    void make_key(std::uint64_t leave) const {
        code.word(0xa9be7bfd);  // stp x29, x30, [sp, #-32]!
        code.word(0x910003fd);  // mov x29, sp
        code.word(0x910043e0);  // add x0, sp, #16
        code.adr(1, leave);
        call_of(create_key);
        const auto made = code.branches(is_zero(0, false));
        code.word(kStop);  // there are no more keys
        code.arrives(made);
        code.word(0xb94013e9);  // ldr w9, [sp, #16]
        code.word(0x11000529);  // add w9, w9, #1
        code.address(8, words.once + 4);
        code.word(0x889ffd09);  // stlr w9, [x8]
        code.word(0xa8c27bfd);  // ldp x29, x30, [sp], #32
        code.word(kReturn);
    }

    // Gives the calling thread's area in x0, as any function does.
    void find(std::uint64_t make_key) const {
        code.word(0xa9be7bfd);  // stp x29, x30, [sp, #-32]!
        code.word(0x910003fd);  // mov x29, sp
        code.word(0xf9000bf3);  // str x19, [sp, #16]
        code.address(19, words.once);
        code.word(0x91001268);  // add x8, x19, #4
        code.word(0x88dffd00);  // ldar w0, [x8]
        const auto has_key = code.branches(not_zero(0, false));
        code.word(0xaa1303e0);  // mov x0, x19
        code.adr(1, make_key);
        call_of(once);
        code.word(0xb9400660);  // ldr w0, [x19, #4]
        code.arrives(has_key);
        code.word(0x51000400);  // sub w0, w0, #1
        call_of(get_kept);
        const auto has_area = code.branches(not_zero(0, true));
        code.constant(0, system.size);
        code.constant(1, system.align);
        call_of(allocate);
        const auto allocated = code.branches(not_zero(0, true));
        code.word(kStop);  // there is no memory for it
        code.arrives(allocated);
        code.word(0xf9000fe0);  // str x0, [sp, #24]
        code.constant(9, system.size);
        code.word(0xaa0003ea);  // mov x10, x0
        code.word(0xa8817d5f);  // stp xzr, xzr, [x10], #16
        code.word(0xf1004129);  // subs x9, x9, #16
        code.word(0x54ffffc1);  // b.ne, to the store
        if (system.filled) {
            code.constant(9, system.filled);
            code.address(10, system.data);
            code.constant(11, system.lead);
            code.word(0x8b0b000b);  // add x11, x0, x11
            code.word(0x3840154c);  // ldrb w12, [x10], #1
            code.word(0x3800156c);  // strb w12, [x11], #1
            code.word(0xf1000529);  // subs x9, x9, #1
            code.word(0x54ffffa1);  // b.ne, to the load
        }
        code.word(0xb9400660);  // ldr w0, [x19, #4]
        code.word(0x51000400);  // sub w0, w0, #1
        code.word(0xf9400fe1);  // ldr x1, [sp, #24]
        call_of(set_kept);
        const auto kept = code.branches(is_zero(0, false));
        code.word(kStop);
        code.arrives(kept);
        code.word(0xf9400fe0);  // ldr x0, [sp, #24]
        code.arrives(has_area);
        code.word(0xf9400bf3);  // ldr x19, [sp, #16]
        code.word(0xa8c27bfd);  // ldp x29, x30, [sp], #32
        code.word(kReturn);
    }

    // `finds`, with every register kept but x0 and x30. `flags` as well, where it stands for one
    // instruction; a descriptor's function may change them.
    void keeping(bool flags, const std::function<void()>& finds) const {
        code.word(0xa9bf7bfd);                 // stp x29, x30, [sp, #-16]!
        code.word(0x910003fd);                 // mov x29, sp
        code.word(0xd10003ff | kStack << 10);  // sub sp, sp, #kStack
        keep(code, false);
        if (flags)
            code.word(0xd53b4209), store(code, 9, kFlags);  // mrs x9, nzcv
        finds();
        if (flags)
            load(code, 9, kFlags), code.word(0xd51b4209);
        keep(code, true);
        code.word(0x910003ff | kStack << 10);  // add sp, sp, #kStack
        code.word(0xa8c17bfd);                 // ldp x29, x30, [sp], #16
        code.word(kReturn);
    }
    // The thread pointer, as the image's code reads it, taken from the address in x0.
    void from_pointer(std::uint64_t find) const {
        if (system.own_pointer) {
            store(code, 0, kFlags);
            code.call(find);
            code.word(0xaa0003e9);  // mov x9, x0
            load(code, 0, kFlags);
        } else {
            code.word(0xd53bd049);  // mrs x9, tpidr_el0
        }
        code.word(0xcb090000);  // sub x0, x0, x9
    }
    // A descriptor of a variable of the image's own: its second word is the offset in the area.
    void describe_own(std::uint64_t find) const {
        if (system.own_pointer) {
            code.word(0xf9400400);  // ldr x0, [x0, #8]
            code.word(kReturn);
            return;
        }
        keeping(false, [&] {
            store(code, 0, kGiven);
            code.call(find);
            load(code, 9, kGiven);
            code.word(0xf9400529);  // ldr x9, [x9, #8]
            code.word(0x8b090000);  // add x0, x0, x9
            from_pointer(find);
        });
    }
    // One found by a name: the second word is the address of two, the function that gives the
    // variable's address and what is added.
    void describe_named(std::uint64_t find) const {
        keeping(false, [&] {
            code.word(0xf9400400);  // ldr x0, [x0, #8]
            store(code, 0, kGiven);
            code.word(0xf9400010);  // ldr x16, [x0]
            code.call_register(16);
            load(code, 9, kGiven);
            code.word(0xf9400529);  // ldr x9, [x9, #8]
            code.word(0x8b090000);  // add x0, x0, x9
            from_pointer(find);
        });
    }
    // The address of a variable, for others.
    void offer(std::uint64_t find, std::uint64_t offset) const {
        code.word(0xa9bf7bfd);  // stp x29, x30, [sp, #-16]!
        code.word(0x910003fd);  // mov x29, sp
        code.call(find);
        code.constant(9, offset);
        code.word(0x8b090000);  // add x0, x0, x9
        code.word(0xa8c17bfd);  // ldp x29, x30, [sp], #16
        code.word(kReturn);
    }
    // The thread pointer where the program has it to itself, got and set as a function that keeps
    // the rest: in x0.
    void get_pointer(std::uint64_t find) const {
        code.call(find);
        code.word(0xf9400000 | kPointerKept / 8 << 10);  // ldr x0, [x0, #kPointerKept]
    }
    void set_pointer(std::uint64_t find) const {
        store(code, 0, kGiven);
        code.call(find);
        load(code, 9, kGiven);
        code.word(0xf9000009 | kPointerKept / 8 << 10);  // str x9, [x0, #kPointerKept]
    }
    // In the place of an instruction at `at` that read the thread pointer into `to`.
    void read(std::uint64_t at, unsigned to, std::uint64_t apart) const {
        const bool is_link = to == 30;
        // What is changed on the way is kept but where it is what is read.
        code.word(is_link ? 0xf81f0fe0 : 0xa9bf03fe);  // str x0 | stp x30, x0, [sp, #-16]!
        code.call(apart);
        code.word(0xaa0003e0 | to);  // mov to, x0
        if (is_link)
            code.word(0xf84107e0);  // ldr x0, [sp], #16
        else
            code.word(to ? 0xa8c103fe : 0xf84107fe);  // ldp x30, x0 | ldr x30, [sp], #16
        code.branch(at + 4);
    }

    // In the place of one that set it from `from`.
    void set(std::uint64_t at, unsigned from, std::uint64_t apart) const {
        code.word(0xa9bf03fe);               // stp x30, x0, [sp, #-16]!
        code.word(0xaa0003e0 | from << 16);  // mov x0, from
        code.call(apart);
        code.word(0xa8c103fe);  // ldp x30, x0, [sp], #16
        code.branch(at + 4);
    }

    // A system call as a function: its number comes in x8, as the system has it, and what it gives
    // is a negative number where it fails.
    void call_system() const {
        code.word(0xa9bf7bfd);  // stp x29, x30, [sp, #-16]!
        code.word(0x910003fd);  // mov x29, sp
        for (unsigned r = 6; r > 0; --r)
            code.word(0xaa0003e0 | (r - 1) << 16 | r);  // mov xr, x(r - 1)
        code.word(0xaa0803e0);                          // mov x0, x8
        call_of(ask);
        code.word(0xb100041f);  // cmn x0, #1
        const auto succeeded = code.branches(kNotEqual);
        call_of(error);
        code.word(0xb9800000);  // ldrsw x0, [x0]
        code.word(0xcb0003e0);  // neg x0, x0
        code.arrives(succeeded);
        code.word(0xa8c17bfd);  // ldp x29, x30, [sp], #16
        code.word(kReturn);
    }
    // In the place of a system call at `at`.
    void call_from(std::uint64_t at, std::uint64_t apart) const {
        code.word(0xf81f0ffe);  // str x30, [sp, #-16]!
        code.call(apart);
        code.word(0xd503201f);  // nop: it reads no register
        code.word(0xf84107fe);  // ldr x30, [sp], #16
        code.branch(at + 4);
    }
};

}  // namespace

std::optional<std::uint32_t> branch_from(std::uint64_t at, std::uint64_t to) {
    constexpr std::int64_t kReach = std::int64_t{1} << 27;
    const auto far = static_cast<std::int64_t>(to - at);
    if (far < -kReach || far >= kReach)
        return std::nullopt;
    return 0x14000000 | static_cast<std::uint32_t>(far >> 2 & 0x3ffffff);
}

SystemCode write_system(Code& code, const System& system, const SystemWords& words) {
    SystemCode out;
    if (!system.any())
        return out;
    const Writing writing{code, system, words};
    const auto begins = [&] {
        out.functions.push_back(code.at);
        return code.at;
    };
    if (system.has_area) {
        out.leave = begins(), writing.leave();
        const auto make_key = begins();
        writing.make_key(out.leave);
        out.find = begins(), writing.find(make_key);
    }
    const auto is_described = [&](bool by_name) {
        return std::ranges::any_of(system.places, [&](const System::Place& each) {
            return !each.fixed && each.pair.has_value() == by_name;
        });
    };
    if (is_described(false))
        out.own = begins(), writing.describe_own(out.find);
    if (is_described(true))
        out.named = begins(), writing.describe_named(out.find);
    for (const auto& each : system.offers)
        out.offered.push_back(begins()), writing.offer(out.find, each.offset);
    if (!system.calls.empty())
        out.call = begins(), writing.call_system();
    // And where the thread it begins sets its pointer, in the code of this function.
    std::optional<System::Read> own;
    if (system.is_static) {
        const auto calls = write_static_calls(code, words, out.find, out.call, out.functions);
        own = calls.sets, out.call = calls.call;
    }
    if (system.reads.empty() && system.calls.empty() && !system.is_static)
        return out;
    out.apart = code.at;
    std::uint64_t reads = 0, calls = 0, sets_it = 0;
    if (!system.reads.empty())
        reads = begins(), writing.keeping(true, [&] {
            system.is_static ? writing.get_pointer(out.find) : code.call(out.find);
        });
    if (!system.calls.empty())
        calls = begins(), writing.keeping(true, [&] { code.call(out.call); });
    if (system.is_static)
        sets_it = begins(), writing.keeping(true, [&] { writing.set_pointer(out.find); });
    out.places = begins();
    for (const auto& [at, to] : system.reads)
        writing.read(at, to, reads);
    for (const auto at : system.calls)
        writing.call_from(at, calls);
    for (const auto& [at, from] : system.sets)
        writing.set(at, from, sets_it);
    if (own) {
        code.written(own->at) = *branch_from(own->at, code.at);
        writing.set(own->at, own->which, sets_it);
    }
    out.end = code.at;
    return out;
}

// ── what a program says ──

std::expected<System, std::string> system_of(const Program& program) {
    const auto wrong = [](std::string what) { return std::unexpected(std::move(what)); };
    System out;
    if (program.is_static) {
        out.is_static = out.has_area = true;
        out.size = kStaticArea;
        return out;
    }
    const auto& [file, segments, symbols, relocations, name_of, offered, is_library, _] = program;
    const auto storage = std::ranges::find(segments, kThreadLocal, &Segment::type);
    const bool has_storage = storage != segments.end();
    if (has_storage) {
        if (storage->size > kMostSize || storage->file_size > storage->size)
            return wrong("its thread-local storage cannot be read");
        out.align = std::max<std::uint64_t>(storage->align, 16);
        if (!std::has_single_bit(out.align) || out.align > kMostAlign)
            return wrong(std::format("its thread-local storage asks for an alignment of {}",
                                     storage->align));
        // As every linker and loader of the architecture counts.
        const auto align = std::max<std::uint64_t>(storage->align, 1);
        out.lead = kOfSystem + ((storage->address - kOfSystem) & (align - 1));
        out.data = storage->address, out.filled = storage->file_size;
        out.size = out.lead + storage->size;
        out.has_area = true;
    } else {
        out.size = kOfSystem;
    }

    // Those others find by name: each that has a name others see.
    std::unordered_map<std::uint32_t, std::size_t> offer_of;
    for (std::uint32_t i = 1; i < symbols.size(); ++i) {
        const auto& each = symbols[i];
        if (each.type() != kVariableOfThread || each.section == kUndefined || !each.binding() ||
            (each.other & 3) == 1 || (each.other & 3) == 2)  // internal, hidden
            continue;
        if (!has_storage || each.value >= storage->size)
            return wrong("a thread-local variable lies outside its storage");
        // A program may have room of its own for a library's variable, which begins as zeros then.
        offer_of[i] = out.offers.size();
        out.offers.push_back(
            {.symbol = i,
             .offset = out.lead + each.value,
             .size = each.size,
             .weak = is_library && each.value >= storage->file_size && (each.other & 3) == 0});
    }

    for (const auto& table : relocations)
        for (auto at = table.at; at + kRelaEntry <= table.at + table.size; at += kRelaEntry) {
            if (table.of_calls && std::ranges::any_of(relocations, [&](const Relocations& other) {
                    return !other.of_calls && at >= other.at && at < other.at + other.size;
                }))
                continue;  // seen among the others, where one table holds both
            const auto info = file.get(at + 8, 8);
            const auto type = static_cast<std::uint32_t>(info);
            const auto symbol = static_cast<std::uint32_t>(info >> 32);
            if (type == kModuleOfVariable || type == kOffsetOfVariable)
                return wrong("it reaches thread-local storage by __tls_get_addr "
                             "(R_AARCH64_TLS_DTPMOD64), which an image does not");
            if (type != kDescriptor && type != kFixedOffset)
                continue;
            if (symbol >= symbols.size())
                return wrong("its relocations cannot be read");
            const auto addend = file.get(at + 16, 8);
            System::Place place{.entry = at,
                                .address = file.get(at, 8),
                                .among_calls = table.of_calls,
                                .fixed = type == kFixedOffset,
                                .offset = 0,
                                .pair = std::nullopt};
            const bool is_other = symbol && symbols[symbol].section == kUndefined;
            const auto name = symbol ? name_of(symbols[symbol].name) : std::string{};
            if (is_other && place.fixed) {
                // At an offset that stands: the program has room for the variable, and is who
                // the library that defines it finds it at.
                const auto its = offered.find(name_of_variable(name));
                if (its == offered.end())
                    return wrong(std::format("no library given has the thread-local variable {} "
                                             "that it asks for",
                                             name));
                if (is_library || !its->second.weak)
                    return wrong(std::format("it reaches the thread-local variable {} of another "
                                             "image at an offset "
                                             "fixed when it was linked (initial-exec, "
                                             "R_AARCH64_TLS_TPREL64), {}",
                                             name,
                                             is_library ? "which a library cannot"
                                                        : "and the variable begins with a value"));
                const auto [found, is_new] = offer_of.try_emplace(symbol, out.offers.size());
                if (is_new) {
                    const auto offset = round(out.size, 16);
                    out.offers.push_back(
                        {.symbol = symbol, .offset = offset, .size = its->second.size});
                    out.size = offset + std::max<std::uint64_t>(its->second.size, 1);
                }
                place.offset = out.offers[found->second].offset + addend;
            } else if (is_other || (symbol && !place.fixed && offer_of.contains(symbol) &&
                                    out.offers[offer_of[symbol]].weak)) {
                if (is_other && !offered.contains(name_of_variable(name)))
                    return wrong(std::format("no library given has the thread-local variable {} "
                                             "that it asks for",
                                             name));
                const System::Pair pair{symbol, addend};
                const auto found = std::ranges::find(out.pairs, pair);
                place.pair = static_cast<std::size_t>(found - out.pairs.begin());
                if (found == out.pairs.end())
                    out.pairs.push_back(pair);
            } else {
                // One that the library's own code has an offset for is where it is, for all.
                if (symbol && offer_of.contains(symbol))
                    out.offers[offer_of[symbol]].weak = false;
                const auto within = (symbol ? symbols[symbol].value : 0) + addend;
                if (!has_storage || within > storage->size)
                    return wrong("a thread-local variable lies outside its storage");
                place.offset = out.lead + within;
            }
            out.places.push_back(place);
        }
    out.has_area = out.has_area || !out.offers.empty();
    out.size = round(out.size, 16);
    // A program reads its own by offsets in its code; a library does where it asks for offsets.
    out.own_pointer = out.has_area && (!is_library || std::ranges::contains(out.places, true,
                                                                            &System::Place::fixed));
    return out;
}

}  // namespace okbc::front
