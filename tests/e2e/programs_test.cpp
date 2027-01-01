// A program built twice: as a static executable that the processor runs (or an emulator of it), and
// as an image that is translated and run by Node. Both print the same. On a processor of aarch64
// the images also run as they are, under okrun.
import std;
import mcpplibs.mtest;
import mcpplibs.mtest.e2e;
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

// What `uname -sm` says of this machine: "Linux x86_64", "Linux aarch64", "Darwin arm64".
const std::string& machine() {
    static const std::string said = [] {
        const auto ran = e2e::run({.argv = {"uname", "-sm"}});
        return ran.started && ran.status == 0 ? ran.out.substr(0, ran.out.find('\n'))
                                              : std::string{};
    }();
    return said;
}
// An emulator of aarch64 on this machine, under either of the names it goes by; empty without one.
const std::string& emulator() {
    static const std::string named = [] {
        for (const std::string name : {"qemu-aarch64", "qemu-aarch64-static"}) {
            const auto ran = e2e::run({.argv = {name, "--version"}});
            if (ran.started && ran.status == 0)
                return name;
        }
        return std::string{};
    }();
    return named;
}
// What runs the program `./native` of aarch64 here, with a stack as deep as the recursions need:
// the processor where it is one, else the emulator.
std::vector<std::string> runner_of_native() {
    if (machine() == "Linux aarch64")
        return {"sh", "-c", "ulimit -s 262144 && exec ./native"};
    return {emulator(), "-s", "268435456", "./native"};
}
const capability
    linux_processor{"a processor of aarch64 that runs programs of Linux, or an emulator",
                    {.test = [] {
                        return machine() == "Linux aarch64" ||
                               (machine().starts_with("Linux") && !emulator().empty());
                    }}};
const capability aarch64_machine{"a processor of aarch64",
                                 {.test = [] { return machine() == "Linux aarch64"; }}};
const capability okrun{"okrun", {.program = {"okrun"}}};

// The image's two imports, and its entry called as a loader calls it; then once more in the same
// instance, begun anew over the memory cleared.
constexpr std::string_view kDriver = R"(
import { readFileSync } from "node:fs";
const compiled = new WebAssembly.Module(readFileSync(process.argv[2]));
const said = JSON.parse(new TextDecoder().decode(WebAssembly.Module.customSections(compiled, "okbc")[0]));
const pages = Math.ceil(said.end / 65536) + 16;
const memory = new WebAssembly.Memory({ initial: pages, maximum: 65536, shared: true });
const kal = {
    kal_stdout: () => 1n,
    kal_stream_write: (handle, at, length) => { written.push(Buffer.from(new Uint8Array(memory.buffer, Number(at), Number(length)))); return length; },
    kal_space_start: () => { throw new Error("no copy is made here"); },
};
const okbc = { memory, started: new WebAssembly.Global({ value: "i32" }, 0), room: new WebAssembly.Global({ value: "i32", mutable: true }, 0x7fffffff),
    deeper: () => { throw new Error("no room"); } };
let written = [];
const { exports } = new WebAssembly.Instance(compiled, { okbc, kal });
const run = () => {
    written = [];
    exports["okbc.enter"](exports["okbc.entry"].value, 0n, 0n, BigInt(pages * 65536 - 16), 0n);
    return Buffer.concat(written);
};
const first = run();
process.stdout.write(first);
new Uint8Array(memory.buffer).fill(0);
exports["okbc.renew"](1);
if (!run().equals(first)) throw new Error("the second run in the instance wrote something else");
)";

