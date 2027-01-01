// The front end: a program of Linux linked with musl is made into an image that the format's checks
// take, and the image, translated and run by Node, goes from the loader's way of starting it
// through okrt_main to the program's main and out by exit. The C library's names are given by the
// runner of the test.
import std;
import mcpplibs.mtest;
import mcpplibs.mtest.e2e;
import openkal.ld;
import okbc;

using namespace mcpplibs::mtest;

namespace {

std::string node_program() {
    if (const char* named = std::getenv("OKBC_NODE"))
        return named;
    return "node";
}
bool has_node() {
    const auto ran = e2e::run({.argv = {node_program(), "--version"}});
    return ran.started && ran.status == 0;
}
const capability node{"node", {.test = has_node}};
const capability clang_compiler{"clang", {.program = {"clang"}}};
const capability lld{"ld.lld", {.program = {"ld.lld"}}};
const capability aarch64_machine{"a processor of aarch64", {.test = [] {
                                     const auto ran = e2e::run({.argv = {"uname", "-sm"}});
                                     return ran.status == 0 && (ran.out.contains("aarch64") ||
                                                                ran.out.contains("arm64"));
                                 }}};
const capability okrun{"okrun", {.program = {"okrun"}}};

// The runner: the two names of openkal the test's C library is written on.
constexpr std::string_view kDriver = R"(
import { readFileSync } from "node:fs";
const compiled = new WebAssembly.Module(readFileSync(process.argv[2]));
const said = JSON.parse(new TextDecoder().decode(WebAssembly.Module.customSections(compiled, "okbc")[0]));
const pages = Math.ceil(said.end / 65536) + 32;
const memory = new WebAssembly.Memory({ initial: pages, maximum: 65536, shared: true });
const main = (is) => new WebAssembly.Global({ value: "i32", mutable: true }, is);
const okbc = { memory, main: main(1), started: new WebAssembly.Global({ value: "i32" }, 0), room: new WebAssembly.Global({ value: "i32", mutable: true }, 0x7fffffff),
    deeper: () => { throw new Error("no room"); } };
const kal = {
    kal_stdout: () => 1n,
    kal_stream_write: (handle, at, length) => {
        const bytes = Buffer.from(new Uint8Array(memory.buffer, Number(at), Number(length)).slice());
        // A program that says so is asked for something from now on.
        if (bytes.toString() === "ask\n") Atomics.store(new Int32Array(memory.buffer), said.asked / 4, 1);
        else process.stdout.write(bytes);
        return length;
    },
    kal_exit: (status) => { process.stdout.write("exit " + Number(BigInt.asIntN(32, status)) + "\n"); process.exit(0); },
};
const stack = BigInt(pages * 65536 - 16);
// What is given is not zeros, and what is given back is said.
let free = Math.ceil(said.end / 4096) * 4096, time = 0n;
Object.assign(kal, {
    kal_alloc: (size, align) => {
        const at = Math.ceil(free / Number(align)) * Number(align);
        free = at + Number(size);
        new Uint8Array(memory.buffer).fill(0xaa, at, free);
        return BigInt(at);
    },
    kal_free: (at, size, align) => { process.stdout.write(`freed ${size}\n`); return 0n; },
    kal_time_monotonic: () => (time += 100n),
});
// A second task: an instance over the same memory, run to its end where it is started. A copy of the
// program: one over the memory as it is, which is put back when the copy has ended.
const ended = Symbol("ended");
const runs = (what) => { try { what(); } catch (error) { if (error !== ended) throw error; } };
let current = 1n, copying = false;
const exits = kal.kal_exit;
Object.assign(kal, {
    kal_exit: (status) => { if (copying) throw ended; exits(status); },
    kal_space_start: (entry, argument, top, out) => {
        const left = new Uint8Array(memory.buffer).slice();
        const other = new WebAssembly.Instance(compiled, { kal, okbc: { ...okbc, main: main(1), started: new WebAssembly.Global({ value: "i32" }, 1),
            room: new WebAssembly.Global({ value: "i32", mutable: true }, 0x7fffffff) } }).exports;
        copying = true;
        runs(() => other["okbc.enter"](entry, argument, 0n, top, exports["okbc.thread"].value));
        copying = false;
        new Uint8Array(memory.buffer).set(left);
        return 0n;
    },
    kal_task_current: () => current,
    kal_task_start: (entry, argument, out) => {
        const other = new WebAssembly.Instance(compiled, { kal, okbc: { ...okbc, main: main(0), started: new WebAssembly.Global({ value: "i32" }, 1),
            room: new WebAssembly.Global({ value: "i32", mutable: true }, 0x7fffffff) } }).exports;
        current = 2n;
        other["okbc.enter"](entry, argument, 0n, stack - 1048576n, 0x5000n);
        current = 1n;
        new DataView(memory.buffer).setBigUint64(Number(out), 2n, true);
        return 0n;
    },
    kal_task_join: () => 0n,
});
const { exports } = new WebAssembly.Instance(compiled, { okbc, kal });
// The image's header says where the program headers lie from its base, and a loaded one holds them.
{
    const all = new DataView(memory.buffer), base = exports["okbc.base"].value;
    const word = (at) => Number(all.getBigUint64(base + at, true)), at = word(32);
    const held = Array.from({ length: all.getUint16(base + 56, true) }, (_, k) => at + 56 * k)
        .some((each) => all.getUint32(base + each, true) === 1 && at >= word(each + 16) && at < word(each + 16) + word(each + 32));
    if (!held) throw new Error("the program headers are not where the image says");
}
// As a loader: the initialisers the dynamic section names, then the entry.
const view = new DataView(memory.buffer), base = BigInt(exports["okbc.base"].value);
const at32 = (offset) => view.getBigUint64(Number(base + offset), true);
const headers = at32(32n), count = view.getUint16(Number(base) + 56, true);    // the program headers where the header says
let dynamic = 0n;
for (let i = 0; i < count; ++i) {
    const header = headers + BigInt(56 * i);
    if (view.getUint32(Number(base + header), true) === 2) dynamic = at32(header + 16n);
}
const tags = new Map();
for (let at = dynamic; at32(at) !== 0n; at += 16n) tags.set(at32(at), at32(at + 8n));
if (tags.has(25n)) for (let i = 0n; i < tags.get(27n); i += 8n) exports["okbc.enter"](view.getBigUint64(Number(base + tags.get(25n) + i), true), 0n, 0n, stack, 0n);
exports["okbc.enter"](exports["okbc.entry"].value, 0n, 0n, stack, 0n);
)";

