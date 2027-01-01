// The whole image: its functions, the imports and what reaches them through a pointer, its exports,
// and its memory with every address written in.
module okbc.aarch64;

import std;
import okbc.image;
import okbc.ir;
import okbc.parallel;
import :lifter;

namespace okbc::aarch64 {

namespace {

using ir::Type;

// A name the text form can write, and no other function's.
std::string name_for(std::string_view wanted, std::unordered_set<std::string>& taken) {
    std::string name;
    for (const char each : wanted)
        name += std::isalnum(static_cast<unsigned char>(each)) ||
                        std::string_view{"._$?"}.contains(each)
                    ? each
                    : '_';
    if (name.empty())
        name = "f";
    if (taken.insert(name).second)
        return name;
    for (int i = 2;; ++i)
        if (const auto other = std::format("{}.{}", name, i); taken.insert(other).second)
            return other;
}

ir::Signature internal_signature() {
    return {std::vector<Type>(kArguments + 1, Type::i64), {Type::i64, Type::i64}};
}
ir::Signature external_signature() {
    return {std::vector<Type>(kArguments, Type::i64), {Type::i64}};
}

constexpr std::int64_t kNotSupported = 7;  // kal_err_not_supported

// An import reached through an address: a function of the module's signature that calls it. A
// library's own memory functions are wasm's instead, and the call that begins a copy of the
// program, where none is to be, is refused here.
ir::Function thunk(const std::string& name, std::string_view imported, std::uint32_t callee,
                   bool own) {
    ir::Builder build{name, internal_signature()};
    const auto at = [&](std::uint32_t i) { return build.parameter(0, i); };
    ir::Value result = at(0);
    if (own && (imported == "memcpy" || imported == "memmove")) {
        build.act(ir::Op::memory_copy, Type::none, {at(0), at(1), at(2)});
    } else if (own && imported == "kal_space_start") {
        result = build.constant(Type::i64, kNotSupported);
    } else if (own && imported == "memset") {
        const auto byte = build.make(ir::Op::trunc, Type::i32, {at(1)});
        build.act(ir::Op::memory_fill, Type::none, {at(0), byte, at(2)});
    } else {
        std::vector<ir::Value> arguments;
        for (std::uint32_t i = 0; i < 8; ++i)
            arguments.push_back(at(i));
        arguments.push_back(at(kArguments));
        result = build.call(callee, external_signature(), arguments);
    }
    const std::array<ir::Value, 2> results{result, at(1)};
    build.give(results);
    return std::move(build).finish();
}

// A function of another image, whose address is in the word at `word`. It hands the caller's frame
// and link registers on, which that function may read.
ir::Function calls_bound(const std::string& name, const Context& context, std::uint64_t word) {
    ir::Builder build{name, context.internal};
    for (const auto of : {ir::word::frame, ir::word::link})
        build.act(ir::Op::slot_set, Type::i64, {build.make(ir::Op::slot_get, Type::i64, {}, of)},
                  of);
    std::vector<ir::Value> arguments;
    for (std::uint32_t i = 0; i <= kArguments; ++i)
        arguments.push_back(build.parameter(0, i));
    const auto address =
        build.make(ir::Op::load, Type::i64, {context.address_in(build, word)}, 0, 8);
    const auto results =
        build.call_indirect(address, context.signature_index, context.internal, arguments);
    const std::array<ir::Value, 2> given{results, results + 1};
    build.give(given);
    return std::move(build).finish();
}

// The last record of a copy, at the address `unwind` is given, below which every activation writes
// its own: a record itself, of the function that begins the copy. Offsets in bytes.
namespace copy {
constexpr std::int64_t element = 0, size = 4, leaves = 8;  // of every record; `leaves`: see below
constexpr std::int64_t result = 16;  // what the call gave; where it leaves, the four of `leave.to`
constexpr std::int64_t cursor = 48, entry = 56, argument = 64, stack = 72, out = 80;
constexpr std::int64_t bytes = 96;
}  // namespace copy

// `kal_space_start`: the call leaves every activation, each writing its record, and `okbc.enter`
// asks the runner for the copy below them. Made anew from the last record, it gives what the runner
// gave, or goes where the copy's beginning left for (M-20).
//
// While the program hears what it is asked for (`Op::hear`) there is none: that activation writes
// no record.
ir::Function begins_copy(const std::string& name, std::uint64_t address, bool hears) {
    ir::Builder build{name, internal_signature()};
    const auto at = [&](std::uint32_t i) { return build.parameter(0, i); };
    const auto wide = [&](std::int64_t value) { return build.constant(Type::i64, value); };
    const auto small = [&](std::int64_t value) { return build.constant(Type::i32, value); };
    const auto two = [&](ir::Op op, ir::Value one, ir::Value other) {
        return build.make(op, build.type_of(one), {one, other});
    };
    const auto read = [&](ir::Value from, std::int64_t offset) {
        return build.make(ir::Op::load, Type::i64, {from}, offset, 8);
    };
    const auto asked = build.local(Type::i64);
    build.set(asked, build.make(ir::Op::slot_get, Type::i64, {}, ir::word::resume));
    const auto back = build.block(), called = build.block();
    build.branch(build.make(ir::Op::ne, Type::i32, {build.get(Type::i64, asked), wide(0)}), back,
                 called);

    build.open(back);
    build.act(ir::Op::slot_set, Type::i64, {wide(0)}, ir::word::resume);
    const auto record = build.get(Type::i64, asked);
    const auto leaving = build.block(), given = build.block();
    build.branch(build.make(ir::Op::load, Type::i32, {record}, copy::leaves, 4), leaving, given);
    build.open(leaving);
    build.act(ir::Op::leave_to, Type::none,
              {read(record, copy::result), read(record, copy::result + 8),
               read(record, copy::result + 16), read(record, copy::result + 24)});
    build.trap();
    build.open(given);
    const std::array<ir::Value, 2> results{read(build.get(Type::i64, asked), copy::result), at(1)};
    build.give(results);

    build.open(called);
    if (hears) {
        const auto refused = build.block(), begins = build.block();
        build.branch(build.make(ir::Op::load, Type::i32, {wide(0)}, ir::low::hearing, 4), refused,
                     begins);
        build.open(refused);
        const std::array<ir::Value, 2> none{wide(kNotSupported), at(1)};
        build.give(none);
        build.open(begins);
    }
    const auto block =
        two(ir::Op::sub,
            two(ir::Op::bit_and, two(ir::Op::sub, at(kArguments), wide(128)), wide(-16)),
            wide(copy::bytes));
    build.store(Type::i32, block, small(static_cast<std::int64_t>(address)), copy::element, 4);
    build.store(Type::i32, block, small(copy::bytes), copy::size, 4);
    build.store(Type::i32, block, small(0), copy::leaves, 4);
    build.store(Type::i64, block, block, copy::cursor, 8);
    build.store(Type::i64, block, at(0), copy::entry, 8);
    build.store(Type::i64, block, at(1), copy::argument, 8);
    build.store(Type::i64, block, at(2), copy::stack, 8);
    build.store(Type::i64, block, at(3), copy::out, 8);
    build.act(ir::Op::unwind, Type::none, {block});
    build.trap();
    return std::move(build).finish();
}

// Makes the activation above a record anew: the function the next record says, which finds it in
// `word::resume`.
ir::Function next_anew(const std::string& name) {
    ir::Builder build{name, {{Type::i64}, {Type::i64, Type::i64}}};
    const auto wide = [&](std::int64_t value) { return build.constant(Type::i64, value); };
    const auto two = [&](ir::Op op, ir::Value one, ir::Value other) {
        return build.make(op, Type::i64, {one, other});
    };
    const auto read = [&](ir::Value from, std::int64_t offset) {
        return build.make(ir::Op::extend_u, Type::i64,
                          {build.make(ir::Op::load, Type::i32, {from}, offset, 4)}, 32);
    };
    const auto record = build.parameter(0, 0);
    const auto next = two(ir::Op::add, record, read(record, copy::size));
    build.act(ir::Op::slot_set, Type::i64, {next}, ir::word::resume);
    const auto address = two(ir::Op::bit_and, read(next, copy::element), wide(-2));
    const std::vector<ir::Value> none(kArguments + 1, wide(0));
    const auto results = build.call_indirect(address, 0, internal_signature(), none);
    const std::array<ir::Value, 2> given{results, results + 1};
    build.give(given);
    return std::move(build).finish();
}

// What a runner calls by name: eight arguments and the stack, the first result.
ir::Function wrapper(const std::string& name, std::uint32_t callee) {
    ir::Builder build{name, external_signature()};
    std::vector<ir::Value> arguments;
    for (std::uint32_t i = 0; i < 8; ++i)
        arguments.push_back(build.parameter(0, i));
    arguments.push_back(build.constant(Type::i64, 0));
    arguments.push_back(build.parameter(0, 8));
    const auto result = build.call(callee, internal_signature(), arguments);
    const std::array<ir::Value, 1> results{result};
    build.give(results);
    return std::move(build).finish();
}

bool own_memory_function(std::string_view name) {
    return name == "memcpy" || name == "memmove" || name == "memset";
}

// Whether the module has an import of its own and does not ask for it: a function that wasm has an
// operation for.
bool never_asked(const image::Image& image, bool binds, std::string_view name) {
    return (binds || !image.openkal) && own_memory_function(name);
}
// Whether the image's calls of an import go to a function of the module rather than to the runner.
bool answered_here(const image::Image& image, bool binds, std::string_view name) {
    return never_asked(image, binds, name) || name == "kal_space_start";
}

// Whether an import of a library is a name of another image's rather than the runner's. What begins
// a copy of the program is the program's own, which makes it.
bool of_another(std::string_view name, bool copies) {
    if (name == "kal_space_start")
        return copies;
    return !name.starts_with("kal_") && !name.starts_with("oki_") && !own_memory_function(name);
}

// `setjmp` by its names: it is come back into after a call of it, whichever image it is of.
bool is_setjmp(std::string_view name) {
    constexpr std::array<std::string_view, 5> kNames{"setjmp", "_setjmp", "__setjmp", "sigsetjmp",
                                                     "__sigsetjmp"};
    return std::ranges::contains(kNames, name);
}

// Whether a function saves the registers it was called with to be gone back to: it stores the link
// register through x0, its argument, and reads the stack pointer, as `setjmp` and `unw_getcontext`
// do. One that stores x1 through x0 as well saves them all, for an unwinder to walk the stack from.
struct Saves {
    bool registers{false}, all{false};
};
Saves saves_registers(const image::Image& image, const image::Function& function,
                      std::uint64_t end) {
    bool links = false, reads_sp = false, second = false;
    for (auto at = function.address; at + 4 <= end && at + 4 <= image.memory.size(); at += 4) {
        std::uint32_t word = 0;
        std::memcpy(&word, image.memory.data() + at, 4);
        const bool pair = (word & 0xfe400000) == 0xa8000000,
                   one = (word & 0xffc00000) == 0xf9000000;
        if ((pair || one) && field(word, 9, 5) == 0 &&
            (field(word, 4, 0) == 30 || (pair && field(word, 14, 10) == 30)))
            links = true;
        if ((pair || one) && field(word, 9, 5) == 0 &&
            (field(word, 4, 0) == 1 || (pair && field(word, 14, 10) == 1)))
            second = true;
        if ((word & 0xffffffe0) == 0x910003e0)
            reads_sp = true;  // MOV xN, sp
    }
    return {links && reads_sp, links && reads_sp && second};
}

// Of a function that hands its own return address on to one that saves its registers, as musl's
// `sigsetjmp` does (it stores x30 through x0, makes no frame, calls `setjmp` and takes x30 back
// from the memory): what stands behind that call, one run of instructions to its return or to a
// branch.
std::optional<image::Range> behind_saving(const Context& context, const image::Function& function,
                                          std::uint64_t end) {
    constexpr std::uint32_t kStore = 0xf900001e, kLoad = 0xf940001e;  // STR, LDR x30, [xN, #n]
    bool stored = false, loaded = false;
    std::uint64_t begin = 0;
    for (auto at = function.address; at + 4 <= end; at += 4) {
        const auto word = context.word_at(at);
        const auto flow = flow_of(word, at);
        if (moves_sp(word))
            return std::nullopt;
        if (!begin) {
            stored = stored || (word & 0xffc003ff) == kStore;
            if (flow.kind != Flow::call)
                continue;
            const auto target = target_of(context, flow.target);
            if (!stored || target.imported || !context.saving.contains(target.callee))
                return std::nullopt;
            begin = at + 4;
        } else if (flow.kind == Flow::next) {
            loaded = loaded || (word & 0xffc0001f) == kLoad;
        } else {
            const bool out =
                flow.kind == Flow::leave ||
                (flow.kind == Flow::jump && target_of(context, flow.target).callee != ir::kNone);
            return loaded && out ? std::optional{image::Range{begin, at + 4}} : std::nullopt;
        }
    }
    return std::nullopt;
}

// Where functions begin: what the image records, and where a direct call or jump in one of them
// goes that lies in none (a function written in assembly may have no record). A stub of the
// procedure linkage table is none.
std::vector<image::Function> functions_of(const image::Image& image) {
    std::vector<image::Function> out = image.functions;
    const auto word_at = [&](std::uint64_t address) {
        std::uint32_t word = 0;
        if (address + 4 <= image.memory.size())
            std::memcpy(&word, image.memory.data() + address, 4);
        return word;
    };
    const auto recorded = [&](std::uint64_t address) {
        const auto after =
            std::ranges::upper_bound(image.functions, address, {}, &image::Function::address);
        if (after == image.functions.begin())
            return false;
        const auto& before = *std::prev(after);
        return before.address == address || (before.size && address < before.address + before.size);
    };
    std::set<std::uint64_t> added;
    for (const auto& function : image.functions) {
        for (auto at = function.address; at < function.address + function.size; at += 4) {
            const auto flow = flow_of(word_at(at), at);
            if (flow.kind != Flow::call && flow.kind != Flow::jump)
                continue;
            if (!image.in_code(flow.target) || recorded(flow.target) ||
                added.contains(flow.target) || !is_code(image, function.address, at) ||
                !is_code(image, flow.target, flow.target))
                continue;
            auto stub = flow.target;
            if (word_at(stub) == 0xd503245f)
                stub += 4;  // BTI c
            if ((word_at(stub) & 0x9f00001f) == 0x90000010 &&
                (word_at(stub + 4) & 0xffc003ff) == 0xf9400211)
                continue;
            added.insert(flow.target);
        }
    }
    for (const auto address : added) {
        image::Function made{.address = address, .size = 0, .name = {}};
        if (const auto found = image.names.find(address); found != image.names.end())
            made.name = found->second;
        out.push_back(std::move(made));
    }
    std::ranges::sort(out, {}, &image::Function::address);
    return out;
}

// Whether a copy of the program may be begun while an activation of each function is there: it
// calls what begins one, it calls or goes through a register, or it calls or goes to one that does.
std::vector<bool> leading(const Context& context, std::span<const image::Function> functions,
                          std::span<const std::uint64_t> limits) {
    std::vector<bool> leads(functions.size(), false);
    std::vector<std::vector<std::uint32_t>> callers(functions.size());
    std::vector<std::uint32_t> work;
    const auto mark = [&](std::uint32_t f) {
        if (!leads[f])
            leads[f] = true, work.push_back(f);
    };
    for (std::uint32_t f = 0; f < functions.size(); ++f) {
        for (auto at = functions[f].address; at + 4 <= limits[f]; at += 4) {
            const auto word = context.word_at(at);
            if (word == kSystemCall)
                for (const auto& each : context.image.systems)
                    if (const auto called = context.function_at.find(each.call);
                        each.call && each.image.holds(at) && called != context.function_at.end())
                        callers[called->second].push_back(f);
            const auto flow = flow_of(word, at);
            const bool away = flow.kind == Flow::jump &&
                              (flow.target < functions[f].address || flow.target >= limits[f]);
            if (flow.kind == Flow::call_register || flow.kind == Flow::jump_register)
                mark(f);
            if (flow.kind != Flow::call && !away)
                continue;
            const auto target = target_of(context, flow.target);
            if (target.callee == ir::kNone)
                continue;
            if (!target.imported && target.callee < functions.size())
                callers[target.callee].push_back(f);
            else if (target.callee == context.starts_copy || context.is_bound(target.callee))
                mark(f);
        }
    }
    while (!work.empty()) {
        const auto f = work.back();
        work.pop_back();
        for (const auto caller : callers[f])
            mark(caller);
    }
    return leads;
}

}  // namespace

// What is worked out once of the whole image, and does not change while its functions are read.
struct Lifting::State {
    const image::Image& image;
    std::vector<image::Function> functions;  // of the image, each with its name
    std::vector<std::uint64_t> limits;       // where each of them ends at the latest
    Context context;
    Convention convention;                                  // what of it they keep
    std::vector<std::uint64_t> pointed;                     // `Context::pointed`
    std::vector<std::uint64_t> referred;                    // `Context::referred`
    std::unordered_map<std::uint32_t, std::uint64_t> used;  // `Context::used`
    std::vector<std::uint32_t> clobbered;                   // `Context::clobbered`
    // Of each function, the reading of its jumps through registers: made where it is first lifted,
    // by the one thread that lifts it, and used again where it is lifted again.
    mutable std::vector<std::optional<Jumps>> jumps;
    std::vector<std::uint32_t> function_imports;
    std::vector<std::uint32_t> bound;     // the imports that are names of another image
    std::vector<std::uint64_t> bound_at;  // and the word of each that its thunk goes by
    std::vector<const image::Export*> exports;
    std::vector<std::uint64_t> import_address;  // by the image's number of the import
    std::uint64_t memory_end{0};                // of the image and its imported data, from the base
    ir::Module declared;
    std::vector<std::string> import_names;  // of the thunks, and of the wrappers below
    std::uint64_t code_bytes{0};
    std::optional<std::uint32_t> copy;  // the import that begins a copy, where copies are made
};

std::expected<Lifting, Gap> Lifting::of(const image::Image& image, const Options& options) {
    const auto refuse = [](std::string rule, std::uint64_t address, std::string what) {
        return std::unexpected(Gap{{}, address, std::move(rule), std::move(what)});
    };
    if (options.base == 0 || options.base % 65536)
        return refuse("", 0, "the base is not a multiple of 65536 above 0");

    auto state = std::shared_ptr<State>(new State{.image = image,
                                                  .functions = functions_of(image),
                                                  .limits = {},
                                                  .context = {.image = image,
                                                              .base = options.base,
                                                              .placed = options.placed,
                                                              .binds = options.binds,
                                                              .written = options.written,
                                                              .function_at = {},
                                                              .pointer_at = {},
                                                              .callee_of_import = {},
                                                              .first_import = 0,
                                                              .internal = internal_signature(),
                                                              .external = external_signature(),
                                                              .signature_index = 0},
                                                  .function_imports = {},
                                                  .bound = {},
                                                  .bound_at = {},
                                                  .exports = {},
                                                  .import_address = {},
                                                  .declared = {},
                                                  .import_names = {}});
    auto& context = state->context;
    auto& functions = state->functions;
    const auto count = static_cast<std::uint32_t>(functions.size());
    state->jumps.resize(count);

    // Which imports are functions, and the functions of the module: the image's, a thunk of each
    // import, the exports.
    for (std::uint32_t i = 0; i < image.imports.size(); ++i)
        if (!image.imports[i].object)
            (options.binds && of_another(image.imports[i].name, options.placed && options.copies)
                 ? state->bound
                 : state->function_imports)
                .push_back(i);
    // Those nobody is asked for come last, and are no imports of the module.
    const auto unasked =
        std::ranges::stable_partition(state->function_imports, [&](std::uint32_t i) {
            return !never_asked(image, options.binds, image.imports[i].name);
        });
    const auto asked =
        static_cast<std::uint32_t>(unasked.begin() - state->function_imports.begin());
    std::set<std::string_view> exported;
    for (const auto& each : image.exports)
        if (image.function_at(each.address) && exported.insert(each.name).second)
            state->exports.push_back(&each);
    const auto thunks = static_cast<std::uint32_t>(state->function_imports.size()),
               bound = static_cast<std::uint32_t>(state->bound.size());
    for (std::uint32_t k = 0; k < thunks; ++k)
        if (options.copies && image.imports[state->function_imports[k]].name == "kal_space_start")
            state->copy = k;
    context.first_bound = count + thunks, context.bound = bound;
    context.first_import =
        count + thunks + bound + static_cast<std::uint32_t>(state->exports.size());
    if (state->copy || (options.placed && options.copies)) {
        context.copies = true;
        context.next = context.first_import++;  // and the function that makes activations anew
    }
    if (state->copy)
        context.starts_copy = count + *state->copy;

    for (std::uint32_t i = 0; i < count; ++i)
        context.function_at[functions[i].address] = i;
    for (const auto& each : image.pointers)
        context.pointer_at[each.at] = &each;
    for (std::uint32_t i = 0; i < image.systems.size(); ++i)
        if (image.systems[i].find) {
            const auto found = context.function_at.find(image.systems[i].find);
            if (found == context.function_at.end())
                return refuse("T-8", image.systems[i].find,
                              "the function that finds a thread's variables is not recorded");
            context.area_found_by[found->second] = i;
        }
    for (const auto& each : image.systems)
        if (each.told && !context.pointer_at.contains(each.told))
            return refuse("T-8", each.told, "the word that names a function holds no address");
    context.hears = std::ranges::any_of(image.systems, &image::System::told);
    if (image.systems.size() > ir::word::most - ir::word::areas)
        return refuse("T-8", 0, "more libraries have variables of threads than can be told apart");
    context.callee_of_import.assign(image.imports.size(), ir::kNone);
    for (std::uint32_t k = 0; k < thunks; ++k) {
        const auto& imported = image.imports[state->function_imports[k]];
        const bool own = answered_here(image, options.binds, imported.name);
        context.callee_of_import[state->function_imports[k]] =
            own ? count + k : context.first_import + k;
        if (!own && k < asked && imported.name == "kal_time_monotonic")
            context.clock = context.first_import + k;
    }
    for (std::uint32_t k = 0; k < bound; ++k) {
        context.callee_of_import[state->bound[k]] = context.first_bound + k;
        if (is_setjmp(image.imports[state->bound[k]].name))
            context.saving.insert(context.first_bound + k);
    }

    // The memory: the image, then a word of 16 zeros for each datum it imports; of a library, whose
    // data another image has, a word for the address of each function of others.
    const auto span = (image.memory.size() + 15) / 16 * 16;
    std::vector<std::uint64_t> data_import_at(image.imports.size(), 0);
    std::uint64_t end = span;
    for (std::uint32_t i = 0; i < image.imports.size(); ++i)
        if (image.imports[i].object && !options.binds)
            data_import_at[i] = options.base + end, end += 16;
    for (std::uint32_t k = 0; k < bound; ++k)
        state->bound_at.push_back(end), end += 8;
    state->memory_end = end;

    // Imports are named by addresses below the base, where the memory holds nothing.
    if (thunks * 4 >= options.base)
        return refuse("", 0, "more imports than the addresses below the base can name");
    auto& import_address = state->import_address;
    import_address.assign(image.imports.size(), 0);
    for (std::uint32_t k = 0; k < thunks; ++k)
        import_address[state->function_imports[k]] = options.base - 4ull * (thunks - k);
    for (std::uint32_t i = 0; i < image.imports.size(); ++i)
        if (image.imports[i].object)
            import_address[i] = data_import_at[i];

    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& function = functions[i];
        auto limit = function.address;
        for (const auto& range : image.code)
            if (range.holds(function.address))
                limit = range.end;
        if (i + 1 < count)
            limit = std::min(limit, functions[i + 1].address);
        if (function.size)
            limit = std::min(limit, function.address + function.size);
        if (function.address % 4)
            return refuse("T-1", function.address,
                          "a function begins at an address that is no multiple of 4");
        // Of whole instructions: a damaged image may give a function any end.
        state->limits.push_back(
            function.address + (limit > function.address ? (limit - function.address) / 4 * 4 : 0));
    }
    // Frames are walked where exceptions pass through them, or an unwinder is there to walk them.
    // Through a library's, those of other images pass.
    context.frames =
        options.binds || std::ranges::any_of(functions, [](const image::Function& each) {
            return !each.pads.empty();
        });
    for (std::uint32_t i = 0; i < count && !options.written; ++i)
        if (const auto saves = saves_registers(image, functions[i], state->limits[i]);
            saves.registers) {
            context.saving.insert(i);
            context.frames = context.frames || saves.all;
        }
    std::vector<std::uint32_t> handing_on;
    for (std::uint32_t i = 0; i < count; ++i)
        if (!context.saving.contains(i) && !options.written)
            if (const auto rest = behind_saving(context, functions[i], state->limits[i]))
                handing_on.push_back(i), context.behind.push_back(*rest);
    context.saving.insert_range(handing_on);
    if (context.copies)
        context.leads = options.written ? std::vector<bool>(count, true)
                                        : leading(context, functions, state->limits);

