// A library that a program opens as it runs (docs/spec/module.md, "A library that is opened"): each
// is translated by itself, and the two go together in the program's memory as they do in a process.
// The same sources, linked into one program of Linux, say what is right.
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

std::filesystem::path data() {
    return std::filesystem::path{std::source_location::current().file_name()}.parent_path() /
           "data";
}

// The module of the image `file`, beside it.
void translate(const std::filesystem::path& file) {
    std::ifstream in{file, std::ios::binary};
    const std::vector<char> bytes{std::istreambuf_iterator<char>{in}, {}};
    const auto made = okbc::translate({.image = std::as_bytes(std::span(bytes)), .names = true});
    expect(fatal(made.has_value())) << (made ? "" : made.error().what);
    expect(made->report.gaps.empty()) << made->report.gaps.size() << " places are not translated";
    std::ofstream{std::filesystem::path{file}.replace_extension("wasm"), std::ios::binary}
        .write(reinterpret_cast<const char*>(made->output.data()),
               static_cast<std::streamsize>(made->output.size()));
}

// The program and the library it opens, calling each other `deep` levels, with so much `room` of an
// engine stack where that is said: what they print, and what the driver says of the way. `noted`
// says which of the two images tell where a thread's variables are: a module has a word for that.
struct Printed {
    std::string processor, translated, noted;
};
struct Noted {
    bool program{false}, library{false};
};
Printed both_ways(int deep, std::string_view room = {}, Noted noted = {}) {
    const auto there = temp_dir();
    const auto run = [&](std::vector<std::string> argv) {
        auto ran = e2e::run({.argv = argv, .cwd = there, .timeout = std::chrono::minutes{2}});
        expect(fatal(ran.started && ran.status == 0)) << argv.front() << ": " << ran.err;
        return ran;
    };
    const auto build = [&](std::initializer_list<std::string_view> flags,
                           std::initializer_list<std::string_view> sources, bool is_noted = false) {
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
                                      "-mno-outline-atomics",
                                      "-mbranch-protection=bti",
                                      "-fno-optimize-sibling-calls",
                                      std::format("-DDEEP={}", deep)};
        if (is_noted)
            argv.insert(argv.end(), {"-DNOTED", "-Wl,--section-start=.area=0x200000"});
        for (const auto each : flags)
            argv.emplace_back(each);
        for (const auto each : sources)
            argv.push_back((data() / each).string());
        run(std::move(argv));
    };
    // jump.s has them under names that are not the C library's.
    constexpr std::string_view kSetjmp =
        "-Wl,--defsym,setjmp=my_setjmp,--defsym,longjmp=my_longjmp";
    build({"-static", kSetjmp, "-o", "native"},
          {"program/native.c", "opened/native.c", "opened/program.c", "opened/library.c",
           "opened/library.s", "jumps/jump.s"});
    build({"-fPIC", "-shared", "-fvisibility=hidden", kSetjmp, "-Wl,-e,_start",
           "-Wl,-z,max-page-size=65536", "-Wl,--eh-frame-hdr", "-o", "program.oke"},
          {"program/image.c", "program/note.s", "opened/program.c", "jumps/jump.s"}, noted.program);
    build({"-fPIC", "-shared", "-Wl,-soname,library.okso", "-Wl,-z,max-page-size=65536",
           "-Wl,--eh-frame-hdr", "-o", "library.okso"},
          {"program/note.s", "opened/library.c", "opened/library.s"}, noted.library);
    translate(there / "program.oke"), translate(there / "library.okso");

    const auto processor = is_linux_of_aarch64()
                               ? run({"sh", "-c", "ulimit -s 262144 && exec ./native"})
                               : run({emulator(), "-s", "268435456", "./native"});
    std::vector<std::string> driven{node_program(), (data() / "opened" / "drive.mjs").string(),
                                    "program.wasm", "library.wasm"};
    if (!room.empty())
        driven.emplace_back(room);
    auto translated = run(std::move(driven));
    return {processor.out, std::move(translated.out), std::move(translated.err)};
}

}  // namespace

E2E Library__IsOpenedAsTheProgramRuns{"Library.IsOpenedAsTheProgramRuns", tag{"translate"}, [] {
                                          "calls, data and jumps go both ways, and a copy of the program has the library"_test
                                              [clang_compiler][lld][linux_processor][node] = [] {
                                                  const auto printed = both_ways(20);
                                                  expect(fatal(printed.processor.contains(
                                                      "child, in the library")))
                                                      << printed.processor;
                                                  expect(printed.translated == printed.processor)
                                                      << printed.translated
                                                      << "\nand the processor:\n"
                                                      << printed.processor;
                                                  // Once for the program, and once for its copy,
                                                  // which is asked for it as it calls.
                                                  expect(
                                                      printed.noted.contains("came to a thread 2"))
                                                      << printed.noted;
                                              };

                                          "calls deeper than an engine stack go on elsewhere, in either"_test
                                              [clang_compiler][lld][linux_processor][node] = [] {
                                                  for (const auto noted :
                                                       {Noted{}, Noted{.program = true},
                                                        Noted{.library = true},
                                                        Noted{true, true}}) {
                                                      const auto printed =
                                                          both_ways(60'000, "65536", noted);
                                                      expect(printed.translated ==
                                                             printed.processor)
                                                          << printed.translated
                                                          << "\nand the processor:\n"
                                                          << printed.processor;
                                                      expect(
                                                          !printed.noted.contains("handed on 0,"))
                                                          << printed.noted;
                                                  }
                                              };
                                      }};