// A program of Linux and the C library it is to run over, built in `there`, and the image the front
// end makes of them.
struct Made {
    std::vector<std::byte> program, library;
    okbc::front::Image image;
};
// clang for the programs of Linux of the test, run in `there`.
auto compiled_in(const std::filesystem::path& there, std::string_view hash,
                 std::vector<std::string> rest) {
    std::vector<std::string> argv{"clang",
                                  "--no-default-config",
                                  "--target=aarch64-linux-musl",
                                  "-ffreestanding",
                                  "-ffixed-x18",
                                  "-fuse-ld=lld",
                                  "-nostdlib",
                                  "-O2",
                                  "-fno-builtin",
                                  "-Wl,-z,max-page-size=65536",
                                  std::format("-Wl,--hash-style={}", hash)};
    argv.append_range(rest);
    return e2e::run({.argv = argv, .cwd = there, .timeout = std::chrono::minutes{2}});
}
std::string source(std::string_view name) {
    const auto data =
        std::filesystem::path{std::source_location::current().file_name()}.parent_path() / "data";
    return (data / "front" / name).string();
}
std::vector<std::byte> bytes_of(const std::filesystem::path& file) {
    std::ifstream in{file, std::ios::binary};
    const std::vector<char> bytes{std::istreambuf_iterator<char>{in}, {}};
    const auto view = std::as_bytes(std::span(bytes));
    return {view.begin(), view.end()};
}

