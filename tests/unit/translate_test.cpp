// What the library refuses, and how it says so: bytes that are no image, and a part of one, which
// it does not do yet.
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

UTest Translate__APartIsNotTranslatedYet{"Translate.APartIsNotTranslatedYet", tag{"translate"}, [] {
                                             const std::string text = "not an image";
                                             const auto made = okbc::translate(
                                                 {.image = std::as_bytes(std::span(text)),
                                                  .part = okbc::Range{0x1000, 0x2000}});
                                             expect(fatal(!made.has_value()));
                                             expect(made.error().what.contains("not supported"))
                                                 << made.error().what;
                                         }};
