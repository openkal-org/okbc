// A library as it is shipped, translated whole and called: zlib compresses in WebAssembly to the
// bytes it compresses to natively, and restores them.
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

// One MiB of words with runs of random bytes among them, compressed at level 6 and restored, the
// allocator and nothing else of openkal or C given. Prints the input's digest, the size and digest
// of what was compressed, and whether it came back.
constexpr std::string_view kDriver = R"(
import { readFileSync } from "node:fs";
import { createHash } from "node:crypto";
const words = ["image", "module", "block", "value", "the", "of", "a", "and", "register", "memory", "branch", "call", "table", "\n"];
let state = 0x9e3779b9;
const step = () => { state = (state ^ (state << 13)) >>> 0; state = (state ^ (state >>> 17)) >>> 0; return (state = (state ^ (state << 5)) >>> 0); };
const made = [];
while (made.length < 1 << 20) {
    const n = step();
    if (n % 64 === 0) for (let i = 0; i < ((n >>> 8) & 0xff); ++i) made.push(step() & 0xff);
    else for (const c of words[n % words.length] + " ") made.push(c.charCodeAt(0));
}
const data = Uint8Array.from(made.slice(0, 1 << 20));
const digest = (bytes) => createHash("sha256").update(bytes).digest("hex");

const compiled = new WebAssembly.Module(readFileSync(process.argv[2]));
const said = JSON.parse(new TextDecoder().decode(WebAssembly.Module.customSections(compiled, "okbc")[0]));
const pages = Math.ceil(said.end / 65536);
const memory = new WebAssembly.Memory({ initial: pages + 256, maximum: 65536, shared: true });
let heap = 0;
const kal = {};
for (const { module, name, kind } of WebAssembly.Module.imports(compiled))
    if (module === "kal" && kind === "function") kal[name] = () => { throw new Error("called " + name); };
kal.malloc = (size) => { const at = heap; heap = (heap + Number(size) + 15) & ~15; return BigInt(at); };
kal.free = () => 0n;
const room = new WebAssembly.Global({ value: "i32", mutable: true }, 0x7fffffff), deeper = () => { throw new Error("no room"); };
const { exports } = new WebAssembly.Instance(compiled, { okbc: { memory, started: new WebAssembly.Global({ value: "i32" }, 0), room, deeper }, kal });
const stack = BigInt((pages + 16) * 65536);
const length = (pages + 16) * 65536, from = length + 16, packed = from + data.length + 16, space = data.length + 65536;
const back = packed + space + 16, start = (back + data.length + 65536 + 15) & ~15;
memory.grow(Math.ceil((start + 16 * 1048576) / 65536) - memory.buffer.byteLength / 65536);
const bytes = () => new Uint8Array(memory.buffer), view = () => new DataView(memory.buffer);
bytes().set(data, from);
const call = (name, ...given) => {
    const all = given.map(BigInt);
    while (all.length < 8) all.push(0n);
    return Number(BigInt.asIntN(32, exports["okbc.export." + name](...all, stack)));
};
heap = start;
view().setBigUint64(length, BigInt(space), true);
const compressed = call("compress2", packed, length, from, data.length, 6);
const size = Number(view().getBigUint64(length, true));
const out = bytes().slice(packed, packed + size);
view().setBigUint64(length, BigInt(data.length), true);
const restored = call("uncompress", back, length, packed, size);
const same = digest(bytes().slice(back, back + Number(view().getBigUint64(length, true)))) === digest(data);
console.log(digest(data));
console.log(compressed, size, digest(out));
console.log(restored, same);
)";

// What zlib built natively gives for those bytes at level 6.
constexpr std::string_view kExpected =
    "6af3f317073bccd0c453f3c42c36910168bc7c0fe91e06f228694151b2445797\n"
    "0 441454 91710a991de33c20128c8a72e4d6dce8acfc2c8075ec583d86f1ed460dd420ff\n"
    "0 true\n";

}  // namespace

E2E Zlib__CompressesAsItDoesNatively{"Zlib.CompressesAsItDoesNatively", tag{"translate"}, [] {
                                         "translated and run by Node"_test[node] = [] {
                                             const auto data =
                                                 std::filesystem::path{
                                                     std::source_location::current().file_name()}
                                                     .parent_path() /
                                                 "data" / "libz.so.1.4";
                                             std::ifstream in{data, std::ios::binary};
                                             const std::vector<char>
                                                 image{std::istreambuf_iterator<char>{in}, {}};
                                             expect(fatal(!image.empty())) << data.string();
                                             const auto made = okbc::translate(
                                                 {.image = std::as_bytes(std::span(image)),
                                                  .alone = true});
                                             expect(fatal(made.has_value()))
                                                 << (made ? "" : made.error().what);
                                             expect(made->report.gaps.empty())
                                                 << made->report.gaps.size()
                                                 << " places are not translated";

                                             const auto there = temp_dir();
                                             std::ofstream{there / "zlib.wasm", std::ios::binary}
                                                 .write(reinterpret_cast<const char*>(
                                                            made->output.data()),
                                                        static_cast<std::streamsize>(
                                                            made->output.size()));
                                             std::ofstream{there / "drive.mjs"} << kDriver;
                                             const auto ran =
                                                 e2e::run({.argv = {node_program(), "drive.mjs",
                                                                    "zlib.wasm"},
                                                           .cwd = there,
                                                           .timeout = std::chrono::seconds{60}});
                                             expect(fatal(e2e::succeeded(ran)));
                                             expect(ran.out == kExpected) << ran.out;
                                         };
                                     }};