// The name the program needs the C library by, and the hash table its linker writes.
struct Linux {
    std::string_view library{"libc.musl-aarch64.so.1"};
    std::string_view hash{"gnu"};
};
std::expected<okbc::front::Image, std::string> image_of(const std::vector<std::byte>& program,
                                                        const std::vector<std::byte>& library) {
    auto image =
        okbc::front::make({.program = program, .needed = {library}, .names = {"libokrt.okso"}});
    if (!image)
        return std::unexpected("the front end: " + image.error().what);
    return std::move(*image);
}
std::expected<Made, std::string> make_in(const std::filesystem::path& there, const Linux& as = {}) {
    const auto build = [&](std::vector<std::string> rest) {
        return compiled_in(there, as.hash, std::move(rest));
    };
    // The library carries the note of an ok image, so that okrun loads it.
    for (const auto& [from, to, name] :
         {std::tuple{"libc.c", "libc.so", as.library},
          std::tuple{"okrt.c", "libokrt.okso", std::string_view{"libokrt.okso"}}}) {
        std::vector<std::string> argv{"-fPIC",
                                      "-shared",
                                      "-funwind-tables",
                                      "-Wl,--eh-frame-hdr",
                                      std::format("-Wl,-soname,{}", name),
                                      "-o",
                                      to,
                                      source(from)};
        if (std::string_view{from} == "okrt.c")
            argv.push_back(source("../program/note.s"));
        if (const auto made = build(std::move(argv)); made.status != 0)
            return std::unexpected(std::format("{}: {}", to, made.err));
    }
    // One file with its frames recorded and the others without, as a program may be.
    if (const auto made =
            build({"-fPIE", "-funwind-tables", "-c", "-o", "labels.o", source("labels.c")});
        made.status != 0)
        return std::unexpected("labels: " + made.err);
    if (const auto made =
            build({"-fPIE", "-pie", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
                   "-Wl,--eh-frame-hdr", "-Wl,--dynamic-linker=/lib/ld-musl-aarch64.so.1", "-o",
                   "program", source("program.c"), source("start.c"), "labels.o", "libc.so"});
        made.status != 0)
        return std::unexpected("program: " + made.err);
    Made out{bytes_of(there / "program"), bytes_of(there / "libokrt.okso"), {}};
    auto image = image_of(out.program, out.library);
    if (!image)
        return std::unexpected(image.error());
    out.image = std::move(*image);
    return out;
}

// The program's GNU hash table, holding no name, made to begin at 1, as GNU ld writes it for a
// program that exports nothing. Whether it was such a table, begun elsewhere.
bool begin_at_one(std::vector<std::byte>& program) {
    const auto get = [&](std::uint64_t at, int count) {
        std::uint64_t out = 0;
        for (int i = count - 1; i >= 0; --i)
            out = out << 8 |
                  std::to_integer<std::uint8_t>(program.at(at + static_cast<std::uint64_t>(i)));
        return out;
    };
    std::uint64_t dynamic = 0, table = 0;
    const auto headers = get(32, 8), count = get(56, 2);
    for (std::uint64_t i = 0; i < count; ++i)
        if (const auto at = headers + 56 * i; get(at, 4) == 2)
            dynamic = get(at + 8, 8);
    for (auto at = dynamic; dynamic && get(at, 8) != 0; at += 16)
        if (get(at, 8) == 0x6ffffef5)  // DT_GNU_HASH: an address, here of the first segment
            table = get(at + 8, 8);
    if (!table || get(table + 4, 4) <= 1)
        return false;
    const auto buckets = table + 16 + get(table + 8, 4) * 8;
    for (std::uint64_t i = 0; i < get(table, 4); ++i)
        if (get(buckets + 4 * i, 4) != 0)
            return false;
    program.at(table + 4) = std::byte{1};
    for (std::uint64_t i = 1; i < 4; ++i)
        program.at(table + 4 + i) = std::byte{0};
    return true;
}

// What the format asks of an image, held against what the C library of the test exports.
std::string refused_of(const std::vector<std::byte>& image) {
    std::string failed;
    const auto checked = okld_check(
        image.data(), image.size(), nullptr,
        [](const char* name, void*) -> int {
            const std::string_view it{name};
            constexpr std::array<std::string_view, 27> exported{"okrt_main",
                                                                "write",
                                                                "__errno_location",
                                                                "exit",
                                                                "__cxa_atexit",
                                                                "__register_atfork",
                                                                "pthread_once",
                                                                "pthread_key_create",
                                                                "pthread_getspecific",
                                                                "pthread_setspecific",
                                                                "syscall",
                                                                "getppid",
                                                                "pthread_create",
                                                                "pthread_detach",
                                                                "pthread_exit",
                                                                "getauxval",
                                                                "on_asked",
                                                                "run_apart",
                                                                "now",
                                                                "bump",
                                                                "counted_at",
                                                                "registers_kept",
                                                                "switched",
                                                                "share",
                                                                "shared_at",
                                                                "advance",
                                                                "name_both"};
            return std::ranges::contains(exported, it) || it.starts_with("okbc.thread.");
        },
        [](const char* sentence, void* context) {
            *static_cast<std::string*>(context) += sentence,
                *static_cast<std::string*>(context) += '\n';
        },
        &failed);
    if (checked != 0 && failed.empty())
        failed = "refused";
    return failed;
}

