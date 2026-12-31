// A vector word written with what it holds already says nothing and goes; one written with
// something else, or after a call that may have changed it, stays.
import std;
import mcpplibs.mtest;
import okbc.ir;
import okbc.pass;

using namespace mcpplibs::mtest;
using namespace okbc;

namespace {

constexpr std::string_view kCalls = R"(signature 0 (i64) -> (i64)
func @f 0x100 (i64) -> (i64) {
b0(%0: i64):
    %1 = slot.get v128 1
    slot.set v128 %1, 1
    %2 = call @g(%0)
    %3 = slot.get v128 1
    slot.set v128 %3, 1
    %4 = call @g(%2)
    slot.set v128 %1, 1
    %5 = call @g(%4)
    %6 = slot.get v128 2
    %7 = const i32 0
    %8 = eq i32 %7, %7
    branch %8 b1(%6), b2()
b1(%9: v128):
    slot.set v128 %9, 2
    %10 = call @g(%5)
    give %10
b2():
    slot.set v128 %3, 2
    %11 = call @g(%5)
    give %11
}
func @g 0x200 (i64) -> (i64) {
b0(%0: i64):
    give %0
}
)";

}  // namespace

UTest Words__WhatIsHeldIsNotWrittenAgain{"Words.WhatIsHeldIsNotWrittenAgain", tag{"pass"}, [] {
                                             auto read = ir::parse(kCalls);
                                             expect(fatal(read.has_value()))
                                                 << (read ? "" : read.error().what);
                                             pass::skip_held(read->functions[0]);
                                             expect(ir::verify(*read).empty());
                                             const auto text = ir::print(*read);
                                             std::size_t written = 0;
                                             for (auto at = text.find("slot.set v128");
                                                  at != std::string::npos;
                                                  at = text.find("slot.set v128", at + 1))
                                                 ++written;
                                             // Left: %1 after the second call (the word holds what
                                             // that call left), and %3 to word 2 (which holds %6).
                                             expect(written == 2uz) << text;
                                             expect(text.contains("slot.set v128 %1, 1")) << text;
                                             expect(text.contains("slot.set v128 %3, 2")) << text;
                                         }};