// The same with little room, a call handed on made on a stack of its own: the engine's stack
// switching stands for the runner's other worker. Says on stderr how often a call was handed on.
constexpr std::string_view kNarrow = R"(
import { readFileSync } from "node:fs";
const compiled = new WebAssembly.Module(readFileSync(process.argv[2]));
const said = JSON.parse(new TextDecoder().decode(WebAssembly.Module.customSections(compiled, "okbc")[0]));
const pages = Math.ceil(said.end / 65536) + 1024;
const memory = new WebAssembly.Memory({ initial: pages, maximum: 65536, shared: true });
const kal = {
    kal_stdout: () => 1n,
    kal_stream_write: (handle, at, length) => { process.stdout.write(new Uint8Array(memory.buffer, Number(at), Number(length)).slice()); return length; },
    kal_space_start: () => { throw new Error("no copy is made here"); },
};
const budget = 65536;
const room = new WebAssembly.Global({ value: "i32", mutable: true }, budget);
let handed = 0, go;
const deeper = new WebAssembly.Suspending(async (block) => {
    const left = room.value;
    room.value = budget;
    ++handed;
    await undefined;    // the stack that asked is set aside first, so that this one does not pile up on it
    await go(block);
    room.value = left;
});
const { exports } = new WebAssembly.Instance(compiled, { okbc: { memory, started: new WebAssembly.Global({ value: "i32" }, 0), room, deeper }, kal });
if (exports["okbc.least"].value > budget) throw new Error("a function takes more than the room given: " + exports["okbc.least"].value);
go = WebAssembly.promising(exports["okbc.continue"]);
await WebAssembly.promising(exports["okbc.enter"])(exports["okbc.entry"].value, 0n, 0n, BigInt(pages * 65536 - 16), 0n);
process.stderr.write("handed on " + handed + "\n");
)";

// The image of a program that begins copies of itself: a copy is another instance, entered with the
// caller's thread register and run to its end before the caller goes on, as a parent that waits for
// it. It works in the memory the caller left, which is put back as it was when it has ended: a copy
// of the memory in all but the address, without a second memory's reservation. The word under which
// 16 bytes are changed (`ir::low::lock`) is as if another thread had held it just then.
constexpr std::string_view kCopying = R"(
import { readFileSync } from "node:fs";
const compiled = new WebAssembly.Module(readFileSync(process.argv[2]));
const said = JSON.parse(new TextDecoder().decode(WebAssembly.Module.customSections(compiled, "okbc")[0]));
const pages = Math.ceil(said.end / 65536) + 16;
const ended = Symbol("ended");
const memory = new WebAssembly.Memory({ initial: pages, maximum: pages, shared: true });
const instance = (started) => {
    const kal = {
        kal_stdout: () => 1n,
        kal_stream_write: (handle, at, length) => { process.stdout.write(new Uint8Array(memory.buffer, Number(at), Number(length)).slice()); return length; },
        kal_exit: () => { throw ended; },
        kal_space_start: (entry, argument, stack) => {
            const left = new Uint8Array(memory.buffer).slice();
            const child = instance(1);
            new Int32Array(memory.buffer)[28] = 1; // as another thread of the program may have left it
            try { child["okbc.enter"](entry, argument, 0n, stack, own["okbc.thread"].value); }
            catch (error) { if (error !== ended) throw error; }
            new Uint8Array(memory.buffer).set(left);
            return 0n;
        },
    };
    const okbc = { memory, started: new WebAssembly.Global({ value: "i32" }, started), room: new WebAssembly.Global({ value: "i32", mutable: true }, 0x7fffffff),
        deeper: () => { throw new Error("no room"); } };
    const own = new WebAssembly.Instance(compiled, { okbc, kal }).exports;
    return own;
};
const main = instance(0);
try { main["okbc.enter"](main["okbc.entry"].value, 0n, 0n, BigInt(pages * 65536 - 16), 0n); }
catch (error) { if (error !== ended) throw error; }
)";

// The sources of `what` under data/ built both ways, with `flags` beyond those of every build, and
// run: what each printed.
struct Printed {
    std::string processor, translated, noted, loaded;  // the last: the image under okrun, if asked
    std::size_t gaps{0};
    bool outlined{false};  // the image has functions that the compiler's outliner made
};