// The image checked, translated with nothing left out, and run by Node: what it printed.
std::expected<std::string, std::string> run_in(const std::filesystem::path& there,
                                               const std::vector<std::byte>& image,
                                               const std::vector<std::byte>& library,
                                               const std::vector<okbc::Needed>& others = {}) {
    if (const auto failed = refused_of(image); !failed.empty())
        return std::unexpected("the image: " + failed);
    std::vector<okbc::Needed> needed{{"libokrt.okso", library}};
    needed.append_range(others);
    const auto translated = okbc::translate({.image = image, .needed = needed});
    if (!translated)
        return std::unexpected("the translation: " + translated.error().what);
    if (!translated->report.gaps.empty())
        return std::unexpected("not translated: " + translated->report.gaps.front().what);
    std::ofstream{there / "program.wasm", std::ios::binary}
        .write(reinterpret_cast<const char*>(translated->output.data()),
               static_cast<std::streamsize>(translated->output.size()));
    std::ofstream{there / "drive.mjs"} << kDriver;
    const auto ran = e2e::run({.argv = {node_program(), "drive.mjs", "program.wasm"},
                               .cwd = there,
                               .timeout = std::chrono::minutes{2}});
    if (ran.status != 0)
        return std::unexpected("node: " + ran.err);
    return ran.out + ran.err;
}

// A library of the test, of the source of that name; the flags that tell its compiler more; and the
// libraries it needs itself.
struct Part {
    std::string name;
    std::vector<std::string> flags, needs;
};
// The program of `name` over the test's C library with threads and over `parts`, each made into an
// image and checked: what the program prints under Node.
std::expected<std::string, std::string> run_over_in(const std::filesystem::path& there,
                                                    std::string_view name,
                                                    std::span<const Part> parts) {
    const auto build = [&](std::vector<std::string> rest) {
        return compiled_in(there, "gnu", std::move(rest));
    };
    const auto library = [&](std::string_view to, std::string_view named,
                             std::vector<std::string> rest) {
        std::vector<std::string> argv{"-fPIC",
                                      "-shared",
                                      "-funwind-tables",
                                      "-Wl,--eh-frame-hdr",
                                      std::format("-Wl,-soname,{}", named),
                                      "-o",
                                      std::string{to}};
        argv.append_range(rest);
        return build(std::move(argv));
    };
    for (const auto& made :
         {library("libc.so", "libc.musl-aarch64.so.1",
                  {source("libc.c"), source("threads_names.c")}),
          library("libokrt.okso", "libokrt.okso",
                  {source("okrt.c"), source("threads.c"), source("../program/note.s")})})
        if (made.status != 0)
            return std::unexpected("clang: " + made.err);
    const auto c_library = bytes_of(there / "libokrt.okso");
    // Each over the C library and those it needs, which come before it.
    std::map<std::string, std::vector<std::byte>> images;
    const auto image_over = [&](const std::string& file, std::span<const std::string> needs) {
        okbc::front::Request asked{.needed = {c_library}, .names = {"libokrt.okso"}};
        for (const auto& need : needs)
            asked.needed.push_back(images.at(need)), asked.names.push_back(need);
        const auto bytes = bytes_of(there / file);
        asked.program = bytes;
        return okbc::front::make(asked);
    };
    std::vector<std::string> names;
    std::vector<std::string> link{"-fPIE",
                                  "-pie",
                                  "-funwind-tables",
                                  "-Wl,--eh-frame-hdr",
                                  "-Wl,--dynamic-linker=/lib/ld-musl-aarch64.so.1",
                                  "-Wa,-I" + source("../jumps"),
                                  "-o",
                                  "over",
                                  source(std::format("{}.c", name)),
                                  source("start.c")};
    for (const auto& part : parts) {
        const auto file = std::format("lib{}.so", part.name);
        auto rest = part.flags;
        rest.push_back(source(std::format("{}.c", part.name)));
        rest.append_range(part.needs);
        if (const auto made = library(file, file, std::move(rest)); made.status != 0)
            return std::unexpected("clang: " + made.err);
        auto image = image_over(file, part.needs);
        if (!image)
            return std::unexpected(std::format("{}: {}", file, image.error().what));
        if (const auto failed = refused_of(image->bytes); !failed.empty())
            return std::unexpected(std::format("{} as an image: {}", file, failed));
        images[file] = std::move(image->bytes);
        names.push_back(file), link.push_back(file);
    }
    link.push_back("libc.so");
    if (const auto made = build(std::move(link)); made.status != 0)
        return std::unexpected("clang: " + made.err);
    const auto image = image_over("over", names);
    if (!image)
        return std::unexpected(std::format("{}: {}", name, image.error().what));
    std::vector<okbc::Needed> others;
    for (const auto& each : names)
        others.push_back({each, images.at(each)});
    return run_in(there, image->bytes, c_library, others);
}