    // The declarations: every function's name, address and signature.
    auto& declared = state->declared;
    declared.signatures.push_back(context.internal);
    std::unordered_set<std::string> taken;
    const auto declare = [&](std::string name, std::uint64_t address,
                             const ir::Signature& signature) {
        ir::Function made;
        made.name = std::move(name), made.address = address, made.signature = signature;
        declared.functions.push_back(std::move(made));
    };
    for (std::uint32_t i = 0; i < count; ++i) {
        auto& function = functions[i];
        function.name = name_for(function.name.empty() ? std::format("f_{:x}", function.address)
                                                       : function.name,
                                 taken);
        if (!options.written)
            state->code_bytes += state->limits[i] - function.address;
        declare(function.name, options.base + function.address, context.internal);
        declared.callable[options.base + function.address] = i;
    }
    context.ends = ending_imports(context);
    context.returns = options.written ? std::vector<bool>(count, true)
                                      : may_return(context, functions, state->limits);
    for (const auto& each : image.pointers) {
        if (each.absolute || each.import_index != image::kNone)
            continue;
        if (std::ranges::any_of(image.code, [&](const image::Range& range) {
                return each.value >= range.begin && each.value < range.end;
            }))
            state->pointed.push_back(each.value);
    }
    std::ranges::sort(state->pointed);
    context.pointed = state->pointed;
    for (const auto& range : image.code)
        for (auto at = (range.begin + 3) / 4 * 4; at + 8 <= range.end && !options.written;
             at += 4) {
            const auto page = context.word_at(at), add = context.word_at(at + 4);
            const auto reg = page & 0x1f;
            if ((page & 0x9f000000) == 0x90000000 &&
                (add & 0xffc003ff) == (0x91000000 | reg << 5 | reg))
                state->referred.push_back(page_of(page, at) + (add >> 10 & 0xfff));
        }
    std::ranges::sort(state->referred);
    context.referred = state->referred;
    context.used = &state->used;
    context.clobbered = &state->clobbered;
    Pool alone{1};
    state->convention =
        options.written
            ? Convention{.effects = std::vector<Effects>(count),
                         .untold = std::vector<bool>(count, false),
                         .straight = {},
                         .put_in = {},
                         .refused = {},
                         .handed = {}}
            : convention_of(context, functions, state->limits, options.pool ? *options.pool : alone,
                            state->used, state->clobbered, options.found);
    context.convention = &state->convention;
    for (std::uint32_t k = 0; k < thunks; ++k) {
        const auto& imported = image.imports[state->function_imports[k]];
        state->import_names.push_back(name_for("import." + imported.name, taken));
        declare(state->import_names.back(), 0, context.internal);
        declared.callable[import_address[state->function_imports[k]]] = count + k;
        if (k < asked)
            declared.imports.push_back({imported.name, context.external});
    }
    for (const auto at : state->bound) {
        state->import_names.push_back(name_for("bound." + image.imports[at].name, taken));
        declare(state->import_names.back(), 0, context.internal);
    }
    for (const auto* each : state->exports) {
        const auto index = static_cast<std::uint32_t>(declared.functions.size());
        state->import_names.push_back(name_for("export." + each->name, taken));
        declare(state->import_names.back(), 0, context.external);
        declared.exports.push_back({each->name, index});
    }
    if (context.copies) {
        state->import_names.push_back(name_for("okbc.next", taken));
        declare(state->import_names.back(), 0, {{Type::i64}, {Type::i64, Type::i64}});
    }

