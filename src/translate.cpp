// The whole: read, decode, simplify, write. For WebAssembly one function is held at a time: the
// image's functions are read once to say what the module is narrowed by and what lies in its
// memory, and once more to be written.
module okbc;

import std;
import okbc.parallel;

namespace okbc {

namespace {

Refusal refused(std::string rule, std::uint64_t address, std::string what) {
    return Refusal{{}, address, std::move(rule), std::move(what)};
}
// A fault of okbc's own, at the address of the image it was found at.
Refusal wrong(const ir::Problem& problem, std::uint64_t base) {
    return Refusal{problem.function, problem.address > base ? problem.address - base : 0, "",
                   "okbc itself is wrong: " + problem.what};
}

// What an image is among the images of a process.
struct Part {
    bool library{false};  // it comes to a program that runs, having no beginning of its own
    bool opens{false};    // a program that others come to: it asks the loader for them, needs some
                          // that were not given, or writes code as it runs
    bool binds{false};    // the names of others are bound as it is loaded
};
Part part_of(const image::Image& image, const Request& request) {
    if (request.written)
        return {.library = true, .opens = false, .binds = true};
    const bool needs = !image.needed.empty() && image.libraries.empty();
    const bool asks = std::ranges::any_of(image.imports, [](const image::Import& each) {
        return each.name == "oki_open" || each.name == "oki_open_bytes" ||
               each.name == "kal_exec_publish" || each.name == "kal_exec_publish_part";
    });
    if (!image.entry)
        return {.library = !request.alone, .opens = false, .binds = !request.alone};
    return {.library = false, .opens = needs || asks, .binds = needs};
}

aarch64::Options reading_of(const image::Image& image, const Request& request) {
    const auto part = part_of(image, request);
    return {.base = request.base,
            .placed = part.library,
            .binds = part.binds,
            .copies = request.copies,
            .written = request.written.has_value()};
}

// okir as text: every function at once, since that is what is written.
std::expected<Translation, Refusal> to_okir(const image::Image& image, const Request& request) {
    auto lifted = aarch64::lift(image, reading_of(image, request));
    if (!lifted)
        return std::unexpected(lifted.error());
    if (const auto done = pass::optimise(lifted->program, lifted->functions); !done)
        return std::unexpected(wrong(done.error(), request.base));
    for (auto& function : lifted->program.functions)
        ir::canonical(function);  // the writer of wasm does it for itself
    Translation out;
    out.report = {.gaps = std::move(lifted->gaps),
                  .functions = lifted->functions,
                  .untold = lifted->untold,
                  .code_bytes = lifted->code_bytes,
                  .output_bytes = 0,
                  .base = lifted->base,
                  .end = lifted->end,
                  .entry = lifted->entry};
    const auto text = ir::print(lifted->program);
    out.output.resize(text.size());
    std::ranges::transform(text, out.output.begin(),
                           [](char c) { return static_cast<std::byte>(c); });
    return out;
}

// Says how far a translation is, by how its time goes on a large image: a quarter for the
// conventions, a quarter for the first reading, the rest for the second and the writing.
class Progress {
public:
    explicit Progress(const std::function<void(std::uint32_t)>& told) : told_{told} {}
    void found(std::uint32_t done, std::uint32_t all) {
        reached(kFound * done / all);
    }
    void read(std::uint32_t done, std::uint32_t all) {
        reached(kFound + (kRead - kFound) * done / all);
    }
    void written(std::uint32_t done, std::uint32_t all) {
        reached(kRead + (100 - kRead) * done / all);
    }
private:
    static constexpr std::uint64_t kFound = 25, kRead = 50;

    void reached(std::uint64_t percent) {
        if (!told_ || percent <= last_)
            return;
        last_ = percent;
        told_(static_cast<std::uint32_t>(percent));
    }