// A program linked statically, anywhere or at one address, over the test's C library: what it is as
// an image, and the library.
std::expected<Made, std::string> static_in(const std::filesystem::path& there, bool at_one,
                                           std::string_view name = "statics",
                                           std::vector<std::string> flags = {}) {
    const auto library = compiled_in(there, "gnu",
                                     {"-fPIC", "-shared", "-funwind-tables", "-Wl,--eh-frame-hdr",
                                      "-Wl,-soname,libokrt.okso", "-Wa,-I" + source("../jumps"),
                                      "-o", "libokrt.okso", source("okrt.c"), source("threads.c"),
                                      source("statics_library.c"), source("../program/note.s")});
    if (library.status != 0)
        return std::unexpected("clang: " + library.err);
    std::vector<std::string> link{"-fno-unwind-tables",
                                  "-fno-asynchronous-unwind-tables",
                                  "-Wl,--eh-frame-hdr",
                                  "-Wl,-s",
                                  "-o",
                                  "static",
                                  source(std::format("{}.c", name))};
    if (at_one)
        link.append_range(std::array{"-fno-pie", "-static", "-DFIXED"});
    else
        link.append_range(std::array{"-fPIE", "-static-pie"});
    link.append_range(flags);
    if (const auto made = compiled_in(there, "gnu", std::move(link)); made.status != 0)
        return std::unexpected("clang: " + made.err);
    Made out{bytes_of(there / "static"), bytes_of(there / "libokrt.okso"), {}};
    auto image = image_of(out.program, out.library);
    if (!image)
        return std::unexpected(image.error());
    out.image = std::move(*image);
    return out;
}

// The ways to a variable of a thread that the front end does not take, each built from a source
// written here, and what the reason says of it.
struct Refused {
    std::string_view form;
    std::initializer_list<std::string_view> flags;
    std::string_view text, said;
};
const std::array<Refused, 4> kRefused{
    {{"another image's, which no library given has",
      {"-fPIC", "-shared", "-Wl,--allow-shlib-undefined"},
      "extern __thread long counted; long get(void) { return counted; }",
      "no library given has the thread-local variable counted"},
     {"another image's, at a fixed offset",
      {"-fPIC", "-shared", "-ftls-model=initial-exec", "libshared.so"},
      "extern __thread long shared; long get(void) { return shared; }",
      "which a library cannot"},
     {"another image's that begins with a value, by a program",
      {"-fPIE", "-pie", "-Wl,-e,main", "-Wl,--dynamic-linker=/lib/ld-musl-aarch64.so.1",
       "libshared.so", "libc.so"},
      "long write(int fd, const void* bytes, unsigned long count); extern __thread long begun; "
      "long main(void) { return write(1, &begun, 1); }",
      "the variable begins with a value"},
     {"with a thread pointer of its own",
      {"-fPIE", "-pie", "-Wl,-e,main", "-Wl,--dynamic-linker=/lib/ld-musl-aarch64.so.1", "libc.so"},
      "long write(int fd, const void* bytes, unsigned long count); __thread long counted; "
      "long main(void) { __asm__ volatile(\"msr tpidr_el0, %0\" : : \"r\"(&counted)); "
      "return write(1, &counted, 1); }",
      "it sets the thread pointer by itself"}}};
// Whether the front end makes an image of what `text` compiles to, over the C library and, where
// it is linked with that, the one of shared.c; or why not.
std::expected<void, std::string> made_of(const std::filesystem::path& there,
                                         std::initializer_list<std::string_view> flags,
                                         std::string_view text,
                                         const std::vector<std::byte>& library,
                                         const std::vector<std::byte>& shared) {
    std::ofstream{there / "other.c"} << text;
    std::vector<std::string> argv;
    for (const auto flag : flags)
        argv.emplace_back(flag);
    argv.insert(argv.begin(), {"-o", "other", "other.c"});
    if (const auto built = compiled_in(there, "gnu", std::move(argv)); built.status != 0)
        return std::unexpected("clang: " + built.err);
    std::vector<std::span<const std::byte>> needed{library};
    std::vector<std::string> names{"libokrt.okso"};
    if (std::ranges::contains(flags, "libshared.so"))
        needed.push_back(shared), names.push_back("libshared.so");
    const auto program = bytes_of(there / "other");
    const auto image = okbc::front::make({.program = program, .needed = needed, .names = names});
    if (!image)
        return std::unexpected(image.error().what);
    return {};
}