std::expected<Printed, std::string> both_ways(std::string_view what,
                                              std::initializer_list<std::string_view> sources,
                                              std::initializer_list<std::string_view> flags = {},
                                              std::string_view driver = kDriver, bool copies = true,
                                              bool load = false) {
    const auto data =
        std::filesystem::path{std::source_location::current().file_name()}.parent_path() / "data";
    const auto there = temp_dir();
    const auto file = [&](std::string_view folder, std::string_view name) {
        return (data / folder / name).string();
    };
    const auto run = [&](std::vector<std::string> argv) {
        return e2e::run({.argv = argv, .cwd = there, .timeout = std::chrono::minutes{2}});
    };
    const auto build = [&](std::vector<std::string> rest) {
        std::vector<std::string> argv{"clang",
                                      "--no-default-config",
                                      "--target=aarch64-linux-gnu",
                                      "-ffreestanding",
                                      "-ffixed-x18",
                                      "-fuse-ld=lld",
                                      "-nostdlib",
                                      "-O2",
                                      "-funwind-tables",
                                      "-fno-builtin",
                                      "-mbranch-protection=bti",
                                      "-mno-outline-atomics"};
        for (const auto flag : flags)
            argv.emplace_back(flag);
        argv.append_range(rest);
        for (const auto source : sources)
            argv.push_back(file(what, source));  // `../jumps/jump.s` is that of the jumps
        return run(argv);
    };
    if (const auto made = build({"-static", "-o", "native", file("program", "native.c")});
        made.status != 0)
        return std::unexpected("native: " + made.err);
    if (const auto made = build({"-fPIC", "-shared", "-Wl,-e,_start", "-Wl,-z,max-page-size=65536",
                                 "-Wl,--eh-frame-hdr", "-o", "cases.oke",
                                 file("program", "image.c"), file("program", "note.s")});
        made.status != 0)
        return std::unexpected("image: " + made.err);
    const auto processor = run(runner_of_native());
    if (processor.status != 0)
        return std::unexpected("the processor: " + processor.err);
    std::string loaded;
    if (load) {
        const auto ran = run({"sh", "-c", "ulimit -s 262144 && exec okrun cases.oke"});
        if (ran.status != 0)
            return std::unexpected("okrun: " + ran.err);
        loaded = ran.out;
    }

    std::ifstream in{there / "cases.oke", std::ios::binary};
    const std::vector<char> bytes{std::istreambuf_iterator<char>{in}, {}};
    const bool outlined =
        std::string_view{bytes.data(), bytes.size()}.contains("OUTLINED_FUNCTION_");
    const auto made = okbc::translate({.image = std::as_bytes(std::span(bytes)), .copies = copies});
    if (!made)
        return std::unexpected("okbc: " + made.error().what);
    std::ofstream{there / "cases.wasm", std::ios::binary}
        .write(reinterpret_cast<const char*>(made->output.data()),
               static_cast<std::streamsize>(made->output.size()));
    std::ofstream{there / "drive.mjs"} << driver;
    const auto translated = run({node_program(), "drive.mjs", "cases.wasm"});
    if (translated.status != 0)
        return std::unexpected("node: " + translated.err);
    return Printed{processor.out, translated.out,           translated.err,
                   loaded,        made->report.gaps.size(), outlined};
}

// The image of data/pieces with the function of refused.s in it.
std::expected<std::vector<char>, std::string> pieces_refused() {
    const auto data =
        std::filesystem::path{std::source_location::current().file_name()}.parent_path() / "data";
    const auto there = temp_dir();
    const auto file = [&](std::string_view folder, std::string_view name) {
        return (data / folder / name).string();
    };
    const auto made = e2e::run({.argv = {"clang",
                                         "--no-default-config",
                                         "--target=aarch64-linux-gnu",
                                         "-ffreestanding",
                                         "-fuse-ld=lld",
                                         "-nostdlib",
                                         "-O2",
                                         "-funwind-tables",
                                         "-fno-builtin",
                                         "-fPIC",
                                         "-shared",
                                         "-Wl,-e,_start",
                                         "-Wl,--eh-frame-hdr",
                                         "-o",
                                         "cases.oke",
                                         file("program", "image.c"),
                                         file("program", "note.s"),
                                         file("pieces", "cases.c"),
                                         file("pieces", "pieces.s"),
                                         file("pieces", "handed.s"),
                                         file("pieces", "behind.s"),
                                         file("pieces", "refused.s")},
                                .cwd = there,
                                .timeout = std::chrono::minutes{2}});
    if (made.status != 0)
        return std::unexpected("image: " + made.err);
    std::ifstream in{there / "cases.oke", std::ios::binary};
    return std::vector<char>{std::istreambuf_iterator<char>{in}, {}};
}

// The image of `pieces_refused`, translated: what is not.
std::expected<std::vector<okbc::Gap>, std::string> refused_of_pieces() {
    const auto bytes = pieces_refused();
    if (!bytes)
        return std::unexpected(bytes.error());
    auto translated = okbc::translate({.image = std::as_bytes(std::span(*bytes)), .names = true});
    if (!translated)
        return std::unexpected("okbc: " + translated.error().what);
    return std::move(translated->report.gaps);
}

