// What the library refuses, and how it says so: bytes that are no image, and code that lies
// nowhere.
import std;
import mcpplibs.mtest;
import okbc;

using namespace mcpplibs::mtest;

UTest Translate__WhatIsNoImageIsRefused{"Translate.WhatIsNoImageIsRefused", tag{"translate"}, [] {
                                            const std::string text = "not an image";
                                            const auto made = okbc::translate(
                                                {.image = std::as_bytes(std::span(text))});
                                            expect(fatal(!made.has_value()));
                                            expect(!made.error().what.empty())
                                                << "the reason is said";
                                            const auto empty = okbc::translate({.image = {}});
                                            expect(!empty.has_value());
                                        }};

UTest
    Translate__WrittenCodeIsWhatItsEntriesLeadTo{"Translate.WrittenCodeIsWhatItsEntriesLeadTo",
                                                 tag{"translate"}, [] {
                                                     // At 0x20010: x0 and 5 by a function that lies
                                                     // behind words that are no code.
                                                     const std::array<std::uint32_t, 8>
                                                         words{0x14000004,  // b .+16
                                                               0xffffffff,
                                                               0xffffffff,  //
                                                               0xffffffff,  //
                                                               0x91001400,
                                                               0xd65f03c0,  // add x0, x0, #5; ret
                                                               0x91000400,
                                                               0xd65f03c0};  // gone to by nobody
                                                     const auto made =
                                                         [&](std::uint64_t at,
                                                             std::vector<std::uint64_t> entries) {
                                                             return okbc::translate(
                                                                 {.image = std::as_bytes(
                                                                      std::span(words)),
                                                                  .written =
                                                                      okbc::Written{at,
                                                                                    std::move(
                                                                                        entries)},
                                                                  .target = okbc::Target::okir});
                                                         };
                                                     const auto good = made(0x20010, {0x20010});
                                                     expect(fatal(good.has_value()))
                                                         << (good ? "" : good.error().what);
                                                     expect(good->report.functions == 1u &&
                                                            good->report.gaps.empty());
                                                     const std::string
                                                         text{reinterpret_cast<const char*>(
                                                                  good->output.data()),
                                                              good->output.size()};
                                                     expect(text.contains("0x20010 (") &&
                                                            !text.contains("0x20028 ("))
                                                         << text;
                                                     const auto both =
                                                         made(0x20010, {0x20010, 0x20028});
                                                     expect(fatal(both.has_value()))
                                                         << (both ? "" : both.error().what);
                                                     expect(both->report.functions == 2u);
                                                     // Of no entry: a module that has nothing.
                                                     const auto none = made(0x20010, {});
                                                     expect(fatal(none.has_value()))
                                                         << (none ? "" : none.error().what);
                                                     expect(none->report.functions == 0u);
                                                     for (
                                                         const auto& [at, entry, said] :
                                                         {std::
                                                              tuple{0x20011ull, 0x20011ull,
                                                                    "does not lie at this address"},
                                                          std::
                                                              tuple{0x10ull, 0x10ull,
                                                                    "does not lie at this address"},
                                                          std::
                                                              tuple{0x7ffffff0ull, 0x7ffffff0ull,
                                                                    "does not lie at this address"},
                                                          std::tuple{0x20010ull, 0x20012ull,
                                                                     "no instruction"},
                                                          std::tuple{0x20010ull, 0x2000cull,
                                                                     "no instruction"},
                                                          std::tuple{0x20010ull, 0x20030ull,
                                                                     "no instruction"}}) {
                                                         const auto refused = made(at, {entry});
                                                         expect(fatal(!refused.has_value()))
                                                             << at << " " << entry;
                                                         expect(refused.error().what.contains(said))
                                                             << refused.error().what;
                                                     }
                                                 }};