// What the program prints, before it exits with 7.
constexpr std::string_view kPrinted =
    "arguments 3 a b\nenvironment K=V\nthrough data 40\nswitch three\nlabels 144033\n"
    "missing 38\nleft\n";

}  // namespace

E2E Front__AProgramOfLinux{"Front.AProgramOfLinux", tag{"front"}, [] {
                               "made into an image, checked, translated and run"_test
                                   [clang_compiler][lld][node] = [] {
                                       const auto there = temp_dir();
                                       const auto made = make_in(there);
                                       expect(fatal(made.has_value()))
                                           << (made ? "" : made.error());
                                       const auto* image = &made->image;
                                       expect(image->missing == std::vector<std::string>{"capget"});

                                       const auto ran = run_in(there, image->bytes, made->library);
                                       expect(fatal(ran.has_value())) << (ran ? "" : ran.error());
                                       expect(*ran == std::format("{}exit 7\n", kPrinted)) << *ran;
                                   };
                               "so is one with the older hash table, and one that needs libc.so"_test
                                   [clang_compiler][lld][node] = [] {
                                       for (const auto& as :
                                            {Linux{.hash = "sysv"}, Linux{.hash = "both"},
                                             Linux{.library = "libc.so"}}) {
                                           const auto there = temp_dir();
                                           const auto made = make_in(there, as);
                                           expect(fatal(made.has_value()))
                                               << as.library << as.hash
                                               << (made ? "" : made.error());
                                           const auto ran =
                                               run_in(there, made->image.bytes, made->library);
                                           expect(fatal(ran.has_value()))
                                               << as.library << as.hash << (ran ? "" : ran.error());
                                           expect(*ran == std::format("{}exit 7\n", kPrinted))
                                               << as.library << as.hash << *ran;
                                       }
                                   };
                               "a library's thread-local variables are each thread's own"_test
                                   [clang_compiler][lld][node] = [] {
                                       const auto there = temp_dir();
                                       const auto ran =
                                           run_over_in(there, "apart", std::array{Part{"kept"}});
                                       expect(fatal(ran.has_value())) << (ran ? "" : ran.error());
                                       // The number that says where `scratch` lies within 16 is 0,
                                       // and each thread begins with what the library gives.
                                       expect(
                                           *ran ==
                                           "504101\n504201\n504402\nfreed 96\n504402\ntwo places\n"
                                           "registers 0\nswitched 607\nexit 7\n")
                                           << *ran;
                                   };
                               "what it has of its system by its own instructions is kept"_test
                                   [clang_compiler][lld][node] = [] {
                                       const auto there = temp_dir();
                                       const std::array
                                           parts{Part{"shared"},
                                                 Part{.name = "early",
                                                      .flags = {"-ftls-model=initial-exec"}},
                                                 Part{.name = "names", .needs = {"libshared.so"}}};
                                       const auto ran = run_over_in(there, "own", parts);
                                       expect(fatal(ran.has_value())) << (ran ? "" : ran.error());
                                       // The program's own, the library's that it has room for,
                                       // and two libraries' own; the other thread's, which are
                                       // given back as it ends; the first thread's, as they were.
                                       expect(*ran ==
                                              "504101\n3\n7\n810\n50\n"
                                              "504201\n504402\n2\n2\n310\n80\n"
                                              "freed 224\nfreed 32\nfreed 464\n"
                                              "504401\n8\n810\n50\ntwo places\n"
                                              "the program's own\npointers 0\ncalled\n"
                                              "7\n-38\napart\n6\nmoved 42\nticks 1\nforks 0\n"
                                              "exit 7\n")
                                           << *ran;
                                   };
                               "what it is asked for it hears as it computes"_test
                                   [clang_compiler][lld][node] = [] {
                                       const auto there = temp_dir();
                                       const auto ran = run_over_in(there, "told", {});
                                       expect(fatal(ran.has_value())) << (ran ? "" : ran.error());
                                       // Another thread hears nothing; a handler returns into the
                                       // loop, or leaves it; and from one no copy is begun.
                                       expect(*ran == "another thread 42\ntold 0\ntold 1\n"
                                                      "computes 42\ntold 2\ntold 3\nholds 9\n"
                                                      "left by 5\na copy 7\ntold 4\nexit 7\n")
                                           << *ran;
                                   };
                               "one linked statically has its C library within"_test
                                   [clang_compiler][lld][node] = [] {
                                       for (const bool at_one : {false, true}) {
                                           const auto there = temp_dir();
                                           const auto made = static_in(there, at_one);
                                           expect(fatal(made.has_value()))
                                               << at_one << (made ? "" : made.error());
                                           const auto ran =
                                               run_in(there, made->image.bytes, made->library);
                                           expect(fatal(ran.has_value()))
                                               << at_one << (ran ? "" : ran.error());
                                           // The copy's registers, those of who it is a copy of,
                                           // and the thread, which gives up its own stack.
                                           expect(
                                               *ran ==
                                               std::
                                                   format("arguments 3\nabK=V\neven 1\npage 4096\n"
                                                          "told 1\nits own 61\nby a table 63\n{}"
                                                          "kept in the copy 0\nkept 0\nin a copy\n"
                                                          "in a copy with a stack\na process 1\n"
                                                          "given up\na thread ends\nfreed 48\n"
                                                          "a thread 1\nits variables 351\nstill 6\n"
                                                          "exit 7\n",
                                                          at_one ? "misread 21\n" : ""))
                                               << at_one << *ran;
                                       }
                                   };
                               "and what begins as zeros is in its memory, not in its file"_test
                                   [clang_compiler][lld][node] = [] {
                                       for (const bool at_one : {false, true}) {
                                           const auto there = temp_dir();
                                           const auto made = static_in(there, at_one, "statics",
                                                                       {"-DZEROS=(64 << 20)"});
                                           expect(fatal(made.has_value()))
                                               << at_one << (made ? "" : made.error());
                                           expect(made->image.bytes.size() < 1u << 20)
                                               << at_one << made->image.bytes.size();
                                           const auto ran =
                                               run_in(there, made->image.bytes, made->library);
                                           expect(fatal(ran.has_value()))
                                               << at_one << (ran ? "" : ran.error());
                                           expect(ran->contains("zeros 1\n")) << at_one << *ran;
                                       }
                                   };
                               "and one that is not as musl has it is refused, and said"_test
                                   [clang_compiler][lld] = [] {
                                       const auto there = temp_dir();
                                       for (const auto& [text, flags, said] :
                                            {std::tuple{"_Noreturn void _start(void) { register "
                                                        "long which __asm__(\"x8\") = 435; "
                                                        "__asm__ volatile(\"svc 0\" : : "
                                                        "\"r\"(which)); __builtin_trap(); }",
                                                        std::array{"-static", "-fno-pie"},
                                                        "as the C library musl does not"},
                                             std::tuple{"int main(void) { return 0; } "
                                                        "__attribute__((used)) int begins(void) "
                                                        "{ return main(); }",
                                                        std::array{"-Wl,-e,begins",
                                                                   "-Wl,--dynamic-linker=/lib/ld"},
                                                        "is linked with libraries"}}) {
                                           std::ofstream{there / "other.c"} << text;
                                           const auto built =
                                               compiled_in(there, "gnu",
                                                           {"-no-pie", flags[0], flags[1], "-o",
                                                            "other", "other.c",
                                                            "-Wl,--export-dynamic"});
                                           expect(fatal(built.status == 0)) << built.err;
                                           const auto made = okbc::front::make(
                                               {.program = bytes_of(there / "other"),
                                                .needed = {},
                                                .names = {}});
                                           expect(!made.has_value() &&
                                                  made.error().what.contains(said))
                                               << said << (made ? "made" : made.error().what);
                                       }
                                   };
                               "what it cannot have of it is refused, and said"_test
                                   [clang_compiler][lld] = [] {
                                       const auto there = temp_dir();
                                       const auto made = make_in(there);
                                       expect(fatal(made.has_value()))
                                           << (made ? "" : made.error());
                                       const auto built =
                                           compiled_in(there, "gnu",
                                                       {"-fPIC", "-shared",
                                                        "-Wl,-soname,libshared.so", "-o",
                                                        "libshared.so", source("shared.c")});
                                       expect(fatal(built.status == 0)) << built.err;
                                       // Over a C library that has what threads are kept by.
                                       const auto threaded =
                                           compiled_in(there, "gnu",
                                                       {"-fPIC", "-shared",
                                                        "-Wl,-soname,libokrt.okso", "-o",
                                                        "threaded.so", source("okrt.c"),
                                                        source("threads.c")});
                                       expect(fatal(threaded.status == 0)) << threaded.err;
                                       const auto library = bytes_of(there / "threaded.so");
                                       const auto shared =
                                           image_of(bytes_of(there / "libshared.so"), library);
                                       expect(fatal(shared.has_value()))
                                           << (shared ? "" : shared.error());
                                       for (const auto& [form, flags, text, said] : kRefused) {
                                           const auto refused =
                                               made_of(there, flags, text, library, shared->bytes);
                                           expect(!refused.has_value() &&
                                                  refused.error().contains(said))
                                               << form << ": "
                                               << (refused ? "made" : refused.error());
                                       }
                                   };
                               "a library that does not say its name is one too"_test
                                   [clang_compiler][lld] = [] {
                                       const auto there = temp_dir();
                                       const auto made = make_in(there);
                                       expect(fatal(made.has_value()))
                                           << (made ? "" : made.error());
                                       const auto source =
                                           std::filesystem::path{
                                               std::source_location::current().file_name()}
                                               .parent_path() /
                                           "data" / "front" / "labels.c";
                                       const auto built = e2e::run(
                                           {.argv = {"clang", "--no-default-config",
                                                     "--target=aarch64-linux-musl",
                                                     "-ffreestanding", "-ffixed-x18",
                                                     "-fuse-ld=lld", "-nostdlib", "-O2", "-fPIC",
                                                     "-shared", "-Wl,-z,max-page-size=65536", "-o",
                                                     "unnamed.so", source.string()},
                                            .cwd = there,
                                            .timeout = std::chrono::minutes{2}});
                                       expect(fatal(built.status == 0)) << built.err;
                                       std::ifstream in{there / "unnamed.so", std::ios::binary};
                                       const std::vector<char> bytes{std::istreambuf_iterator<char>{
                                                                         in},
                                                                     {}};
                                       const auto view = std::as_bytes(std::span(bytes));
                                       const auto image =
                                           image_of({view.begin(), view.end()}, made->library);
                                       expect(fatal(image.has_value()))
                                           << (image ? "" : image.error());
                                       const auto failed = refused_of(image->bytes);
                                       expect(failed.empty()) << failed;
                                   };
                               "and one whose table of names says there is one, as GNU ld writes it"_test
                                   [clang_compiler][lld][node] = [] {
                                       const auto there = temp_dir();
                                       const auto made = make_in(there);
                                       expect(fatal(made.has_value()))
                                           << (made ? "" : made.error());
                                       auto program = made->program;
                                       expect(fatal(begin_at_one(program)));
                                       const auto image = image_of(program, made->library);
                                       expect(fatal(image.has_value()))
                                           << (image ? "" : image.error());
                                       const auto ran = run_in(there, image->bytes, made->library);
                                       expect(fatal(ran.has_value())) << (ran ? "" : ran.error());
                                       expect(*ran == std::format("{}exit 7\n", kPrinted)) << *ran;
                                   };
                               "and so does that of one linked statically"_test
                                   [clang_compiler][lld][aarch64_machine][okrun] = [] {
                                       for (const bool at_one : {false, true}) {
                                           const auto there = temp_dir();
                                           const auto made = static_in(there, at_one);
                                           expect(fatal(made.has_value()))
                                               << (made ? "" : made.error());
                                           const auto& bytes = made->image.bytes;
                                           std::ofstream{there / "static.oke", std::ios::binary}
                                               .write(reinterpret_cast<const char*>(bytes.data()),
                                                      static_cast<std::streamsize>(bytes.size()));
                                           const auto ran =
                                               e2e::run({.argv = {"okrun", "static.oke"},
                                                         .cwd = there,
                                                         .timeout = std::chrono::minutes{2}});
                                           // One that holds at one address says so, and ends.
                                           expect(ran.status == (at_one ? 126 : 7))
                                               << ran.status << ran.out << ran.err;
                                           expect((ran.out + ran.err)
                                                      .contains(at_one
                                                                    ? "holds only at the address"
                                                                    : "its variables 351\nstill 6"))
                                               << ran.out << ran.err;
                                       }
                                   };
                               "the image runs by itself under okrun, and prints the same"_test
                                   [clang_compiler][lld][aarch64_machine][okrun] = [] {
                                       const auto there = temp_dir();
                                       const auto made = make_in(there);
                                       expect(fatal(made.has_value()))
                                           << (made ? "" : made.error());
                                       std::ofstream{there / "program.oke", std::ios::binary}
                                           .write(reinterpret_cast<const char*>(
                                                      made->image.bytes.data()),
                                                  static_cast<std::streamsize>(
                                                      made->image.bytes.size()));
                                       const auto ran =
                                           e2e::run({.argv = {"okrun", "program.oke"},
                                                     .cwd = there,
                                                     .timeout = std::chrono::minutes{2}});
                                       expect(ran.status == 7) << ran.status << ran.err;
                                       expect(ran.out == kPrinted) << ran.out << ran.err;
                                   };
                           }};