// Whether that image comes out the same, bytes and places, from one thread, two and seven.
void same_from_any_number_of_threads() {
    const auto bytes = pieces_refused();
    expect(fatal(bytes.has_value())) << (bytes ? "" : bytes.error());
    const auto translated = [&](std::uint32_t threads) {
        return okbc::translate(
            {.image = std::as_bytes(std::span(*bytes)), .names = true, .threads = threads});
    };
    const auto one = translated(1);
    expect(fatal(one.has_value())) << (one ? "" : one.error().what);
    expect(!one->report.gaps.empty()) << "the image has places that are not translated";
    for (const std::uint32_t threads : {2u, 7u}) {
        const auto many = translated(threads);
        expect(fatal(many.has_value())) << (many ? "" : many.error().what);
        expect(many->output == one->output) << threads << " threads write other bytes";
        expect(std::ranges::equal(
            many->report.gaps, one->report.gaps, {},
            [](const auto& gap) { return std::tie(gap.address, gap.what); },
            [](const auto& gap) { return std::tie(gap.address, gap.what); }))
            << threads << " threads name other places";
    }
}

// Translated whole, an image with outlined functions prints what the program prints.
void runs_as_it_did(const std::expected<Printed, std::string>& printed) {
    expect(fatal(printed.has_value())) << (printed ? "" : printed.error());
    expect(printed->outlined) << "nothing was outlined";
    expect(printed->gaps == 0u) << printed->gaps << " places are not translated";
    expect(fatal(printed->processor.contains("shapes"))) << printed->processor;
    expect(printed->translated == printed->processor)
        << printed->translated << "\nand the processor:\n"
        << printed->processor;
}

// What the standards say of the cases of data/crypto, a line each: FIPS 197 (appendices B and C),
// FIPS 180-4, FIPS 202 and test cases 1 to 4, 13 and 16 of the specification of GCM.
constexpr std::string_view kKnownAnswers =
    "aes 3925841d02dc09fbdc118597196a0b32\n"
    "aes128 69c4e0d86a7b0430d8cdb78070b4c55a 00112233445566778899aabbccddeeff\n"
    "aes192 dda97ca4864cdfe06eaf70a0ec0d7191 00112233445566778899aabbccddeeff\n"
    "aes256 8ea2b7ca516745bfeafc49904b496089 00112233445566778899aabbccddeeff\n"
    "sha1 a9993e364706816aba3e25717850c26c9cd0d89d\n"
    "sha1-2 84983e441c3bd26ebaae4aa1f95129e5e54670f1\n"
    "sha256 ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n"
    "sha256-2 248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1\n"
    "sha384 "
    "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825"
    "a7\n"
    "sha512 "
    "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feeb"
    "bd454d4423643ce80e2a9ac94fa54ca"
    "49f\n"
    "sha512-2 "
    "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018501d289e4900f7e4331b99dec4b543"
    "3ac7d329eeb6dd26545e96e55b874"
    "be909\n"
    "sha3-256 3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532\n"
    "sha3-512 "
    "b751850b1a57168a5693cd924b6b096e08f621827444f70d884f5d0240d2712e10e116e9192af3c91a7ec57647e393"
    "4057340b4cf408d5a56592f8274ee"
    "c53f0\n"
    "gcm1 58e2fccefa7e3061367f1d57a4e7455a\n"
    "gcm2 0388dace60b6a392f328c2b971b2fe78 ab6e47d42cec13bdf53a67b21257bddf\n"
    "gcm3 "
    "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e21d514b25466931c7d8f6a5aac84aa"
    "051ba30b396a0aac973d58e091473f598"
    "5 4d5c2af327cd64a62cf35abd2ba6fab4\n"
    "gcm4 "
    "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e21d514b25466931c7d8f6a5aac84aa"
    "051ba30b396a0aac973d58e091 5bc94f"
    "bc3221a5db94fae95ae7121a47\n"
    "gcm13 530f8afbc74536b9a963b4f1c4cb738b\n"
    "gcm16 "
    "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa8cb08e48590dbb3da7b08b10568288"
    "38c5f61e6393ba7a0abcc9f662 76fc6"
    "ece0f4e1768cddf8853bb2d551b\n";

