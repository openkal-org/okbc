// The module: its sections, as docs/spec/module.md describes them.
module okbc.wasm;

import std;
import okbc.ir;
import :code;
import :features;
import :room;

namespace okbc::wasm {

namespace {

using ir::Type;

constexpr std::uint32_t kStarted = 0, kRoom = 1, kBase = 2, kEnd = 3, kEntry = 4, kFirstSlot = 5;
constexpr std::uint64_t kMostPages = 65536;

std::string escaped(std::string_view text) {
    std::string out;
    for (const char each : text) {
        if (each == '"' || each == '\\')
            out += '\\', out += each;
        else if (static_cast<unsigned char>(each) < 0x20)
            out += std::format("\\u{:04x}", static_cast<int>(each));
        else
            out += each;
    }
    return out;
}

// The table holds the functions a call may go to, in the order of their addresses. A map in the
// memory, past what the image takes, says for each 128 bytes of code at which of their 32 words a
// function begins (a bit each) and how many begin before them.
std::vector<std::byte> map_of(const std::map<std::uint64_t, std::uint32_t>& callable,
                              std::uint64_t low, std::uint64_t span) {
    std::vector<std::uint32_t> words(2 * (span / 4 / 32 + 1), 0);  // one past the last has no bit
    for (const auto& [address, function] : callable)
        words[(address - low) / 128 * 2] |= 1u << ((address - low) / 4 % 32);
    std::uint32_t before = 0;
    for (std::size_t i = 0; i < words.size(); i += 2)
        words[i + 1] = before, before += static_cast<std::uint32_t>(std::popcount(words[i]));
    std::vector<std::byte> bytes;
    bytes.reserve(words.size() * 4);
    for (const auto word : words)
        for (int k = 0; k < 4; ++k)
            bytes.push_back(static_cast<std::byte>(word >> (8 * k)));
    return bytes;
}

// The table's element for an address, and -1, which no table has, for one no function a call may go
// to begins at. The address is turned into a number of words from the lowest: one that is no
// multiple of 4 turns into a number past every function, and so reads, as every number past them
// does, a word of the map with no bit. The bit of the address is moved to the top, above the bits
// of the functions before it, and those left are counted.
ir::Function slot_of(std::uint64_t low, std::uint64_t span, std::uint64_t map) {
    using ir::Op;
    ir::Builder build{"okbc.slot", {.takes = {Type::i64}, .gives = {Type::i32}}};
    const auto wide = [&](std::uint64_t value) {
        return build.constant(Type::i64, static_cast<std::int64_t>(value));
    };
    const auto small = [&](std::uint32_t value) { return build.constant(Type::i32, value); };
    const auto two = [&](Op op, ir::Value one, ir::Value other) {
        return build.make(op, build.type_of(one), {one, other});
    };
    const auto turned = two(Op::rotr, two(Op::sub, build.parameter(0, 0), wide(low)), wide(2));
    const auto past = wide(span / 4);
    const auto word = build.make(Op::select, Type::i64,
                                 {build.make(Op::lt_u, Type::i32, {turned, past}), turned, past});
    const auto entry =
        two(Op::add, wide(map),
            two(Op::bit_and, two(Op::shr_u, word, wide(2)), wide(~std::uint64_t{7})));
    const auto shift =
        two(Op::bit_xor, build.make(Op::trunc, Type::i32, {word}), small(0xffffffffu));
    const auto up_to = two(Op::shl, build.make(Op::load, Type::i32, {entry}, 0, 4),
                           shift);  // the bits up to its own
    const auto element = two(Op::add, build.make(Op::load, Type::i32, {entry}, 4, 4),
                             build.make(Op::popcount, Type::i32, {up_to}));
    const auto found = build.make(Op::lt_s, Type::i32, {up_to, small(0)});
    build.give({{build.make(Op::select, Type::i32,
                            {found, two(Op::sub, element, small(1)), small(0xffffffffu)})}});
    return std::move(build).finish();
}

std::string said(const Layout& layout, const ir::Module& program,
                 const std::vector<std::string>& needs) {
    std::string out = std::format("{{\"format\":1,\"okbc\":\"{}\",\"translation\":{},\"sha256\":\"",
                                  escaped(layout.version), layout.translation);
    for (const auto byte : layout.digest)
        out += std::format("{:02x}", byte);
    out += std::format("\",\"base\":{},\"end\":{},\"entry\":{},\"stop\":{},\"imports\":[",
                       layout.base, layout.end, layout.entry, kStop);
    for (std::size_t i = 0; i < program.imports.size(); ++i)
        out += std::format("{}\"{}\"", i ? "," : "", escaped(program.imports[i].name));
    out += "],\"libraries\":[";
    for (std::size_t i = 0; i < layout.libraries.size(); ++i)
        out += std::format("{}{{\"name\":\"{}\",\"at\":{}}}", i ? "," : "",
                           escaped(layout.libraries[i].first), layout.libraries[i].second);
    out += "],\"weak\":[";
    for (std::size_t i = 0; i < layout.weak.size(); ++i) {
        out +=
            std::format("{}{{\"name\":\"{}\",\"at\":[", i ? "," : "", escaped(layout.weak[i].name));
        for (std::size_t k = 0; k < layout.weak[i].words.size(); ++k)
            out += std::format("{}{}", k ? "," : "", layout.weak[i].words[k]);
        out += "]}";
    }
    out += "],\"needs\":[";
    for (std::size_t i = 0; i < needs.size(); ++i)
        out += std::format("{}\"{}\"", i ? "," : "", needs[i]);
    out += "]}";
    return out;
}

// `okbc.enter(address, first, second, stack, thread)`: the function at the address, called through
// the table. Where the program can begin a copy of itself it goes by `run`.
Code enter_of(std::uint32_t type, std::uint32_t slot_of, std::optional<std::uint32_t> run) {
    constexpr std::uint32_t kAddress = 0, kFirst = 1, kSecond = 2, kStack = 3, kThread = 4;
    const auto global = [](std::int64_t word) {
        return kFirstSlot + static_cast<std::uint32_t>(word);
    };
    Code code;
    code.u(0);
    const auto get = [&](std::uint32_t local) { code.byte(0x20), code.u(local); };
    const auto hold = [&](std::int64_t word) { code.byte(0x24), code.u(global(word)); };
    get(kThread), hold(ir::word::thread);
    for (const auto word : {ir::word::frame, ir::word::link})
        code.op({0x42, 0}), hold(word);  // no frame below
    if (run)
        code.op({0x42, 0}), hold(ir::word::resume);
    get(kFirst), get(kSecond);
    for (int i = 0; i < 7; ++i)
        code.op({0x42, 0});
    get(kStack), get(kAddress);
    if (run) {
        code.byte(0x10), code.u(*run);
    } else {
        code.byte(0x10), code.u(slot_of);
        code.byte(0x11), code.u(type), code.byte(0);
    }
    code.op({0x1a, 0x0b});  // x1 is not given
    return code;
}

// What `run` goes by: the helper and the type of a call through the table, the runner's import that
// begins a copy and the address the program has of what stands for it, and the global of the room.
struct Runs {
    std::uint32_t type{0}, slot_of{0}, begins{0}, room{0};
    std::uint64_t copy{0};
};

// `okbc.run(x0, …, x8, sp, address)`: the call, and the copies of the program begun beneath it
// (M-20). A copy passes here with every activation's record written below it: the runner is asked
// for the copy, and this instance makes its activations anew from the records, from the outermost.
// The copy itself begins here, at what stands for the import: it calls what the program named, and
// only where that leaves for a caller that is not there are the activations made anew, up to the
// one it leaves for.
Code run_of(const Runs& by) {
    constexpr std::uint32_t kX0 = 0, kStack = 9, kAddress = 10, kAnew = 11, kNext = 12,
                            kPending = 13, kEnd = 14, kRoom = 15, kTo = 16, kBelow = 17,
                            kFirst = 18, kSecond = 19, kBlock = 20, kAt = 21, kFound = 22;
    Code code;
    code.u(5);
    code.u(1), code.byte(0x7f);
    code.u(3), code.byte(0x7e);
    code.u(1), code.byte(0x7f);
    code.u(5), code.byte(0x7e);
    code.u(2), code.byte(0x7f);
    const auto get = [&](std::uint32_t local) { code.byte(0x20), code.u(local); };
    const auto set = [&](std::uint32_t local) { code.byte(0x21), code.u(local); };
    const auto wide = [&](std::int64_t value) { code.byte(0x42), code.s(value); };
    const auto small = [&](std::int64_t value) {
        code.byte(0x41), code.s(static_cast<std::int32_t>(value));
    };
    const auto address = [&](std::uint32_t local) { get(local), code.byte(0xa7); };
    const auto load = [&](std::uint32_t local, std::uint32_t offset) {  // i64.load
        address(local), code.byte(0x29), code.u(3), code.u(offset);
    };
    const auto at32 = [&](std::uint32_t offset) {  // i32.load from the record at `kAt`
        get(kAt), code.byte(0x28), code.u(2), code.u(offset);
    };
    const auto call_at_table = [&] {
        code.byte(0x10), code.u(by.slot_of);
        code.byte(0x11), code.u(by.type), code.byte(0);
    };

    get(kAddress), wide(static_cast<std::int64_t>(by.copy)), code.byte(0x51);
    code.op({0x04, 0x40});  // the copy begins
    get(kX0), set(kBlock);
    load(kBlock, 48), set(kPending);
    get(kBlock), set(kEnd);
    load(kBlock, 56), set(kAddress);
    load(kBlock, 64), set(kX0);
    wide(0), set(kX0 + 1);
    code.byte(0x0b);
    code.byte(0x23), code.u(by.room), set(kRoom);
    code.op({0x03, 0x40});
    code.stops();
    code.op({0x06, 0x40});  // in the loop: try
    get(kAnew), code.op({0x04, 0x40});
    get(kNext), code.byte(0x24), code.u(kFirstSlot + ir::word::resume);
    for (int i = 0; i < 10; ++i)
        wide(0);
    address(kNext), code.byte(0x28), code.u(2), code.u(0);
    small(-2), code.byte(0x71), code.byte(0xad);
    call_at_table();
    code.byte(0x0f);
    code.byte(0x05);
    for (std::uint32_t i = 0; i < 10; ++i)
        get(i);
    get(kAddress);
    call_at_table();
    code.byte(0x0f);
    code.byte(0x0b);

    code.op({0x07, 0x01});  // catch a copy: its last record
    set(kBlock);
    get(kRoom), code.byte(0x24), code.u(by.room);
    wide(static_cast<std::int64_t>(by.copy)), get(kBlock), load(kBlock, 72), load(kBlock, 80);
    for (int i = 0; i < 4; ++i)
        wide(0);
    load(kBlock, 72);
    code.byte(0x10), code.u(by.begins);
    set(kTo);
    address(kBlock), get(kTo), code.byte(0x37), code.u(3), code.u(16);
    address(kBlock), small(0), code.byte(0x36), code.u(2), code.u(8);
    load(kBlock, 48), set(kNext);
    small(1), set(kAnew);
    wide(0), set(kPending);
    code.op({0x0c, 1});

    code.op({0x07, 0x00});  // catch a `leave.to`: address, sp, x0, x1
    set(kSecond), set(kFirst), set(kBelow), set(kTo);
    get(kPending), code.byte(0x50), code.op({0x04, 0x40, 0x09, 1, 0x0b});  // thrown on
    get(kRoom), code.byte(0x24), code.u(by.room);
    // The innermost record of a function that can be come back into there: they lie from the
    // outermost up.
    small(0), set(kFound);
    address(kPending), set(kAt);
    code.op({0x02, 0x40, 0x03, 0x40});  // block, loop
    get(kAt), address(kEnd), code.byte(0x4f), code.op({0x0d, 1});
    at32(0), small(1), code.byte(0x71), code.op({0x04, 0x40});
    get(kTo), at32(0), small(-2), code.byte(0x71), code.byte(0xad), code.byte(0x7d);
    at32(8), code.byte(0xad), code.byte(0x54);
    get(kBelow), get(kAt), code.byte(0x29), code.u(3), code.u(16), code.byte(0x54);
    code.byte(0x71), code.op({0x04, 0x40}), get(kAt), set(kFound), code.byte(0x0b);
    code.byte(0x0b);
    get(kAt), at32(4), code.byte(0x6a), set(kAt);
    code.op({0x0c, 0, 0x0b, 0x0b});  // the next; end of loop, of block
    get(kFound), code.byte(0x45), code.op({0x04, 0x40});
    get(kTo), get(kBelow), get(kFirst), get(kSecond), code.op({0x08, 0x00, 0x0b});
    // After it, in place of the activations above: a record that leaves from there.
    get(kFound), get(kFound), code.byte(0x28), code.u(2), code.u(4), code.byte(0x6a), set(kAt);
    get(kAt), small(static_cast<std::int64_t>(by.copy)), code.byte(0x36), code.u(2), code.u(0);
    get(kAt), small(96), code.byte(0x36), code.u(2), code.u(4);
    get(kAt), small(1), code.byte(0x36), code.u(2), code.u(8);
    for (std::uint32_t i = 0; const auto local : {kTo, kBelow, kFirst, kSecond})
        get(kAt), get(local), code.byte(0x37), code.u(3), code.u(16 + 8 * i++);
    get(kPending), set(kNext);
    small(1), set(kAnew);
    wide(0), set(kPending);
    code.op({0x0c, 1});
    code.byte(0x0b);  // end of try
    code.byte(0x0b);  // end of loop
    code.byte(0x00);
    code.byte(0x0b);
    return code;
}

// The type of the function for records numbered `which` (`Indices::record`).
ir::Signature record_shape(std::uint32_t which) {
    ir::Signature shape;
    if (which < 2 * kMostHeld + 1) {  // (block, function, value, …)
        shape.takes = {Type::i64, Type::i32};
        shape.takes.insert(shape.takes.end(), which < kMostHeld ? which + 1 : which - kMostHeld,
                           Type::i64);
    } else {  // (record) → value, …
        shape.takes = {Type::i64};
        shape.gives.assign(which - 2 * kMostHeld, Type::i64);
    }
    return shape;
}

// `okbc.record.N(block, function, value, …)`: below the records under the block at `block`, one of
// the function and N values. Where the first says which call the activation was in and is -1, a
// call that does not come back to its caller, none is written.
Code record_of(std::uint32_t values, bool with_site) {
    const std::uint32_t kBlock = 0, kFunction = 1, kFirst = 2, kCursor = values + 2,
                        kAt = values + 3;
    const auto size = 8 + 8 * values;
    Code code;
    code.u(2);
    code.u(1), code.byte(0x7e);
    code.u(1), code.byte(0x7f);
    const auto get = [&](std::uint32_t local) { code.byte(0x20), code.u(local); };
    if (with_site)
        get(kFirst), code.op({0x42, 0x7f, 0x51, 0x04, 0x40, 0x0f, 0x0b});
    get(kBlock), code.byte(0xa7);
    get(kBlock), code.byte(0xa7), code.byte(0x29), code.u(3), code.u(48);
    code.byte(0x42), code.s(size), code.byte(0x7d), code.byte(0x22), code.u(kCursor);
    code.byte(0x37), code.u(3), code.u(48);
    get(kCursor), code.byte(0xa7), code.byte(0x21), code.u(kAt);
    get(kAt), get(kFunction), code.byte(0x36), code.u(2), code.u(0);
    get(kAt), code.byte(0x41), code.s(static_cast<std::int32_t>(size)), code.byte(0x36), code.u(2),
        code.u(4);
    for (std::uint32_t i = 0; i < values; ++i)
        get(kAt), get(kFirst + i), code.byte(0x37), code.u(3), code.u(8 + 8 * i);
    code.byte(0x0b);
    return code;
}

// `okbc.read.N(record)`: the first N values of a record.
Code read_of(std::uint32_t values) {
    Code code;
    code.u(0);
    for (std::uint32_t i = 0; i < values; ++i)
        code.op({0x20, 0x00, 0xa7, 0x29, 0x03}), code.u(8 + 8 * i);
    code.byte(0x0b);
    return code;
}
}  // namespace

// What is held of a module while its functions are written.
// What is found in writing a function, to be put into the module in its turn.
struct Writing::Made {
    std::uint32_t function{0};
    Body body;
    Frame frame;
    Calls calls;
    std::vector<std::uint32_t> taken;  // the functions whose address it has
    bool leaves{false}, fused{false}, widening{false};
    std::vector<std::uint32_t> exported;  // of what a runner calls by name: what it calls
    // Of one that stands for a narrowed function: that one, and where its words lie.
    std::optional<std::pair<std::uint32_t, Places>> stands;
};

struct Writing::State {
    ir::Module all;  // declarations: the module's functions, then the helpers
    Layout layout;
    std::uint32_t own{0};   // functions of the module
    std::uint32_t next{0};  // the one to be written next
    std::map<std::uint64_t, std::uint32_t> callable;
    std::vector<ir::Data> segments;  // the data, the map of the table last
    std::uint32_t least_map{0};
    ir::Module helpers_of_module;
    Helpers helpers;
    std::uint32_t slot_function{0};
    std::vector<ir::Signature> types;
    std::vector<Body> written;
    std::vector<Frame> frames;
    std::vector<Calls> calls;
    std::set<std::uint32_t> taken;          // whose address some code has
    std::vector<std::uint32_t> stands_for;  // of a function that stands for a narrowed one, which
    std::vector<Places>
        places;  // of each narrowed function, where its words lie in the module's signature
    std::optional<ir::Problem> wrong;
    bool leaves{false}, fused{false}, widening{false};
    // Which of the functions for records are called.
    std::array<bool, kRecordFunctions> records{};
    std::vector<std::pair<std::uint32_t, std::uint32_t>>
        exports;  // the exports' functions and the ones they call