    const std::function<void(std::uint32_t)>& told_;
    std::uint64_t last_{0};
};

std::expected<Translation, Refusal> to_wasm(const image::Image& image,
                                            const std::array<std::uint8_t, 32>& digest,
                                            const Request& request) {
    std::uint64_t code = 0;
    for (const auto& range : image.code)
        code += range.end - range.begin;
    Pool pool{threads_for(request.threads, code)};
    Progress progress{request.progress};
    auto options = reading_of(image, request);
    options.pool = &pool;
    options.found = [&](std::uint32_t done, std::uint32_t all) { progress.found(done, all); };
    const auto lifting = aarch64::Lifting::of(image, options);
    if (!lifting)
        return std::unexpected(lifting.error());
    const auto& decoded = lifting->declared();  // as the decoder's functions call one another
    const auto count = static_cast<std::uint32_t>(decoded.functions.size());
    const auto narrowable = lifting->functions();

    // Every function once: what it says of the narrowing, what it keeps in the memory and what of
    // the image it read. Where what it keeps lies is known once those before it are read.
    Translation out;
    std::vector<pass::Summary> summaries(count);
    std::vector<std::uint64_t> kept_at(count);
    std::vector<image::Range> instructions;
    std::vector<ir::Data> kept;
    auto free = lifting->free();
    struct First {
        aarch64::Read read;
        pass::Summary summary;
        std::optional<Refusal> refused;
    };
    std::optional<Refusal> refused;
    pool.in_order(
        count,
        [&](std::uint32_t f) {
            First first{.read = lifting->function(f, lifting->free()),
                        .summary = {},
                        .refused = {}};
            if (const auto done = pass::prepare(first.read.function, decoded, true); !done)
                first.refused = wrong(done.error(), request.base);
            else
                first.summary = pass::summarize(first.read.function, f, narrowable);
            first.read.function = {};
            return first;
        },
        [&](std::uint32_t f, First first) {
            if (first.refused) {
                refused = std::move(first.refused);
                return false;
            }
            kept_at[f] = free;
            if (const auto size = first.read.kept.size()) {
                kept.push_back({free, std::move(first.read.kept)});
                free += (size + 7) / 8 * 8;
            }
            instructions.append_range(first.read.instructions);
            out.report.gaps.append_range(first.read.gaps);
            summaries[f] = std::move(first.summary);
            progress.read(f + 1, count);
            return true;
        });
    if (refused)
        return std::unexpected(std::move(*refused));
    // Of written code, whose extent nothing else says: what was read, each part once.
    std::uint64_t reached = 0;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> parts;
    if (request.written) {
        std::ranges::sort(instructions, {}, &image::Range::begin);
        for (const auto& each : instructions) {
            const auto begin = lifting->base() + each.begin, end = lifting->base() + each.end;
            if (parts.empty() || begin > parts.back().second)
                parts.push_back({begin, end});
            else
                parts.back().second = std::max(parts.back().second, end);
        }
        for (const auto& [begin, end] : parts)
            reached += end - begin;
    }
    const auto narrowed = pass::decide(summaries, decoded, narrowable);
    summaries = {};

    // The module's declarations as they are once narrowed: a function of the uniform signature
    // stands, in the table, for each narrowed one.
    auto declared = decoded;
    for (const auto f : narrowed.narrowed)
        declared.functions[f].signature = pass::signature_of(decoded, narrowed, f);
    std::vector<std::uint32_t> stands(count, ir::kNone);
    for (const auto f : narrowed.narrowed) {
        stands[f] = static_cast<std::uint32_t>(declared.functions.size());
        ir::Function declaration;
        declaration.name = "through." + declared.functions[f].name,
        declaration.address = declared.functions[f].address,
        declaration.signature = decoded.signatures.front();
        declared.functions.push_back(std::move(declaration));
    }
    for (auto& [address, function] : declared.callable)
        if (function < count && stands[function] != ir::kNone)
            function = stands[function];

    auto memory = lifting->memory(instructions, std::move(kept), free);
    instructions = {};
    declared.data = std::move(memory.data);
    out.report.functions = narrowable;
    out.report.untold = lifting->untold();
    out.report.code_bytes = request.written ? reached : lifting->code_bytes();
    out.report.base = lifting->base(), out.report.end = memory.end,
    out.report.entry = lifting->entry();

    const auto part = part_of(image, request);
    wasm::Layout layout{.base = lifting->base(),
                        .end = memory.end,
                        .entry = lifting->entry(),
                        .digest = digest,
                        .weak = {},
                        .libraries = {},
                        .version = std::string(kVersion),
                        .translation = kTranslation,
                        .features = request.features,
                        .names = request.names,
                        .copying = {},
                        .hears = std::ranges::any_of(image.systems, &image::System::told),
                        .areas = static_cast<std::uint32_t>(image.systems.size()),
                        .opens = part.opens,
                        .library = part.library,
                        .copies = request.copies,
                        .written = request.written.has_value(),
                        .read = std::move(parts),
                        .moved = std::move(memory.moved),
                        .bound = {},
                        .soname = image.soname,
                        .needed = {},
                        .defined = {}};
    for (auto& each : memory.bound)
        layout.bound.push_back({std::move(each.name), each.weak, std::move(each.version), each.own,
                                std::move(each.words)});
    for (const auto& name : image.needed)
        if (std::ranges::none_of(image.libraries,
                                 [&](const image::Library& each) { return each.name == name; }))
            layout.needed.push_back(name);
    if (layout.opens || layout.library)
        for (const auto& [name, each] : image.defined)
            layout.defined[name] = {lifting->base() + each.address, each.weak};
    if (const auto copying = lifting->copying()) {
        layout.copying = wasm::Copying{copying->number, copying->address};
        layout.defined["kal_space_start"].address = copying->address;  // the libraries' as well
    }
    for (auto& each : memory.weak)
        layout.weak.push_back({std::move(each.name), std::move(each.words)});
    for (const auto& each : image.libraries)
        layout.libraries.push_back({each.name, lifting->base() + each.at, each.digest});
    const auto kept_declarations = declared;  // what the rewritten functions are held to
    wasm::Writing writing{std::move(declared), std::move(layout)};

    // Every function once more, narrowed and written; then those that stand for the narrowed ones.
    const auto write = [&](ir::Function function) -> std::expected<void, Refusal> {
        if (const auto done = pass::finish(function, kept_declarations); !done)
            return std::unexpected(wrong(done.error(), request.base));
        if (const auto done = writing.function(std::move(function)); !done)
            return std::unexpected(wrong(done.error(), 0));
        return {};
    };
    using Second = std::expected<std::shared_ptr<wasm::Writing::Made>, Refusal>;
    pool.in_order(
        count,
        [&](std::uint32_t f) -> Second {
            auto read = lifting->function(f, kept_at[f]);
            if (const auto done = pass::prepare(read.function, decoded, true); !done)
                return std::unexpected(wrong(done.error(), request.base));
            pass::apply(read.function, f, narrowed, count);
            if (const auto done = pass::finish(read.function, kept_declarations); !done)
                return std::unexpected(wrong(done.error(), request.base));
            auto made = writing.make(f, std::move(read.function));
            if (!made)
                return std::unexpected(wrong(made.error(), 0));
            return std::move(*made);
        },
        [&](std::uint32_t f, Second made) {
            if (!made) {
                refused = std::move(made.error());
                return false;
            }
            if (const auto done = writing.take(std::move(*made)); !done)
                refused = wrong(done.error(), 0);
            progress.written(f + 1, count);
            return !refused;
        });
    if (refused)
        return std::unexpected(std::move(*refused));
    for (const auto f : narrowed.narrowed)
        if (const auto done = write(pass::through(kept_declarations.functions[f], f,
                                                  decoded.signatures.front(), narrowed));
            !done)
            return std::unexpected(done.error());
    auto written = writing.finish();
    if (!written)
        return std::unexpected(wrong(written.error(), 0));
    out.output = std::move(*written);
    return out;
}

}  // namespace

std::expected<Translation, Refusal> translate(const Request& asked) {
    auto request = asked;
    if (request.written) {
        const auto read =
            aarch64::written(request.image, request.written->at, request.written->entry);
        if (!read)
            return std::unexpected(read.error());
        request.base = request.written->at / 65536 * 65536;
        auto out = request.target == Target::okir ? to_okir(*read, request)
                                                  : to_wasm(*read, read->digest, request);
        if (out)
            out->report.output_bytes = out->output.size();
        return out;
    }
    auto read = image::read(request.image);
    if (!read)
        return std::unexpected(refused(read.error().rule, read.error().address, read.error().what));
    if (!request.needed.empty()) {  // without them, the runner binds what the image imports
        std::vector<image::Image> libraries;
        for (const auto& each : request.needed) {
            auto library = image::read(each.bytes);
            if (!library)
                return std::unexpected(
                    refused(library.error().rule, library.error().address,
                            std::format("{}: {}", each.name, library.error().what)));
            if (library->only_at)
                return std::unexpected(
                    refused("", 0,
                            std::format("{} holds at one address, and no library can", each.name)));
            if (library->soname.empty())
                library->soname = each.name;
            libraries.push_back(std::move(*library));
        }
        auto merged = image::merge(std::move(*read), std::move(libraries));
        if (!merged)
            return std::unexpected(
                refused(merged.error().rule, merged.error().address, merged.error().what));
        read = std::move(*merged);
    }
    if (read->only_at) {
        constexpr std::uint64_t kMostAddress = std::uint64_t{1} << 31;
        if (read->memory.size() > kMostAddress - std::min(read->only_at, kMostAddress))
            return std::unexpected(
                refused("", 0,
                        "at the one address it holds at, it and what it needs lie beyond 2 GiB"));
        request.base = read->only_at;
    }
    if (part_of(*read, request).library)
        image::give_way(*read);
    // A library that comes may begin a copy of the program, and the program makes it.
    if (part_of(*read, request).opens && request.copies &&
        std::ranges::none_of(read->imports, [](const image::Import& each) {
            return each.name == "kal_space_start";
        }))
        read->imports.push_back({.name = "kal_space_start", .weak = true, .object = false});
    auto out = request.target == Target::okir ? to_okir(*read, request)
                                              : to_wasm(*read, read->digest, request);
    if (out)
        out->report.output_bytes = out->output.size();
    return out;
}

std::string key(std::span<const std::byte> image, std::span<const Needed> needed) {
    auto digest = image::digest_of(image);
    if (!needed.empty()) {
        std::vector<std::uint8_t> all{digest.begin(), digest.end()};
        for (const auto& each : needed)
            all.append_range(image::digest_of(each.bytes));
        digest = image::digest_of(std::as_bytes(std::span(all)));
    }
    std::string out;
    for (const auto byte : digest)
        out += std::format("{:02x}", byte);
    return std::format("{}-wasm32-{}", out, kTranslation);
}

}  // namespace okbc
