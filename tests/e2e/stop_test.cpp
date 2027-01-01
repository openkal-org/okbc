// A program that computes without an end is stopped by the word of its memory that the module names
// (docs/spec/module.md, M-21), however it goes round and after the engine has optimized it. Each
// way runs in a worker of Node that nobody ends, and then once more in the same instance.
import std;
import mcpplibs.mtest;
import mcpplibs.mtest.e2e;
import okbc;

using namespace mcpplibs::mtest;

namespace {

std::string node_program() {
    const char* named = std::getenv("OKBC_NODE");
    return named ? named : "node";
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
import { Worker, isMainThread, parentPort, workerData } from "node:worker_threads";
const kWays = 8;
if (isMainThread) {
    const compiled = new WebAssembly.Module(readFileSync(process.argv[2]));
    const said = JSON.parse(new TextDecoder().decode(WebAssembly.Module.customSections(compiled, "okbc")[0]));
    const pages = Math.ceil(said.end / 65536) + 16;
    for (let which = 0; which < kWays; ++which) {
        const memory = new WebAssembly.Memory({ initial: pages, maximum: pages, shared: true });
        const worker = new Worker(new URL(import.meta.url), { workerData: { compiled, memory, which, stack: pages * 65536 - 16 } });
        const heard = () => new Promise((resolve, reject) => worker.once("message", resolve).once("error", reject));
        const told = [];
        for (const wait of [300, 20]) {
            told.push(await heard());
            const silence = Symbol(), ends = heard();
            const early = await Promise.race([ends, new Promise((resolve) => setTimeout(() => resolve(silence), wait))]);
            Atomics.store(new Int32Array(memory.buffer), said.stop / 4, 1);
            told.push(early === silence ? await ends : "ended by itself: " + early);
            new Uint8Array(memory.buffer).fill(0);
            worker.postMessage("again");
        }
        console.log(which, ...told);
        await worker.terminate();
    }
} else {
    const { compiled, memory, which, stack } = workerData;
    const kal = { kal_stdout: () => 1n, kal_stream_write: () => { parentPort.postMessage("begins"); return 0n; } };
    const okbc = { memory, started: new WebAssembly.Global({ value: "i32" }, 0), room: new WebAssembly.Global({ value: "i32", mutable: true }, 0x7fffffff),
        deeper: () => { throw new Error("no room"); } };
    const { exports } = new WebAssembly.Instance(compiled, { okbc, kal });
    const run = () => {
        try { exports["okbc.enter"](exports["okbc.entry"].value, BigInt(which), 0n, BigInt(stack), 0n); parentPort.postMessage("returned"); }
        catch (error) { parentPort.postMessage(error instanceof WebAssembly.RuntimeError ? error.message : String(error)); }
    };
    run();
    parentPort.on("message", () => { exports["okbc.renew"](1); run(); });
}
)";

}  // namespace

E2E Program__IsStoppedAsItComputes{"Program.IsStoppedAsItComputes", tag{"translate"}, [] {
                                       "in eight ways to go round"_test[node][clang_compiler][lld] =
                                           [] {
                                               const auto data =
                                                   std::filesystem::path{
                                                       std::source_location::current().file_name()}
                                                       .parent_path() /
                                                   "data";
                                               const auto there = temp_dir();
                                               const auto run = [&](std::vector<std::string> argv) {
                                                   return e2e::run(
                                                       {.argv = std::move(argv),
                                                        .cwd = there,
                                                        .timeout = std::chrono::minutes{2}});
                                               };
                                               const auto made =
                                                   run({"clang",
                                                        "--no-default-config",
                                                        "--target=aarch64-linux-gnu",
                                                        "-ffreestanding",
                                                        "-ffixed-x18",
                                                        "-fuse-ld=lld",
                                                        "-nostdlib",
                                                        "-O2",
                                                        "-fno-builtin",
                                                        "-mno-outline-atomics",
                                                        "-funwind-tables",
                                                        "-fPIC",
                                                        "-shared",
                                                        "-Wl,-e,_start",
                                                        "-Wl,--eh-frame-hdr",
                                                        "-o",
                                                        "cases.oke",
                                                        (data / "stop" / "cases.c").string(),
                                                        (data / "jumps" / "jump.s").string(),
                                                        (data / "stop" / "say.c").string()});
                                               expect(fatal(made.status == 0)) << made.err;
                                               std::ifstream in{there / "cases.oke",
                                                                std::ios::binary};
                                               const std::vector<char>
                                                   bytes{std::istreambuf_iterator<char>{in}, {}};
                                               const auto translated = okbc::translate(
                                                   {.image = std::as_bytes(std::span(bytes))});
                                               expect(fatal(translated.has_value()))
                                                   << (translated ? "" : translated.error().what);
                                               expect(translated->report.gaps.empty());
                                               std::ofstream{there / "cases.wasm", std::ios::binary}
                                                   .write(reinterpret_cast<const char*>(
                                                              translated->output.data()),
                                                          static_cast<std::streamsize>(
                                                              translated->output.size()));
                                               std::ofstream{there / "drive.mjs"} << kDriver;
                                               const auto ran =
                                                   run({node_program(), "drive.mjs", "cases.wasm"});
                                               std::string expected;
                                               for (int which = 0; which < 8; ++which)
                                                   expected += std::format("{} begins unreachable "
                                                                           "begins unreachable\n",
                                                                           which);
                                               expect(ran.status == 0) << ran.err;
                                               expect(ran.out == expected) << ran.out;
                                           };
                                   }};