    Lifting out;
    out.state_ = std::move(state);
    return out;
}

const ir::Module& Lifting::declared() const {
    return state_->declared;
}
std::uint32_t Lifting::functions() const {
    return static_cast<std::uint32_t>(state_->functions.size());
}
std::uint32_t Lifting::untold() const {
    return static_cast<std::uint32_t>(std::ranges::count(state_->convention.untold, true));
}
std::uint64_t Lifting::base() const {
    return state_->context.base;
}
std::optional<Copying> Lifting::copying() const {
    if (!state_->copy)
        return std::nullopt;
    return Copying{*state_->copy, state_->import_address[state_->function_imports[*state_->copy]]};
}
std::uint64_t Lifting::entry() const {
    return state_->image.entry ? state_->context.base + state_->image.entry : 0;
}
std::uint64_t Lifting::code_bytes() const {
    return state_->code_bytes;
}
std::uint64_t Lifting::free() const {
    return state_->context.base + (state_->memory_end + 15) / 16 * 16;
}

Read Lifting::function(std::uint32_t at, std::uint64_t free) const {
    const auto& context = state_->context;
    const auto count = functions();
    const auto thunks = static_cast<std::uint32_t>(state_->function_imports.size()),
               bound = static_cast<std::uint32_t>(state_->bound.size());
    Read out;
    if (context.copies && at == context.next) {
        out.function = next_anew(state_->declared.functions[at].name);
        return out;
    }
    if (context.is_bound(at)) {
        out.function = calls_bound(state_->declared.functions[at].name, context,
                                   state_->bound_at[at - context.first_bound]);
        return out;
    }
    if (at >= count + thunks + bound) {  // what a runner calls by name
        const auto k = at - count - thunks - bound;
        out.function = wrapper(state_->declared.functions[at].name,
                               context.function_at.at(state_->exports[k]->address));
        return out;
    }
    if (at >= count) {
        const auto k = at - count;
        const auto& imported = state_->image.imports[state_->function_imports[k]];
        const bool own = answered_here(state_->image, context.binds, imported.name);
        out.function =
            state_->copy == k
                ? begins_copy(state_->declared.functions[at].name,
                              state_->import_address[state_->function_imports[k]], context.hears)
                : thunk(state_->declared.functions[at].name, imported.name,
                        context.first_import + k, own);
        return out;
    }
    const auto& named = state_->functions[at];
    const auto limit = state_->limits[at];
    auto* jumps = &state_->jumps[at];
    auto first = Lifter{context, named, limit, 0, free, 0, jumps};
    auto made = first.lift();
    auto* said = &first;
    std::optional<Lifter> second;
    // Again, knowing which vector registers a call must carry, and which of those it keeps must be
    // in their words.
    if (first.written_vectors() || (context.copies && first.written_kept())) {
        second.emplace(context, named, limit, first.written_vectors(), free, first.written_kept(),
                       jumps);
        made = second->lift();
        said = &*second;
    }
    said->reached(out.instructions);
    out.kept = said->kept_in_memory();
    for (const auto& [address, problem] : said->problems()) {
        auto what = problem;
        std::string rule;
        const bool extension = what.starts_with("X: ");
        if (extension)
            what = what.substr(3);
        else if (what.size() > 5 && what.starts_with("T-"))
            rule = what.substr(0, 3), what = what.substr(5);
        out.gaps.push_back({named.name, address, rule, what, extension});
    }
    out.function = std::move(made);
    return out;
}