    // The task's words are globals from `kFirstSlot` on (`ir::word`); after them the least room a
    // runner gives each instance, past the most any one function takes, and the room left, counted
    // in a global of the module's own: an engine reaches an imported one by a pointer.
    std::uint32_t words() const {
        return layout.copying ? ir::word::with_resumption : ir::word::plain;
    }
    std::uint32_t least_global() const {
        return kFirstSlot + words();
    }
    std::uint32_t here_global() const {
        return least_global() + 1;
    }

    std::uint32_t type_of(const ir::Signature& signature) {
        const auto found = std::ranges::find(types, signature);
        if (found != types.end())
            return static_cast<std::uint32_t>(found - types.begin());
        types.push_back(signature);
        return static_cast<std::uint32_t>(types.size() - 1);
    }
    // The imports of the program, then the runner's that makes a call somewhere else; the functions
    // after them.
    std::uint32_t named() const {
        return static_cast<std::uint32_t>(all.imports.size());
    }
    std::uint32_t imports() const {
        return named() + 1;
    }
    // After the module's functions: `okbc.enter`, its start function, the two of a call handed on;
    // where copies are made, `okbc.run` and those that write records.
    std::uint32_t after(std::uint32_t which) const {
        return imports() + static_cast<std::uint32_t>(all.functions.size()) + which;
    }
    std::uint32_t run_function() const {
        return after(4);
    }

