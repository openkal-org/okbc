// What the command says on its error stream: one line by default, the places where asked, nothing
// where told to be quiet and all is well, and the reason whatever it was told where nothing is
// written.
import std;
import mcpplibs.mtest;
import mcpplibs.mtest.e2e;

using namespace mcpplibs::mtest;

namespace {

const capability clang_compiler{"clang", {.program = {"clang"}}};
const capability lld{"ld.lld", {.program = {"ld.lld"}}};

std::size_t lines(std::string_view text) {
    return static_cast<std::size_t>(std::ranges::count(text, '\n'));
}

}  // namespace

E2E Command__SaysWhatItDid{"Command.SaysWhatItDid", tag{"command"}, [] {
                               "of places that only an absent extension reaches"_test
                                   [clang_compiler][lld] = [] {
                                       const auto source =
                                           std::filesystem::path{
                                               std::source_location::current().file_name()}
                                               .parent_path() /
                                           "data" / "said.c";
                                       const auto there = temp_dir();
                                       const auto run = [&](std::vector<std::string> argv) {
                                           return e2e::run({.argv = std::move(argv),
                                                            .cwd = there,
                                                            .timeout = std::chrono::minutes{2}});
                                       };
                                       const auto made =
                                           run({"clang", "--no-default-config",
                                                "--target=aarch64-linux-gnu", "-ffreestanding",
                                                "-fuse-ld=lld", "-nostdlib", "-O2",
                                                "-funwind-tables", "-fPIC", "-shared",
                                                "-Wl,-e,_start", "-Wl,--eh-frame-hdr", "-o",
                                                "said.so", source.string()});
                                       expect(fatal(made.status == 0)) << made.err;
                                       const auto okbc = e2e::program("okbc");

                                       const auto said = run({okbc, "said.so", "-o", "said.wasm"});
                                       expect(fatal(said.status == 0)) << said.err;
                                       expect(lines(said.err) == 1u) << said.err;
                                       expect(said.err.contains(
                                           "1 more of extensions that are absent"))
                                           << said.err;

                                       const auto listed =
                                           run({okbc, "said.so", "-o", "said.wasm", "--places"});
                                       expect(listed.status == 0) << listed.err;
                                       expect(lines(listed.err) == 2u) << listed.err;
                                       expect(listed.err.contains(
                                           "a trap, reached only with an extension that is absent"))
                                           << listed.err;

                                       const auto quiet =
                                           run({okbc, "said.so", "-o", "quiet.wasm", "--quiet"});
                                       expect(quiet.status == 0) << quiet.err;
                                       expect(quiet.err.empty()) << quiet.err;
                                       expect(quiet.out.empty()) << quiet.out;
                                       expect(std::filesystem::file_size(there / "quiet.wasm") >
                                              8u);

                                       const auto refused = run(
                                           {okbc, "no-such-image", "-o", "none.wasm", "--quiet"});
                                       expect(refused.status != 0);
                                       expect(refused.err.contains("cannot be read"))
                                           << refused.err;
                                   };

                               "by what name a module is kept"_test = [] {
                                   const auto there = temp_dir();
                                   const auto run = [&](std::vector<std::string> argv) {
                                       return e2e::run({.argv = std::move(argv),
                                                        .cwd = there,
                                                        .timeout = std::chrono::minutes{2}});
                                   };
                                   std::ofstream{there / "an.oke", std::ios::binary}
                                       << "\x7f"
                                          "ELF and more";
                                   std::ofstream{there / "an.okb", std::ios::binary}
                                       << "PK\x03\x04";
                                   const auto okbc = e2e::program("okbc");
                                   const auto alone = run({okbc, "--key", "an.oke"});
                                   expect(alone.status == 0) << alone.err;
                                   expect(alone.out.starts_with("34e64978") &&
                                          alone.out.contains("-wasm32-"))
                                       << alone.out;
                                   expect(lines(alone.out) == 1u && alone.err.empty())
                                       << alone.out << alone.err;
                                   const auto with =
                                       run({okbc, "--key", "an.oke", "--with", "an.oke"});
                                   expect(with.status == 0 && with.out != alone.out) << with.out;
                                   const auto refused = run({okbc, "--key", "an.okb"});
                                   expect(refused.status != 0 && refused.out.empty())
                                       << refused.out;
                                   expect(refused.err.contains("is not an image")) << refused.err;
                               };

                               "of places that hold the output back"_test[clang_compiler][lld] =
                                   [] {
                                       const auto source =
                                           std::filesystem::path{
                                               std::source_location::current().file_name()}
                                               .parent_path() /
                                           "data" / "missing.c";
                                       const auto there = temp_dir();
                                       const auto run = [&](std::vector<std::string> argv) {
                                           return e2e::run({.argv = std::move(argv),
                                                            .cwd = there,
                                                            .timeout = std::chrono::minutes{2}});
                                       };
                                       const auto made =
                                           run({"clang", "--no-default-config",
                                                "--target=aarch64-linux-gnu", "-ffreestanding",
                                                "-fuse-ld=lld", "-nostdlib", "-O2",
                                                "-funwind-tables", "-fPIC", "-shared",
                                                "-Wl,-e,_start", "-Wl,--eh-frame-hdr", "-o",
                                                "missing.so", source.string()});
                                       expect(fatal(made.status == 0)) << made.err;
                                       const auto okbc = e2e::program("okbc");

                                       const auto held = run(
                                           {okbc, "missing.so", "-o", "missing.wasm", "--quiet"});
                                       expect(held.status != 0);
                                       expect(held.err.contains("okbc: not translated: "))
                                           << held.err;
                                       expect(held.err.contains("nothing written")) << held.err;
                                       expect(!std::filesystem::exists(there / "missing.wasm"));

                                       const auto partial = run(
                                           {okbc, "missing.so", "-o", "missing.wasm", "--partial"});
                                       expect(partial.status == 0) << partial.err;
                                       expect(partial.err.contains("1 places not translated"))
                                           << partial.err;
                                       expect(std::filesystem::exists(there / "missing.wasm"));
                                   };
                           }};
