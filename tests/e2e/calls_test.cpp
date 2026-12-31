// The table of the functions a call may go to: an address where one begins calls it, and every
// other address traps, one that is no multiple of 4, one between two functions, one below all of
// them and one past all of them.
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

constexpr std::string_view kDriver = R"(
import { readFileSync } from "node:fs";
const compiled = new WebAssembly.Module(readFileSync(process.argv[2]));
const said = JSON.parse(new TextDecoder().decode(WebAssembly.Module.customSections(compiled, "okbc")[0]));
const pages = Math.ceil(said.end / 65536) + 16;
const memory = new WebAssembly.Memory({ initial: pages, maximum: 65536, shared: true });
const okbc = { memory, started: new WebAssembly.Global({ value: "i32" }, 0), room: new WebAssembly.Global({ value: "i32", mutable: true }, 0x7fffffff),
    deeper: () => { throw new Error("no room"); } };
const { exports } = new WebAssembly.Instance(compiled, { okbc });
const rest = [0n, 0n, 0n, 0n, 0n, 0n, 0n, BigInt(pages * 65536 - 16)];
const called = (address) => {
    try {
        return String(exports["okbc.export.call_it"](address, ...rest));
    } catch (error) {
        if (error instanceof WebAssembly.RuntimeError) return "trap";
        throw error;
    }
};
const first = exports["okbc.export.first_at"](0n, ...rest), second = exports["okbc.export.second_at"](0n, ...rest);
const low = first < second ? first : second, high = first < second ? second : first;
console.log("first", called(first), "second", called(second));
exports["okbc.enter"](first, 0n, 0n, BigInt(pages * 65536 - 16), 42n);
console.log("thread", String(exports["okbc.thread"].value));
for (const [name, address] of [["misaligned1", first + 1n], ["misaligned2", first + 2n], ["inside", first + 4n], ["zero", 0n], ["below", 16n],
    ["past", high + 4096n], ["far", BigInt(said.end) + 1048576n], ["wide", (1n << 40n) + first], ["negative", -4n]])
    console.log(name, called(address));
)";

}  // namespace

E2E Calls__ThroughAnAddress{"Calls.ThroughAnAddress", tag{"translate"}, [] {
                                "call the function that begins there and trap elsewhere"_test
                                    [clang_compiler][lld][node] = [] {
                                        const auto source =
                                            std::filesystem::path{
                                                std::source_location::current().file_name()}
                                                .parent_path() /
                                            "data" / "calls" / "cases.c";
                                        const auto there = temp_dir();
                                        const auto run = [&](std::vector<std::string> argv) {
                                            return e2e::run({.argv = std::move(argv),
                                                             .cwd = there,
                                                             .timeout = std::chrono::minutes{2}});
                                        };
                                        const auto made = run(
                                            {"clang", "--no-default-config",
                                             "--target=aarch64-linux-gnu", "-ffreestanding",
                                             "-ffixed-x18", "-fuse-ld=lld", "-nostdlib", "-O2",
                                             "-funwind-tables", "-mbranch-protection=bti", "-fPIC",
                                             "-shared", "-Wl,-e,_start", "-Wl,--eh-frame-hdr", "-o",
                                             "cases.oke", source.string()});
                                        expect(fatal(made.status == 0)) << made.err;
                                        std::ifstream in{there / "cases.oke", std::ios::binary};
                                        const std::vector<char>
                                            bytes{std::istreambuf_iterator<char>{in}, {}};
                                        const auto translated = okbc::translate(
                                            {.image = std::as_bytes(std::span(bytes))});
                                        expect(fatal(translated.has_value()))
                                            << (translated ? "" : translated.error().what);
                                        std::ofstream{there / "cases.wasm", std::ios::binary}
                                            .write(reinterpret_cast<const char*>(
                                                       translated->output.data()),
                                                   static_cast<std::streamsize>(
                                                       translated->output.size()));
                                        std::ofstream{there / "drive.mjs"} << kDriver;
                                        const auto ran =
                                            run({node_program(), "drive.mjs", "cases.wasm"});
                                        expect(fatal(ran.status == 0)) << ran.err;
                                        constexpr std::string_view kExpected =
                                            "first 12 second 22\nthread 42\n"
                                            "misaligned1 trap\nmisaligned2 trap\ninside trap\nzero "
                                            "trap\nbelow trap\npast trap\nfar trap\nwide "
                                            "trap\nnegative trap\n";
                                        expect(ran.out == kExpected) << ran.out;
                                    };
                            }};
