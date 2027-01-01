// A program that writes code as it runs and goes there (docs/spec/module.md, "Code that a program
// writes"): what it goes to is translated then, from the memory it lies in. The same program, run
// by a processor, says what is right.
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
bool succeeds(std::vector<std::string> argv) {
    const auto ran = e2e::run({.argv = std::move(argv)});
    return ran.started && ran.status == 0;
}
std::string emulator() {
    for (const std::string name : {"qemu-aarch64", "qemu-aarch64-static"})
        if (succeeds({name, "--version"}))
            return name;
    return {};
}
bool is_linux_of_aarch64() {
    const auto ran = e2e::run({.argv = {"uname", "-sm"}});
    return ran.started && ran.out.starts_with("Linux aarch64");
}
const capability node{"node", {.test = [] { return succeeds({node_program(), "--version"}); }}};
const capability clang_compiler{"clang", {.program = {"clang"}}};
const capability lld{"ld.lld", {.program = {"ld.lld"}}};
const capability
    linux_processor{"a processor of aarch64 that runs programs of Linux, or an emulator",
                    {.test = [] { return is_linux_of_aarch64() || !emulator().empty(); }}};

using Bytes = std::vector<std::byte>;
Bytes read(const std::filesystem::path& file) {
    std::ifstream in{file, std::ios::binary};
    const std::vector<char> bytes{std::istreambuf_iterator<char>{in}, {}};
    const auto view = std::as_bytes(std::span(bytes));
    return {view.begin(), view.end()};
}
void write(const std::filesystem::path& file, std::span<const std::byte> bytes) {
    std::ofstream{file, std::ios::binary}.write(reinterpret_cast<const char*>(bytes.data()),
                                                static_cast<std::streamsize>(bytes.size()));
}
Bytes module_of(okbc::Request request) {
    request.names = true;
    const auto made = okbc::translate(request);
    expect(fatal(made.has_value())) << (made ? "" : made.error().what);
    expect(made->report.gaps.empty())
        << (made->report.gaps.empty() ? "" : made->report.gaps.front().what);
    return made->output;
}

// Who translates, while the program runs: a question is a file `N.ask` with the address of the code
// in `N.code` and the one that is gone to, and its answer `N.wasm`.
void answer(const std::filesystem::path& there, const std::stop_token& over) {
    for (int next = 1; !over.stop_requested();) {
        const auto named = [&](std::string_view kind) {
            return there / std::format("{}.{}", next, kind);
        };
        if (!std::filesystem::exists(named("ask"))) {
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
            continue;
        }
        okbc::Written written;
        std::uint64_t entry = 0;
        std::ifstream{named("ask")} >> written.at >> entry;
        written.entries = {entry};
        const auto code = read(named("code"));
        write(named("made"), module_of({.image = code, .written = written}));
        std::filesystem::rename(named("made"), named("wasm"));
        ++next;
    }
}

struct Printed {
    std::string processor, translated, noted;
};
Printed both_ways(int deep, std::string_view room = {}) {
    const auto there = temp_dir();
    const auto data =
        std::filesystem::path{std::source_location::current().file_name()}.parent_path() / "data";
    const auto run = [&](std::vector<std::string> argv) {
        auto ran = e2e::run({.argv = argv, .cwd = there, .timeout = std::chrono::minutes{2}});
        expect(fatal(ran.started && ran.status == 0)) << argv.front() << ": " << ran.err;
        return ran;
    };
    const auto build = [&](std::initializer_list<std::string_view> flags,
                           std::initializer_list<std::string_view> sources) {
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
                                      "-fno-optimize-sibling-calls",
                                      "-Wl,--defsym,setjmp=my_setjmp,--defsym,longjmp=my_longjmp",
                                      std::format("-DDEEP={}", deep)};
        for (const auto each : flags)
            argv.emplace_back(each);
        for (const auto each : sources)
            argv.push_back((data / each).string());
        run(std::move(argv));
    };
    build({"-static", "-o", "native"}, {"program/native.c", "written/native.c", "written/program.c",
                                        "written/pieces.s", "jumps/jump.s"});
    build({"-fPIC", "-shared", "-fvisibility=hidden", "-Wl,-e,_start", "-Wl,-z,max-page-size=65536",
           "-Wl,--eh-frame-hdr", "-o", "program.oke"},
          {"program/image.c", "program/note.s", "written/program.c", "written/pieces.s",
           "jumps/jump.s"});
    const auto image = read(there / "program.oke");
    write(there / "program.wasm", module_of({.image = image}));
    write(there / "none.wasm", module_of({.image = {}, .written = okbc::Written{.at = 65536}}));

    const auto processor = is_linux_of_aarch64()
                               ? run({"sh", "-c", "ulimit -s 262144 && exec ./native"})
                               : run({emulator(), "-s", "268435456", "./native"});
    std::vector<std::string> driven{node_program(), (data / "written" / "drive.mjs").string(),
                                    "program.wasm", "none.wasm", "."};
    if (!room.empty())
        driven.emplace_back(room);
    const std::jthread translator{[&](const std::stop_token& over) { answer(there, over); }};
    auto translated = run(std::move(driven));
    return {processor.out, std::move(translated.out), std::move(translated.err)};
}

}  // namespace

E2E Code__IsWrittenAsTheProgramRuns{"Code.IsWrittenAsTheProgramRuns", tag{"translate"}, [] {
                                        "what is written is called, calls back, and is left; a place is written anew"_test
                                            [clang_compiler][lld][linux_processor][node] = [] {
                                                const auto printed = both_ways(20);
                                                expect(
                                                    fatal(printed.processor.contains("answers 43")))
                                                    << printed.processor;
                                                expect(printed.translated == printed.processor)
                                                    << printed.translated
                                                    << "\nand the processor:\n"
                                                    << printed.processor << printed.noted;
                                            };
                                        "calls deeper than an engine stack go on elsewhere"_test
                                            [clang_compiler][lld][linux_processor][node] = [] {
                                                const auto printed = both_ways(40'000, "65536");
                                                expect(printed.translated == printed.processor)
                                                    << printed.translated
                                                    << "\nand the processor:\n"
                                                    << printed.processor;
                                                expect(!printed.noted.contains("handed on 0,"))
                                                    << printed.noted;
                                            };
                                    }};
