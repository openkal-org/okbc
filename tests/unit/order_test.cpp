// The order of operations follows from what a function computes: the same function written in two
// orders, as two compilers of okbc make it, comes to one; what writes keeps its place among what
// reads.
import std;
import mcpplibs.mtest;
import okbc.ir;

using namespace mcpplibs::mtest;
using namespace okbc;

namespace {

constexpr std::string_view kOne = R"(signature 0 (i64, i64) -> (i64)
func @f 0x100 (i64, i64) -> (i64) {
b0(%0: i64, %1: i64):
    %2 = const i64 1
    %3 = const i64 2
    %4 = load i64 8 %0 + 0
    %5 = load i64 8 %1 + 0
    %6 = add i64 %4, %2
    %7 = add i64 %5, %3
    store i64 8 %0 + 0, %7
    %8 = load i64 8 %0 + 0
    %9 = sub i64 %6, %8
    give %9
}
)";

constexpr std::string_view kOther = R"(signature 0 (i64, i64) -> (i64)
func @f 0x100 (i64, i64) -> (i64) {
b0(%0: i64, %1: i64):
    %2 = load i64 8 %1 + 0
    %3 = const i64 2
    %4 = add i64 %2, %3
    %5 = load i64 8 %0 + 0
    %6 = const i64 1
    %7 = add i64 %5, %6
    store i64 8 %0 + 0, %4
    %8 = load i64 8 %0 + 0
    %9 = sub i64 %7, %8
    give %9
}
)";

std::string ordered(std::string_view text) {
    auto read = ir::parse(text);
    if (!read)
        return read.error().what;
    for (auto& function : read->functions)
        ir::canonical(function);
    if (const auto wrong = ir::verify(*read); !wrong.empty())
        return wrong.front().what;
    return ir::print(*read);
}

std::uint64_t result(std::string_view text) {
    auto read = ir::parse(text);
    if (!read)
        return 0;
    for (auto& function : read->functions)
        ir::canonical(function);
    std::vector<std::byte> memory(64);
    memory[16] = std::byte{40}, memory[24] = std::byte{7};
    ir::Machine machine{.memory = memory};
    const std::array<ir::Word, 2> arguments{ir::Word{16}, ir::Word{24}};
    const auto out = ir::run(*read, 0, arguments, machine);
    return out ? out->front().low : 0;
}

}  // namespace

UTest Order__TwoWritingsOfOneFunctionComeToOne{"Order.TwoWritingsOfOneFunctionComeToOne", tag{"ir"},
                                               [] {
                                                   expect(ordered(kOne) == ordered(kOther))
                                                       << ordered(kOne) << "\nand\n"
                                                       << ordered(kOther);
                                                   expect(ordered(ordered(kOne)) == ordered(kOne))
                                                       << "ordering what is ordered leaves it";
                                                   expect(result(kOne) == 41u - 9u)
                                                       << "the load after the store reads what was "
                                                          "stored: "
                                                       << result(kOne);
                                                   expect(result(kOther) == result(kOne));
                                               }};