Memory Lifting::memory(std::span<const image::Range> instructions, std::vector<ir::Data> kept,
                       std::uint64_t free) const {
    const auto& image = state_->image;
    const auto base = state_->context.base;
    Memory out;
    const bool placed = state_->context.placed, binds = state_->context.binds;
    std::map<std::uint32_t, Weak> weak;
    std::map<std::uint32_t, Bound> bound;
    for (std::size_t k = 0; k < state_->bound.size(); ++k)
        bound[state_->bound[k]].words.push_back(base + state_->bound_at[k]);
    out.end = free;
    out.data = std::move(kept);
    if (state_->context.written)  // the program wrote it there
        return out;
    // The memory with every address in it.
    auto memory = image.memory;
    memory.resize(state_->memory_end, std::byte{0});
    for (const auto& each : image.pointers) {
        std::uint64_t value = each.value;
        const bool others = binds && each.import_index != image::kNone &&
                            !state_->import_address[each.import_index];
        if (others)
            bound[each.import_index].words.push_back(base + each.at);
        else if (placed && !(each.import_index == image::kNone && each.absolute))
            out.moved.push_back(base + each.at);
        if (each.import_index != image::kNone) {
            value += state_->import_address[each.import_index];
            if (!others && image.imports[each.import_index].weak) {
                auto& entry = weak[each.import_index];
                entry.name = image.imports[each.import_index].name;
                entry.words.push_back(base + each.at);
            }
        } else if (!each.absolute) {
            value += base;
        }
        std::memcpy(memory.data() + each.at, &value, 8);
    }
    for (auto& [index, each] : weak)
        out.weak.push_back(std::move(each));
    for (auto& [index, each] : bound)
        out.bound.push_back(
            {.name = image.imports[index].name,
             .weak = image.imports[index].weak,
             .version = image.imports[index].version,
             .own = image.imports[index].own.transform([&](auto at) { return base + at; }),
             .words = std::move(each.words)});
    // Nothing runs the instructions here, and nothing of them is read: their bytes are 0. What else
    // lies in the code, such as a table an instruction takes the address of, is kept.
    for (const auto& each : instructions)
        if (each.end <= memory.size())
            std::fill(memory.begin() + static_cast<std::ptrdiff_t>(each.begin),
                      memory.begin() + static_cast<std::ptrdiff_t>(each.end), std::byte{0});
    // Runs of bytes that are not zero; a run of 64 zeros or more is left to the memory, which
    // begins so.
    for (std::size_t at = 0; at < memory.size();) {
        while (at < memory.size() && memory[at] == std::byte{0})
            ++at;
        if (at == memory.size())
            break;
        std::size_t stop = at, zeros = 0;
        for (auto i = at; i < memory.size() && zeros < 64; ++i) {
            if (memory[i] == std::byte{0})
                ++zeros;
            else
                zeros = 0, stop = i + 1;
        }
        out.data.push_back(
            {base + at,
             std::vector<std::byte>(memory.begin() + static_cast<std::ptrdiff_t>(at),
                                    memory.begin() + static_cast<std::ptrdiff_t>(stop))});
        at = stop;
    }
    return out;
}