// The images run by okrun, on the processor, print the lines the programs print. A copy of an image
// runs beside what it was copied from, so the lines are compared whatever their order.
void images_run_as_they_are() {
    struct Case {
        std::string_view what;
        std::initializer_list<std::string_view> sources, flags;
        std::string_view driver{kDriver};
    };
    for (const auto& [what, sources, flags, driver] :
         {Case{"jumps", {"cases.c", "jump.s", "mask.s"}, {}},
          Case{"crypto", {"cases.c"}, {"-march=armv8.2-a+aes+sha2+sha3"}},
          Case{"deep", {"cases.c", "../jumps/jump.s"}, {"-fno-optimize-sibling-calls"}, kNarrow},
          Case{"copy", {"cases.c", "handed.s", "../jumps/jump.s"}, {}, kCopying}}) {
        const auto printed = both_ways(what, sources, flags, driver, true, true);
        expect(fatal(printed.has_value())) << what << ": " << (printed ? "" : printed.error());
        const auto lines = [](const std::string& text) {
            std::vector<std::string> out;
            for (const auto each : std::views::split(text, '\n'))
                out.emplace_back(std::string_view{each});
            std::ranges::sort(out);
            return out;
        };
        expect(lines(printed->loaded) == lines(printed->processor))
            << what << " under okrun:\n"
            << printed->loaded << "and the program:\n"
            << printed->processor;
    }
}

}  // namespace

