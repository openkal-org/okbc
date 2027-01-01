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
    Translate__WrittenCodeIsWhatItsEntryLeadsTo{"Translate.WrittenCodeIsWhatItsEntryLeadsTo",
                                                tag{"translate"}, [] {
                                                    // On over words that are no code, and a part of
                                                    // its own called within.
                                                    const std::array<std::uint32_t, 10>
                                                        words{0x14000004, 0xffffffff, 0xffffffff,
                                                              0xffffffff, 0xaa1e03e9, 0x94000002,
                                                              0xd61f0120, 0x91001400, 0xd65f03c0,
                                                              0xd4200000};
                                                    // b .+16; …; mov x9, x30; bl .+8; br x9; add
                                                    // x0, x0, #5; ret; brk, gone to by nobody
                                                    const auto made =
                                                        [&](std::uint64_t at,
                                                            std::optional<std::uint64_t> entry) {
                                                            const okbc::Request
                                                                request{.image = std::as_bytes(
                                                                            std::span(words)),
                                                                        .written =
                                                                            okbc::Written{at,
                                                                                          entry},
                                                                        .target =
                                                                            okbc::Target::okir};
                                                            return okbc::translate(request);
                                                        };
                                                    const auto good = made(0x20010, 0x20010);
                                                    expect(fatal(good.has_value()))
                                                        << (good ? "" : good.error().what);
                                                    expect(good->report.functions == 1u &&
                                                           good->report.gaps.empty());
                                                    const std::string
                                                        text{reinterpret_cast<const char*>(
                                                                 good->output.data()),
                                                             good->output.size()};
                                                    expect(text.contains("0x20010 (") &&
                                                           text.contains("0x2002c"))
                                                        << text;
                                                    const auto within = made(0x20010, 0x2002c);
                                                    expect(fatal(within.has_value()))
                                                        << (within ? "" : within.error().what);
                                                    expect(within->report.functions == 1u);
                                                    // Of no entry: a module that has nothing.
                                                    const auto none = made(0x20010, {});
                                                    expect(fatal(none.has_value()))
                                                        << (none ? "" : none.error().what);
                                                    expect(none->report.functions == 0u);
                                                    for (
                                                        const auto& [at, entry, said] :
                                                        {std::tuple{0x20011ull, 0x20011ull,
                                                                    "does not lie at this address"},
                                                         std::tuple{0x10ull, 0x10ull,
                                                                    "does not lie at this address"},
                                                         std::tuple{0x7ffffff0ull, 0x7ffffff0ull,
                                                                    "does not lie at this address"},
                                                         std::tuple{0x20010ull, 0x20012ull,
                                                                    "no instruction"},
                                                         std::tuple{0x20010ull, 0x2000cull,
                                                                    "no instruction"},
                                                         std::tuple{0x20010ull, 0x20038ull,
                                                                    "no instruction"}}) {
                                                        const auto refused = made(at, entry);
                                                        expect(fatal(!refused.has_value()))
                                                            << at << " " << entry;
                                                        expect(refused.error().what.contains(said))
                                                            << refused.error().what;
                                                    }
                                                }};