std::expected<Lifted, Gap> lift(const image::Image& image, const Options& options) {
    const auto lifting = Lifting::of(image, options);
    if (!lifting)
        return std::unexpected(lifting.error());
    Lifted out;
    out.base = lifting->base();
    out.entry = lifting->entry();
    out.code_bytes = lifting->code_bytes();
    out.functions = lifting->functions();
    out.untold = lifting->untold();
    out.copying = lifting->copying();
    out.program = lifting->declared();
    std::vector<image::Range> instructions;
    std::vector<ir::Data> kept;
    auto free = lifting->free();
    for (std::uint32_t i = 0; i < out.program.functions.size(); ++i) {
        auto read = lifting->function(i, free);
        if (!read.kept.empty()) {
            kept.push_back({free, read.kept});
            free += (read.kept.size() + 7) / 8 * 8;
        }
        instructions.append_range(read.instructions);
        out.gaps.append_range(read.gaps);
        out.program.functions[i] = std::move(read.function);
    }
    auto memory = lifting->memory(instructions, std::move(kept), free);
    out.program.data = std::move(memory.data);
    out.end = memory.end;
    out.weak = std::move(memory.weak);
    out.moved = std::move(memory.moved), out.bound = std::move(memory.bound);
    return out;
}

std::expected<ir::Module, std::string> lift_one(std::uint32_t word, std::uint64_t address) {
    const image::Image nothing;
    ir::Signature every;
    every.takes.assign(32, Type::i64);
    every.takes.push_back(Type::i32);
    every.takes.insert(every.takes.end(), 32, Type::v128);
    every.gives = every.takes;
    const Context context{.image = nothing,
                          .base = 0,
                          .function_at = {},
                          .pointer_at = {},
                          .callee_of_import = {},
                          .first_import = 0,
                          .internal = every,
                          .external = external_signature(),
                          .signature_index = 0};
    const image::Function function{.address = address, .size = 4, .name = "one"};
    Lifter lifter{context, function, address + 4, 0};
    auto made = lifter.single(word);
    if (!made)
        return std::unexpected(made.error());
    ir::Module program;
    program.functions.push_back(std::move(*made));
    return program;
}

}  // namespace okbc::aarch64