E2E Programs__PrintWhatTheProcessorMakesThemPrint{
    "Programs.PrintWhatTheProcessorMakesThemPrint", tag{"translate"}, [] {
        "setjmp, a table of places, last calls and 16 bytes as one"_test
            [clang_compiler][lld][linux_processor][node] = [] {
                const auto printed = both_ways("jumps", {"cases.c", "jump.s", "mask.s"});
                expect(fatal(printed.has_value())) << (printed ? "" : printed.error());
                expect(printed->gaps == 0u) << printed->gaps << " places are not translated";
                expect(fatal(printed->processor.contains("two-places"))) << printed->processor;
                expect(printed->translated == printed->processor)
                    << printed->translated << "\nand the processor:\n"
                    << printed->processor;
            };

        "the same built without optimisation, where what a switch is upon lies in the frame"_test
            [clang_compiler][lld][linux_processor][node] = [] {
                const auto printed = both_ways("jumps", {"cases.c", "jump.s", "mask.s"}, {"-O0"});
                expect(fatal(printed.has_value())) << (printed ? "" : printed.error());
                expect(printed->gaps == 0u) << printed->gaps << " places are not translated";
                expect(fatal(printed->processor.contains("twice"))) << printed->processor;
                expect(printed->translated == printed->processor)
                    << printed->translated << "\nand the processor:\n"
                    << printed->processor;
            };

        "a switch whose places lie further apart than one br_table reaches"_test
            [clang_compiler][lld][linux_processor][node] = [] {
                const auto printed = both_ways("far", {"cases.c", "far.s"});
                expect(fatal(printed.has_value())) << (printed ? "" : printed.error());
                expect(printed->gaps == 0u) << printed->gaps << " places are not translated";
                expect(fatal(printed->processor.contains("far 90"))) << printed->processor;
                expect(printed->translated == printed->processor)
                    << printed->translated << "\nand the processor:\n"
                    << printed->processor;
            };

        "AES, GCM, SHA-1, SHA-2 and SHA-3 on the known answers of the standards"_test
            [clang_compiler][lld][linux_processor][node] = [] {
                const auto printed = both_ways("crypto", {"cases.c"},
                                               {"-march=armv8.2-a+aes+"
                                                "sha2+sha3"});
                expect(fatal(printed.has_value())) << (printed ? "" : printed.error());
                expect(printed->gaps == 0u) << printed->gaps << " places are not translated";
                expect(printed->processor == kKnownAnswers) << printed->processor;
                expect(printed->translated == kKnownAnswers) << printed->translated;
            };

        "recursions 100,000 deep with 64 KB of the engine's stack at a time"_test
            [clang_compiler][lld][linux_processor][node] = [] {
                const auto printed = both_ways("deep", {"cases.c", "../jumps/jump.s"},
                                               {"-fno-optimize-"
                                                "sibling-calls"},
                                               kNarrow);
                expect(fatal(printed.has_value())) << (printed ? "" : printed.error());
                expect(printed->gaps == 0u) << printed->gaps << " places are not translated";
                expect(fatal(printed->processor.contains("middle"))) << printed->processor;
                expect(printed->translated == printed->processor)
                    << printed->translated << "\nand the processor:\n"
                    << printed->processor;
                std::size_t handed = 0;
                const auto at = printed->noted.find("handed on ");
                if (at != std::string::npos)
                    std::from_chars(printed->noted.data() + at + 10,
                                    printed->noted.data() + printed->noted.size(), handed);
                expect(handed > 1000u)
                    << "calls were handed on " << handed << " times: " << printed->noted;
            };

        "a copy of the program returns through callers that are not on its engine stack"_test
            [clang_compiler][lld][linux_processor][node] = [] {
                const auto printed =
                    both_ways("copy", {"cases.c", "handed.s", "../jumps/jump.s"}, {}, kCopying);
                expect(fatal(printed.has_value())) << (printed ? "" : printed.error());
                expect(printed->gaps == 0u) << printed->gaps << " places are not translated";
                expect(fatal(printed->processor.contains("done"))) << printed->processor;
                expect(printed->translated == printed->processor)
                    << printed->translated << "\nand the processor:\n"
                    << printed->processor;
            };

        "translated to make no copies, the call that would begin one fails and the program goes on"_test
            [clang_compiler][lld][linux_processor][node] = [] {
                const auto printed = both_ways("copy", {"cases.c", "handed.s", "../jumps/jump.s"},
                                               {}, kCopying, false);
                expect(fatal(printed.has_value())) << (printed ? "" : printed.error());
                expect(fatal(printed->processor.contains("child"))) << printed->processor;
                expect(!printed->translated.contains("child") &&
                       printed->translated.contains("done 7"))
                    << printed->translated;
            };

        "setjmp and calls handed on in a program that can begin a copy of itself"_test
            [clang_compiler][lld][linux_processor][node] = [] {
                const auto jumps =
                    both_ways("jumps", {"cases.c", "jump.s", "mask.s"}, {"-DCAN_COPY"});
                expect(fatal(jumps.has_value())) << (jumps ? "" : jumps.error());
                expect(jumps->gaps == 0u) << jumps->gaps << " places are not translated";
                expect(jumps->translated == jumps->processor)
                    << jumps->translated << "\nand the processor:\n"
                    << jumps->processor;
                const auto deep = both_ways("deep", {"cases.c", "../jumps/jump.s"},
                                            {"-fno-optimize-"
                                             "sibling-calls",
                                             "-DCAN_COPY"},
                                            kNarrow);
                expect(fatal(deep.has_value())) << (deep ? "" : deep.error());
                expect(deep->translated == deep->processor)
                    << deep->translated << "\nand the processor:\n"
                    << deep->processor;
                expect(deep->noted.contains("handed on ")) << deep->noted;
            };

        "functions that keep no calling convention are put into their callers, or handed every register"_test
            [clang_compiler][lld][linux_processor][node] = [] {
                runs_as_it_did(both_ways("pieces", {"cases.c", "pieces.s", "handed.s", "behind.s"},
                                         {"-Oz", "-mllvm", "-enable-machine-outliner=always",
                                          "-fstack-protector-all"},
                                         kCopying));
                runs_as_it_did(both_ways("pieces", {"cases.c", "pieces.s", "handed.s", "behind.s"},
                                         {"-Os", "-moutline"}, kCopying));
            };

        "one that goes on to any in a program that copies itself is refused where it is called"_test
            [clang_compiler][lld] = [] {
                const auto gaps = refused_of_pieces();
                expect(fatal(gaps.has_value())) << (gaps ? "" : gaps.error());
                const auto refused_in = [&](std::string_view function) {
                    return std::ranges::any_of(*gaps, [&](const auto& gap) {
                        return gap.function == function && gap.rule == "T-7";
                    });
                };
                expect(refused_in("calls_gone"));
                expect(gaps->size() == 1u) << gaps->size() << " places are not translated";
            };

        "the same bytes and places from one thread, two and seven"_test[clang_compiler][lld] = [] {
            same_from_any_number_of_threads();
        };

        "the images themselves print under okrun what the programs print"_test
            [clang_compiler][lld][aarch64_machine][okrun][node] = [] { images_run_as_they_are(); };
    }};