    // The body of function `f`, lowered, and what is noted of it.
    std::expected<void, ir::Problem> write(std::uint32_t f, const ir::Function& function,
                                           Made& out) const {
        const Indices indices{.first_slot = kFirstSlot,
                              .imports = imports(),
                              .slot_of = imports() + slot_function,
                              .record = after(5)};
        // A body asks for the type of a call through an address: one of the module's signatures,
        // all of which have their types from the beginning.
        bool unknown = false;
        const std::function<std::uint32_t(const ir::Signature&)> typed =
            [&](const ir::Signature& signature) {
                const auto found = std::ranges::find(types, signature);
                unknown = unknown || found == types.end();
                return static_cast<std::uint32_t>(found - types.begin());
            };
        auto made = body_of(all, function, indices, layout.features, typed);
        if (!made)
            return std::unexpected(made.error());
        const Shapes shapes{
            .function =
                [&](std::uint32_t index) {
                    if (index >= after(5)) {
                        const auto shape = record_shape(index - after(5));
                        return std::pair{static_cast<std::uint32_t>(shape.takes.size()),
                                         static_cast<std::uint32_t>(shape.gives.size())};
                    }
                    const auto& signature = index < named()
                                                ? all.imports[index].signature
                                                : all.functions[index - imports()].signature;
                    return std::pair{static_cast<std::uint32_t>(signature.takes.size()),
                                     static_cast<std::uint32_t>(signature.gives.size())};
                },
            .type =
                [&](std::uint32_t index) {
                    return std::pair{static_cast<std::uint32_t>(types[index].takes.size()),
                                     static_cast<std::uint32_t>(types[index].gives.size())};
                },
        };
        const auto most = unknown ? std::nullopt : deepest(made->code.bytes, shapes);
        if (!most)
            return std::unexpected(ir::Problem{function.name, function.address,
                                               "the code written has an instruction not known"});
        out.function = f;
        out.frame = {static_cast<std::uint32_t>(function.signature.takes.size() +
                                                made->declared.size()),
                     *most};
        auto& of = out.calls;
        for (const auto& each : function.instructions) {
            if (each.op == ir::Op::call && each.callee < all.functions.size())
                of.direct.push_back(each.callee);
            if (each.op == ir::Op::call_indirect)
                of.through = true;
            if (each.op == ir::Op::constant && each.type == Type::i64)
                if (const auto found = callable.find(static_cast<std::uint64_t>(each.immediate));
                    found != callable.end())
                    out.taken.push_back(found->second);
        }
        std::sort(of.direct.data(), of.direct.data() + of.direct.size());
        of.direct.erase(std::unique(of.direct.data(), of.direct.data() + of.direct.size()) -
                            of.direct.data() + of.direct.begin(),
                        of.direct.end());
        made->code.bytes.shrink_to_fit();
        out.body = std::move(*made);
        return {};
    }

