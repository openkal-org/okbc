// A function of any shape is written on the stack a thread has: thousands of ways that come
// together again, one after another or all at the end, are no calls within calls.
import std;
import mcpplibs.mtest;
import okbc.ir;
import okbc.wasm;

using namespace mcpplibs::mtest;
using namespace okbc;

namespace {

constexpr std::uint32_t kWays = 50'000;
constexpr std::string_view kHead = "signature 0 (i64, i64) -> (i64)\n"
                                   "func @f 0x100 (i64, i64) -> (i64) {\n"
                                   "b0(%0: i64, %1: i64):\n"
                                   "    %2 = const i64 0\n"
                                   "    %3 = eq i32 %0, %2\n";

// if (x) store; if (x) store; ...
std::string one_after_another() {
    std::string text{kHead};
    for (std::uint32_t way = 0; way < kWays; ++way)
        text += std::format("    branch %3 b{}(), b{}()\nb{}():\n    store i64 8 %1 + 0, %0\n"
                            "    jump b{}()\nb{}():\n",
                            2 * way + 1, 2 * way + 2, 2 * way + 1, 2 * way + 2, 2 * way + 2);
    return text + "    give %0\n}\n";
}

// if (x) goto last; if (y) goto the one before it; ...: every end is within reach of the first
// block.
std::string all_at_the_end() {
    std::string text{kHead};
    for (std::uint32_t way = 0; way < kWays; ++way)
        text +=
            std::format("    branch %3 b{}(), b{}()\nb{}():\n", 2 * kWays - way, way + 1, way + 1);
    text += std::format("    jump b{}()\n", kWays + 1);
    for (std::uint32_t way = 1; way < kWays; ++way)
        text += std::format("b{}():\n    store i64 8 %1 + 0, %0\n    jump b{}()\n", kWays + way,
                            kWays + way + 1);
    return text + std::format("b{}():\n    give %0\n}}\n", 2 * kWays);
}

std::string written(const std::string& text) {
    auto read = ir::parse(text);
    if (!read)
        return read.error().what;
    std::string out;
    std::thread{[&] {
        const auto made = wasm::write(*read, {});
        out = made ? "" : made.error().what;
    }}.join();
    return out;
}

}  // namespace

UTest Deep__WaysThatFollowOneAnother{"Deep.WaysThatFollowOneAnother", tag{"wasm"}, [] {
                                         expect(eq(written(one_after_another()), std::string{}));
                                     }};

UTest Deep__WaysThatEndTogether{"Deep.WaysThatEndTogether", tag{"wasm"},
                                [] { expect(eq(written(all_at_the_end()), std::string{})); }};
