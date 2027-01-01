// One image comes out as the same bytes whatever the number of threads, and from two builds of
// okbc. The other build is a command named in
// OKBC_OTHER: one made by another compiler (`mcpp build --toolchain llvm@…`), or okbc itself
// translated and run by a runner. Without it the case is skipped.
import std;
import mcpplibs.mtest;
import mcpplibs.mtest.e2e;
import okbc;

using namespace mcpplibs::mtest;

namespace {

std::string other() {
    const char* named = std::getenv("OKBC_OTHER");
    return named ? named : "";
}
const capability another{"another build of okbc (OKBC_OTHER)",
                         {.test = [] { return !other().empty(); }}};

std::vector<char> zlib() {
    const auto image =
        std::filesystem::path{std::source_location::current().file_name()}.parent_path() / "data" /
        "libz.so.1.4";
    std::ifstream in{image, std::ios::binary};
    return {std::istreambuf_iterator<char>{in}, {}};
}

}  // namespace

E2E Output__IsTheSameFromAnyNumberOfThreads{"Output.IsTheSameFromAnyNumberOfThreads",
                                            tag{"translate"}, [] {
                                                "zlib, on one thread, two and seven"_test = [] {
                                                    const auto bytes = zlib();
                                                    expect(fatal(!bytes.empty()));
                                                    const auto one = okbc::translate(
                                                        {.image = std::as_bytes(std::span(bytes)),
                                                         .names = true,
                                                         .threads = 1});
                                                    expect(fatal(one.has_value()))
                                                        << (one ? "" : one.error().what);
                                                    for (const std::uint32_t threads : {2u, 7u}) {
                                                        const auto many =
                                                            okbc::translate({.image = std::as_bytes(
                                                                                 std::span(bytes)),
                                                                             .names = true,
                                                                             .threads = threads});
                                                        expect(fatal(many.has_value()))
                                                            << (many ? "" : many.error().what);
                                                        expect(many->output == one->output)
                                                            << threads
                                                            << " threads write other bytes";
                                                    }
                                                };
                                            }};

// The bytes an image comes out as belong to the number of the translation: a module that is kept is
// found by it. Where this case fails, raise `okbc::kTranslation' and put the new name of the bytes
// here.
E2E Output__IsThatOfItsNumber{"Output.IsThatOfItsNumber", tag{"translate"}, [] {
                                  "zlib"_test = [] {
                                      const auto bytes = zlib();
                                      expect(fatal(!bytes.empty()));
                                      const auto made = okbc::translate(
                                          {.image = std::as_bytes(std::span(bytes))});
                                      expect(fatal(made.has_value()));
                                      expect(okbc::kTranslation == 2u);
                                      expect(okbc::key(made->output) ==
                                             "1ef7ee6092c9cca5ac692ab13629b2b250acd9bdfd366baeb542a"
                                             "48af92fc8d9-wasm32-2")
                                          << okbc::key(made->output);
                                      expect(okbc::key(std::as_bytes(std::span(bytes))) ==
                                             "0ad1835b2abd14d0297d4ef0694460bc06ed964478a166a698c10"
                                             "608b2b2abbb-wasm32-2");
                                  };
                              }};

E2E Output__IsTheSameFromAnotherBuild{"Output.IsTheSameFromAnotherBuild", tag{"translate"}, [] {
                                          "zlib, translated by both"_test[another] = [] {
                                              const auto image =
                                                  std::filesystem::path{
                                                      std::source_location::current().file_name()}
                                                      .parent_path() /
                                                  "data" / "libz.so.1.4";
                                              std::ifstream in{image, std::ios::binary};
                                              const std::vector<char>
                                                  bytes{std::istreambuf_iterator<char>{in}, {}};
                                              const auto made = okbc::translate(
                                                  {.image = std::as_bytes(std::span(bytes))});
                                              expect(fatal(made.has_value()))
                                                  << (made ? "" : made.error().what);

                                              const auto there = temp_dir();
                                              const auto ran =
                                                  e2e::run({.argv = {other(), image.string(), "-o",
                                                                     "other.wasm"},
                                                            .cwd = there,
                                                            .timeout = std::chrono::minutes{2}});
                                              expect(fatal(e2e::succeeded(ran)));
                                              std::ifstream out{there / "other.wasm",
                                                                std::ios::binary};
                                              const std::vector<char>
                                                  theirs{std::istreambuf_iterator<char>{out}, {}};
                                              const std::string_view
                                                  mine{reinterpret_cast<const char*>(
                                                           made->output.data()),
                                                       made->output.size()};
                                              const auto [first, second] =
                                                  std::ranges::mismatch(mine, theirs);
                                              expect(mine.size() == theirs.size() &&
                                                     first == mine.end())
                                                  << mine.size() << " and " << theirs.size()
                                                  << " bytes, differing from byte "
                                                  << first - mine.begin();
                                          };
                                      }};