    // What was written of a function, put where the module is made from.
    void keep(Made&& made) {
        const auto f = made.function;
        frames[f] = made.frame;
        for (const auto which : made.body.records)
            records[which] = true;
        calls[f] = std::move(made.calls);
        taken.insert(made.taken.begin(), made.taken.end());
        written[f] = std::move(made.body);
    }
};

Writing::Writing(ir::Module declared, Layout given) : state_{std::make_shared<State>()} {
    auto& state = *state_;
    state.layout = std::move(given);
    state.own = static_cast<std::uint32_t>(declared.functions.size());
    state.callable = std::move(declared.callable);
    state.all.imports = std::move(declared.imports);
    state.all.signatures = std::move(declared.signatures);
    state.all.exports = std::move(declared.exports);
    if (state.all.signatures.empty()) {
        state.wrong = ir::Problem{{}, 0, "the module has no signature of its functions"};
        return;
    }
    // The map of the table: past what the image takes.
    auto& layout = state.layout;
    const std::uint64_t low = state.callable.empty() ? layout.base : state.callable.begin()->first;
    const std::uint64_t high =
        state.callable.empty() ? layout.base : state.callable.rbegin()->first;
    const std::uint64_t span = high - low + 4;
    for (const auto& [address, function] : state.callable)
        if ((address - low) % 4)
            state.wrong =
                ir::Problem{{}, address, "an address a call may go to is not a multiple of 4"};
    const std::uint64_t map_at = (layout.end + 15) & ~std::uint64_t{15};
    state.segments = std::move(declared.data);
    state.segments.push_back({map_at, map_of(state.callable, low, span)});
    layout.end = map_at + state.segments.back().bytes.size();

    // The helpers, after the functions; the last of them reads the map, and every call through an
    // address asks it.
    state.helpers_of_module = helper_module();
    state.helpers_of_module.functions.push_back(slot_of(low, span, map_at));
    state.helpers = {.index = {}, .functions = state.own, .features = layout.features};
    for (std::uint32_t i = 0; i < state.helpers_of_module.functions.size(); ++i)
        state.helpers.index[state.helpers_of_module.functions[i].name] = i;
    state.slot_function =
        state.own + static_cast<std::uint32_t>(state.helpers_of_module.functions.size()) - 1;

    state.all.functions = std::move(declared.functions);
    for (const auto& helper : state.helpers_of_module.functions) {
        ir::Function declaration;
        declaration.name = helper.name, declaration.signature = helper.signature;
        state.all.functions.push_back(std::move(declaration));
    }
    const auto count = state.all.functions.size();
    state.written.resize(count), state.frames.resize(count), state.calls.resize(count);
    state.stands_for.assign(count, ir::kNone), state.places.resize(state.own);
    for (std::uint32_t f = 0; f < state.own; ++f)
        if (const auto found = state.callable.find(state.all.functions[f].address);
            found != state.callable.end() && found->second != f)
            state.stands_for[found->second] = f;
    // The signatures of the module have their types before any body is written: the first, of every
    // function of the image, is what `call_indirect` asks.
    for (const auto& signature : state.all.signatures)
        state.type_of(signature);
}

std::expected<std::shared_ptr<Writing::Made>, ir::Problem>
Writing::make(std::uint32_t f, ir::Function function) const {
    const auto& state = *state_;
    if (state.wrong)
        return std::unexpected(*state.wrong);
    if (f >= state.own || function.signature != state.all.functions[f].signature)
        return std::unexpected(
            ir::Problem{function.name, function.address, "not the function declared here"});
    auto made = std::make_shared<Made>();
    // Where the words of a narrowed function lie, as the function that stands for it says.
    if (const auto narrowed = state.stands_for[f]; narrowed != ir::kNone) {
        const auto& only = function.blocks[0];
        const auto instructions = function.instructions_of(only);
        const auto call = std::ranges::find(instructions, ir::Op::call, &ir::Instruction::op);
        if (call == instructions.end())
            return std::unexpected(ir::Problem{function.name, function.address,
                                               "a function that stands for another calls nothing"});
        Places places;
        for (const auto argument : function.operands_of(*call))
            places.takes.push_back(argument - only.parameter);
        const auto results = function.operands_of(only);
        for (std::uint32_t k = 0; k < call->result_count; ++k)
            places.gives.push_back(static_cast<std::uint32_t>(
                std::ranges::find(results, call->result + k) - results.begin()));
        made->stands.emplace(narrowed, std::move(places));
    }
    for (const auto& each : function.instructions) {
        made->leaves = made->leaves || each.op == ir::Op::leave_to;
        made->fused = made->fused || each.op == ir::Op::f_fma;
        made->widening =
            made->widening || ((each.op == ir::Op::mul_high_s || each.op == ir::Op::mul_high_u) &&
                               each.type == Type::i64);
    }
    made->leaves = made->leaves || !function.resumes.empty();
    for (const auto& each : state.all.exports)  // what a runner calls by name, and what that calls
        if (each.function == f)
            for (const auto& call : function.instructions)
                if (call.op == ir::Op::call)
                    made->exported.push_back(call.callee);
    // What writing with wasm's operations makes, in the order every build of okbc gives it.
    auto lowered = lower(state.all, function, state.helpers);
    function = {};
    ir::canonical(lowered);
    if (const auto written = state.write(f, lowered, *made); !written)
        return std::unexpected(written.error());
    return made;
}

std::expected<void, ir::Problem> Writing::take(std::shared_ptr<Made> made) {
    auto& state = *state_;
    if (state.wrong)
        return std::unexpected(*state.wrong);
    const auto f = state.next++;
    if (!made || made->function != f)
        return std::unexpected(ir::Problem{{}, 0, "not the function that comes next"});
    if (made->stands)
        state.places[made->stands->first] = std::move(made->stands->second);
    state.leaves = state.leaves || made->leaves;
    state.fused = state.fused || made->fused;
    state.widening = state.widening || made->widening;
    for (const auto callee : made->exported)
        state.exports.push_back({f, callee});
    state.keep(std::move(*made));
    return {};
}

std::expected<void, ir::Problem> Writing::function(ir::Function function) {
    auto made = make(state_->next, std::move(function));
    if (!made)
        return std::unexpected(made.error());
    return take(std::move(*made));
}

std::expected<std::vector<std::byte>, ir::Problem> Writing::finish() {
    auto& state = *state_;
    if (state.wrong)
        return std::unexpected(*state.wrong);
    if (state.next != state.own)
        return std::unexpected(ir::Problem{{}, 0, "not every function was written"});
    auto& all = state.all;
    auto& layout = state.layout;
    const auto internal = all.signatures.front();

    // Of the helpers, those something calls, and those they call, are written; the others only hold
    // their places.
    const auto helper_count = static_cast<std::uint32_t>(state.helpers_of_module.functions.size());
    {
        std::vector<bool> used(helper_count, false);
        used[helper_count - 1] = true;
        for (std::uint32_t f = 0; f < state.own; ++f)
            for (const auto g : state.calls[f].direct)
                if (g >= state.own)
                    used[g - state.own] = true;
        for (std::uint32_t i = helper_count; i-- > 0;)
            if (used[i])
                for (const auto& each : state.helpers_of_module.functions[i].instructions)
                    if (each.op == ir::Op::call)
                        used[each.callee] = true;
        for (std::uint32_t i = 0; i < helper_count; ++i) {
            const auto f = state.own + i;
            if (!used[i]) {
                state.written[f].code.op({0x00, 0x0b});
                continue;
            }
            auto helper = std::move(state.helpers_of_module.functions[i]);
            for (auto& each : helper.instructions)
                if (each.op == ir::Op::call)
                    each.callee += state.own;
            ir::canonical(helper);
            Made made;
            if (auto done = state.write(f, helper, made); !done)
                return std::unexpected(done.error());
            state.keep(std::move(made));
        }
    }

    // The tag of what leaves activations from the middle: (address, sp, x0, x1).
    const bool leaves = state.leaves, copies = layout.copying.has_value();
    const auto tag_type =
        leaves || copies ? state.type_of({{Type::i64, Type::i64, Type::i64, Type::i64}, {}}) : 0;
    // And that of a copy of the program passing: (where its last record is).
    const auto copy_type = copies ? state.type_of({{Type::i64}, {}}) : 0;
    const ir::Signature enter_shape{{Type::i64, Type::i64, Type::i64, Type::i64, Type::i64},
                                    {Type::i64}};
    const ir::Signature start_shape{}, renew_shape{{Type::i32}, {}};
    // What a call handed on takes: the module's signature and the table's element.
    ir::Signature handed_shape = internal;
    handed_shape.takes.push_back(Type::i32);

    const auto named = state.named(), deeper = named, imports = state.imports();
    const auto functions = static_cast<std::uint32_t>(all.functions.size());
    const auto enter = imports + functions, start = enter + 1, hand_on = start + 1,
               continue_at = hand_on + 1;
    const auto added = 5 + (copies ? 1 + kRecordFunctions : 0);
    const auto renew = enter + added - 1;  // behind all others
    const auto deeper_type = state.type_of({{Type::i64}, {}});
    const auto taken = costs(all, state.own, state.callable, state.segments, state.calls,
                             state.taken, state.frames, state.slot_function);

    // The element of the table of each address.
    std::map<std::uint64_t, std::uint32_t> element;
    for (std::uint32_t at = 0; const auto& [address, function] : state.callable)
        element[address] = at++;

    // The bodies, each made as it goes in and let go of as it is.
    std::uint32_t least = 4096;
    std::vector<Code> bodies;
    bodies.reserve(functions + added);
    for (std::uint32_t f = 0; f < functions; ++f) {
        auto& body = state.written[f];
        const auto parameters = static_cast<std::uint32_t>(all.functions[f].signature.takes.size());
        if (!taken[f]) {
            Code whole = locals_of(body.declared);
            whole.append(body.code);
            bodies.push_back(std::move(whole));
        } else {
            least = std::max(least, taken[f]);
            auto places =
                state.places[f];  // a narrowed one's, as the function that stands for it says
            if (state.callable.at(all.functions[f].address) == f) {
                for (std::uint32_t i = 0; i < parameters; ++i)
                    places.takes.push_back(i);
                for (std::uint32_t r = 0; r < all.functions[f].signature.gives.size(); ++r)
                    places.gives.push_back(r);
            }
            bodies.push_back(with_room(body, parameters, places, taken[f], state.here_global(),
                                       element.at(all.functions[f].address), hand_on));
        }
        body = {};
    }
    bodies.push_back(enter_of(state.type_of(internal), imports + state.slot_function,
                              copies ? std::optional{state.run_function()} : std::nullopt));

    // The data: passive segments. `okbc.renew(first)` makes the instance as a new one is and, for
    // the first over a memory, writes them; the start function calls it.
    const auto& segments = state.segments;
    Code data;
    data.u(segments.size());
    Code begins, renews;
    begins.u(0);
    begins.byte(0x23), begins.u(kStarted), begins.byte(0x45);
    begins.byte(0x10), begins.u(renew), begins.byte(0x0b);
    renews.u(0);
    renews.byte(0x23), renews.u(kRoom), renews.byte(0x24),
        renews.u(state.here_global());  // what the runner gives this instance
    renews.op({0x42, 0x7f, 0x24}),
        renews.u(kFirstSlot + ir::word::monitor_address);  // no address is watched
    if (!segments.empty()) {
        renews.op({0x20, 0x00, 0x04, 0x40});
        for (std::size_t i = 0; i < segments.size(); ++i) {
            const auto& segment = segments[i];
            data.u(1);
            data.u(segment.bytes.size());
            for (const auto byte : segment.bytes)
                data.byte(std::to_integer<std::uint8_t>(byte));
            renews.byte(0x41), renews.s(static_cast<std::int32_t>(segment.address));
            renews.op({0x41, 0, 0x41}), renews.s(static_cast<std::int32_t>(segment.bytes.size()));
            renews.op({0xfc, 8}), renews.u(i), renews.byte(0);
        }
        renews.byte(0x0b);
    }
    renews.byte(0x0b);
    bodies.push_back(std::move(begins));
    const Words words{.first = kFirstSlot, .count = state.words()};
    bodies.push_back(deeper_enter(words, deeper, leaves, copies));
    bodies.push_back(
        continued(words, state.type_of(internal), leaves, copies, kRoom, state.here_global()));
    ir::Signature run_shape = internal;
    run_shape.takes.push_back(Type::i64);
    if (copies) {
        const auto& copying = *layout.copying;
        bodies.push_back(run_of({.type = state.type_of(internal),
                                 .slot_of = imports + state.slot_function,
                                 .begins = copying.number,
                                 .room = state.here_global(),
                                 .copy = copying.address}));
        for (std::uint32_t which = 0; which < kRecordFunctions; ++which) {
            if (!state.records[which]) {
                Code none;
                none.op({0x00, 0x00, 0x0b});
                bodies.push_back(std::move(none));
            } else if (which < 2 * kMostHeld + 1) {
                bodies.push_back(which < kMostHeld ? record_of(which + 1, true)
                                                   : record_of(which - kMostHeld, false));
            } else {
                bodies.push_back(read_of(which - 2 * kMostHeld));
            }
        }
        // What a runner calls by name goes by `run` as well.
        for (const auto& [f, callee] : state.exports) {
            Code wrapper;
            wrapper.u(0);
            for (std::uint32_t i = 0; i < 8; ++i)
                wrapper.byte(0x20), wrapper.u(i);
            wrapper.op({0x42, 0x00, 0x20, 0x08, 0x42});
            wrapper.s(static_cast<std::int64_t>(all.functions[callee].address));
            wrapper.byte(0x10), wrapper.u(state.run_function());
            wrapper.op({0x1a, 0x0b});
            bodies[f] = std::move(wrapper);
        }
    }

    bodies.push_back(std::move(renews));

    Code import_section;
    import_section.u(imports + 3);
    {
        const auto pages = (layout.end + 65535) / 65536;
        import_section.name("okbc"), import_section.name("memory");
        import_section.op({0x02, 0x03});  // shared, with a most
        import_section.u(pages), import_section.u(kMostPages);
    }
    for (const auto& imported : all.imports) {
        import_section.name("kal"), import_section.name(imported.name);
        import_section.byte(0x00), import_section.u(state.type_of(imported.signature));
    }
    import_section.name("okbc"), import_section.name("deeper");
    import_section.byte(0x00), import_section.u(deeper_type);
    import_section.name("okbc"), import_section.name("started");
    import_section.op({0x03, 0x7f, 0x00});
    import_section.name("okbc"), import_section.name("room");
    import_section.op({0x03, 0x7f, 0x01});

    Code function_section;
    function_section.u(functions + added);
    for (const auto& function : all.functions)
        function_section.u(state.type_of(function.signature));
    function_section.u(state.type_of(enter_shape)), function_section.u(state.type_of(start_shape));
    function_section.u(state.type_of(handed_shape)), function_section.u(deeper_type);
    if (copies) {
        function_section.u(state.type_of(run_shape));
        for (std::uint32_t which = 0; which < kRecordFunctions; ++which)
            function_section.u(state.type_of(record_shape(which)));
    }
    function_section.u(state.type_of(renew_shape));

    Code table_section;
    table_section.u(1);
    table_section.op({0x70, 0x00});
    table_section.u(state.callable.size());

    Code global_section;
    global_section.u(5 + state.words());
    global_section.op({0x7f, 0x00, 0x41}), global_section.s(static_cast<std::int32_t>(layout.base)),
        global_section.byte(0x0b);
    global_section.op({0x7f, 0x00, 0x41}), global_section.s(static_cast<std::int32_t>(layout.end)),
        global_section.byte(0x0b);
    global_section.op({0x7e, 0x00, 0x42}),
        global_section.s(static_cast<std::int64_t>(layout.entry)), global_section.byte(0x0b);
    global_section.op({0x7e, 0x01, 0x42, 0x00, 0x0b});  // the thread's word
    for (int i = 0; i < 8; ++i) {
        global_section.op({0x7b, 0x01, 0xfd, 0x0c});
        for (int k = 0; k < 16; ++k)
            global_section.byte(0);
        global_section.byte(0x0b);
    }
    global_section.op({0x7e, 0x01, 0x42, 0x7f, 0x0b});  // no address is watched: -1
    for (std::uint32_t i = ir::word::monitor_value; i < state.words(); ++i)
        global_section.op({0x7e, 0x01, 0x42, 0x00, 0x0b});
    global_section.op({0x7f, 0x00, 0x41}), global_section.s(static_cast<std::int32_t>(least)),
        global_section.byte(0x0b);
    global_section.op({0x7f, 0x01, 0x41, 0x00, 0x0b});  // the room left

    Code export_section;
    export_section.u(8 + all.exports.size());
    export_section.name("okbc.base"), export_section.byte(0x03), export_section.u(kBase);
    export_section.name("okbc.end"), export_section.byte(0x03), export_section.u(kEnd);
    export_section.name("okbc.entry"), export_section.byte(0x03), export_section.u(kEntry);
    export_section.name("okbc.enter"), export_section.byte(0x00), export_section.u(enter);
    export_section.name("okbc.continue"), export_section.byte(0x00), export_section.u(continue_at);
    export_section.name("okbc.renew"), export_section.byte(0x00), export_section.u(renew);
    export_section.name("okbc.least"), export_section.byte(0x03),
        export_section.u(state.least_global());
    export_section.name("okbc.thread"), export_section.byte(0x03),
        export_section.u(kFirstSlot);  // the thread's word
    for (const auto& each : all.exports) {
        export_section.name("okbc.export." + each.name), export_section.byte(0x00),
            export_section.u(imports + each.function);
    }

    Code element_section;
    element_section.u(1);
    element_section.op({0x00, 0x41, 0x00, 0x0b});
    element_section.u(state.callable.size());
    for (const auto& [address, function] : state.callable)
        element_section.u(imports + function);

    // What of the features the module in fact uses.
    std::vector<std::string> needs;
    if (layout.features.relaxed_simd && state.fused)
        needs.push_back("fused-madd");
    if (layout.features.wide_arithmetic && state.widening)
        needs.push_back("wide-arithmetic");

    std::vector<std::byte> out;
    const auto put = [&](std::span<const std::uint8_t> bytes) {
        const auto* from = reinterpret_cast<const std::byte*>(bytes.data());
        out.insert(out.end(), from, from + bytes.size());
    };
    const auto section = [&](std::uint8_t id, const Code& body) {
        Code head;
        head.byte(id), head.u(body.bytes.size());
        put(head.bytes), put(body.bytes);
    };
    {
        std::size_t code_size = 0;
        for (const auto& body : bodies)
            code_size += body.bytes.size() + 5;
        out.reserve(code_size + data.bytes.size() + 65536);
    }
    put(std::array<std::uint8_t, 8>{0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00});
    Code type_section;
    type_section.u(state.types.size());
    for (const auto& signature : state.types) {
        type_section.byte(0x60);
        type_section.u(signature.takes.size());
        for (const auto type : signature.takes)
            type_section.byte(type_byte(type));
        type_section.u(signature.gives.size());
        for (const auto type : signature.gives)
            type_section.byte(type_byte(type));
    }
    section(1, type_section);
    section(2, import_section);
    section(3, function_section);
    section(4, table_section);
    if (leaves || copies) {
        Code tags;
        tags.u(copies ? 2 : 1);
        tags.byte(0x00), tags.u(tag_type);
        if (copies)
            tags.byte(0x00), tags.u(copy_type);
        section(13, tags);
    }
    section(6, global_section);
    section(7, export_section);
    {
        Code start_section;
        start_section.u(start);
        section(8, start_section);
    }
    section(9, element_section);
    {
        Code count;
        count.u(segments.size());
        section(12, count);
    }
    {  // the code section: its size first, then each body as it is let go of
        Code count;
        count.u(bodies.size());
        std::size_t size = count.bytes.size();
        for (const auto& body : bodies) {
            Code length;
            length.u(body.bytes.size());
            size += length.bytes.size() + body.bytes.size();
        }
        Code head;
        head.byte(10), head.u(size);
        put(head.bytes), put(count.bytes);
        for (auto& body : bodies) {
            Code length;
            length.u(body.bytes.size());
            put(length.bytes), put(body.bytes);
            body = {};
        }
    }
    section(11, data);
    {
        Code custom;
        custom.name("okbc");
        const auto text = said(layout, all, needs);
        custom.bytes.insert(custom.bytes.end(), text.begin(), text.end());
        section(0, custom);
    }
    if (layout.names) {  // the custom section `name`: what each function is called
        Code list;
        list.u(imports + functions + added);
        std::uint32_t index = 0;
        const auto name = [&](std::string_view text) { list.u(index++), list.name(text); };
        for (const auto& imported : all.imports)
            name("kal." + imported.name);
        name("okbc.deeper");
        for (const auto& function : all.functions)
            name(function.name);
        name("okbc.enter"), name("okbc.start"), name("okbc.deeper.enter"), name("okbc.continue");
        if (copies) {
            name("okbc.run");
            for (std::uint32_t values = 1; values <= kMostHeld; ++values)
                name(std::format("okbc.record.{}", values));
            for (std::uint32_t values = 0; values <= kMostHeld; ++values)
                name(std::format("okbc.record.plain.{}", values));
            for (std::uint32_t values = 1; values <= kMostHeld; ++values)
                name(std::format("okbc.read.{}", values));
        }
        Code custom;
        custom.name("name");
        custom.byte(1);  // the names of functions
        custom.sized(list);
        section(0, custom);
    }
    return out;
}

std::expected<std::vector<std::byte>, ir::Problem> write(const ir::Module& program,
                                                         const Layout& layout) {
    ir::Module declared;
    declared.imports = program.imports, declared.signatures = program.signatures,
    declared.data = program.data, declared.exports = program.exports,
    declared.callable = program.callable;
    for (const auto& function : program.functions) {
        ir::Function declaration;
        declaration.name = function.name, declaration.address = function.address,
        declaration.signature = function.signature;
        declared.functions.push_back(std::move(declaration));
    }
    Writing writing{std::move(declared), layout};
    for (const auto& function : program.functions)
        if (auto done = writing.function(function); !done)
            return std::unexpected(done.error());
    return writing.finish();
}

}  // namespace okbc::wasm
