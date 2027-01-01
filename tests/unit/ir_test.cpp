// okir: what is written is read back as it was, what does not hold is found, and what is run does
// what docs/spec/okir.md says.
import std;
import mcpplibs.mtest;
import okbc.ir;

using namespace mcpplibs::mtest;
using namespace okbc;

namespace {

// Adds up the bytes of a buffer, and calls what is given for each odd one.
constexpr std::string_view kSum = R"(signature 0 (i32) -> (i32)
import @tell (i32) -> ()
data 0x20 "0102030405"
callable 0x500 @half
func @sum 0x400 (i64, i64) -> (i64, i32) {
b0(%0: i64, %1: i64):
    %2 = const i32 0                             ; 0x400
    %3 = const i64 0
    jump b1(%0, %2, %3)                          ; 0x408
b1(%4: i64, %5: i32, %6: i64):
    %7 = lt.u i32 %6, %1
    branch %7 b2(), b4()
b2():
    %8 = add i64 %4, %6
    %9 = load i32 1 %8 + 0                       ; 0x410
    %10 = add i32 %5, %9
    %11 = const i64 1
    %12 = add i64 %6, %11
    %13 = bits.u i32 %9, 0, 1
    branch %13 b3(), b1(%4, %10, %12)
b3():
    call @tell(%9)
    jump b1(%4, %10, %12)
b4():
    %14 = place i64 1280
    %15 = call.indirect 0 %14(%5)
    %16 = extend.u i64 %5, 32
    give %16, %15                                ; 0x440
}
func @half 0x500 (i32) -> (i32) {
b0(%0: i32):
    %1 = const i32 1
    %2 = shr.u i32 %0, %1                        ; 0x504
    give %2
}
)";

std::string told(const std::expected<ir::Module, ir::Problem>& read) {
    return read ? "" : read.error().what;
}
std::string told(const std::vector<ir::Problem>& problems) {
    std::string out;
    for (const auto& each : problems)
        out += std::format("{} {:#x}: {}\n", each.function, each.address, each.what);
    return out;
}

// One operation on constants, as a program of its own.
std::expected<ir::Bits, std::string> done(ir::Op op, ir::Type type, ir::Type of,
                                          std::vector<ir::Bits> operands,
                                          std::int64_t immediate = 0, std::uint8_t extra = 0) {
    ir::Builder build{"one", {.takes = {}, .gives = {type}}};
    std::vector<ir::Value> values;
    for (const auto each : operands)
        values.push_back(build.constant(of, static_cast<std::int64_t>(each)));
    ir::Value result{};
    if (values.size() == 1)
        result = build.make(op, type, {values[0]}, immediate, extra);
    else
        result = build.make(op, type, {values[0], values[1]}, immediate, extra);
    build.give(std::array{result});
    ir::Module program;
    program.functions.push_back(std::move(build).finish());
    if (const auto wrong = ir::verify(program); !wrong.empty())
        return std::unexpected(wrong.front().what);
    ir::Machine machine;
    const auto out = ir::run(program, 0, {}, machine);
    if (!out)
        return std::unexpected(out.error().what);
    return out->front().low;
}

}  // namespace

UTest Ir__WhatIsWrittenIsReadBack{"Ir.WhatIsWrittenIsReadBack", tag{"ir"}, [] {
                                      const auto read = ir::parse(kSum);
                                      expect(fatal(read.has_value())) << told(read);
                                      expect(ir::verify(*read).empty()) << told(ir::verify(*read));
                                      expect(ir::print(*read) == kSum) << ir::print(*read);
                                  }};

UTest Ir__AProgramRuns{"Ir.AProgramRuns", tag{"ir"}, [] {
                           const auto read = ir::parse(kSum);
                           expect(fatal(read.has_value())) << told(read);
                           std::vector<std::byte> memory(256);
                           std::ranges::copy(read->data[0].bytes, memory.begin() + 0x20);
                           std::vector<ir::Word> heard;
                           ir::Machine machine{.memory = memory};
                           machine.imports = [&](const ir::Import& imported,
                                                 std::span<const ir::Word> arguments, ir::Machine&)
                               -> std::expected<std::vector<ir::Word>, std::string> {
                               if (imported.name != "tell")
                                   return std::unexpected("unknown");
                               heard.push_back(arguments[0]);
                               return std::vector<ir::Word>{};
                           };
                           const auto out =
                               ir::run(*read, 0, std::array<ir::Word, 2>{0x20, 5}, machine);
                           expect(fatal(out.has_value())) << out.error().what;
                           expect(*out == std::vector<ir::Word>{15, 7});
                           expect(heard == std::vector<ir::Word>{1, 3, 5});
                           // Past the memory it stops, and says at which instruction.
                           const auto past =
                               ir::run(*read, 0, std::array<ir::Word, 2>{254, 5}, machine);
                           expect(fatal(!past.has_value()));
                           expect(past.error().address == 0x410u && past.error().function == "sum")
                               << past.error().what;
                       }};

UTest Ir__WhatDoesNotHoldIsFound{
    "Ir.WhatDoesNotHoldIsFound", tag{"ir"}, [] {
        // Each is a body that breaks one rule, and a word of what is said of it.
        constexpr std::array<std::pair<std::string_view, std::string_view>, 13> broken{{
            {"b0(%0: i32, %1: i64):\n %2 = add i32 %0, %3\n %3 = const i32 1\n give %2\n",
             "before it is given"},
            {"b0(%0: i32, %1: i64):\n %2 = add i32 %0, %1\n give %2\n", "two integers"},
            {"b0(%0: i32, %1: i64):\n branch %0 b1(), b2()\nb1():\n %2 = const i32 1\n jump "
             "b2()\nb2():\n give %2\n",
             "not given on every way"},
            {"b0(%0: i32, %1: i64):\n give %1\n", "not what the function gives"},
            {"b0(%0: i32, %1: i64):\n jump b1(%1)\nb1(%2: i32):\n give %2\n",
             "not given what it takes"},
            {"b0(%0: i32, %1: i64):\n jump b4()\n", "not there"},
            {"b0(%0: i32, %1: i64):\n none\n", "does not end"},
            {"b0(%0: i32, %1: i64):\n %2 = load i32 8 %1 + 0\n give %2\n", "how many bytes"},
            {"b0(%0: i32, %1: i64):\n branch %1 b1(), b1()\nb1():\n give %0\n", "asks an i32"},
            {"b0(%0: i32, %1: i64):\n %2 = bits.u i32 %0, 30, 4\n give %2\n", "a run of bits"},
            {"b0(%0: i32):\n give %0\n", "does not take what the function takes"},
            {"b0(%0: i32, %1: i64):\n %2 = extend.u i32 %1, 8\n give %2\n", "no wider"},
            {"b0(%0: i32, %1: i64):\n jump b1()\nb1():\n jump b0(%0, %1)\n",
             "where the function begins"},
        }};
        for (const auto& [body, says] : broken) {
            const auto read =
                ir::parse(std::format("func @broken 0x0 (i32, i64) -> (i32) {{\n{}}}\n", body));
            expect(fatal(read.has_value())) << body << told(read);
            const auto problems = told(ir::verify(*read));
            expect(problems.contains(says)) << body << "said:" << problems;
        }
        // What is no okir is refused with its line.
        const auto unknown =
            ir::parse("func @f 0x0 () -> () {\nb0():\n    %0 = twist i32\n    give\n}\n");
        expect(!unknown && unknown.error().what.starts_with("line 3")) << told(unknown);
    }};

UTest Ir__EveryInputHasAResult{"Ir.EveryInputHasAResult", tag{"ir"}, [] {
                                   using enum ir::Op;
                                   using enum ir::Type;
                                   constexpr ir::Bits least = 0x8000'0000'0000'0000,
                                                      most = ~ir::Bits{0};
                                   expect(done(div_s, i64, i64, {7, 0}) == 0u &&
                                          done(div_u, i32, i32, {7, 0}) == 0u)
                                       << "by nothing is nothing";
                                   expect(done(div_s, i64, i64, {least, most}) == least &&
                                          done(div_s, i32, i32, {0x8000'0000, 0xffff'ffff}) ==
                                              0x8000'0000u);
                                   expect(done(shl, i32, i32, {1, 33}) == 2u &&
                                          done(shr_s, i64, i64, {least, 64 + 63}) == most)
                                       << "a shift by its amount modulo the width";
                                   expect(done(rotr, i32, i32, {1, 1}) == 0x8000'0000u &&
                                          done(rotr, i64, i64, {5, 0}) == 5u);
                                   expect(done(clz, i32, i32, {0}) == 32u &&
                                          done(clz, i64, i64, {1}) == 63u);
                                   expect(done(byte_swap, i32, i32, {0x11223344}) == 0x44332211u &&
                                          done(bit_reverse, i32, i32, {1}) == 0x8000'0000u);
                                   expect(done(extend_s, i64, i32, {0x8000'0000}, 32) ==
                                              0xffff'ffff'8000'0000u &&
                                          done(extend_s, i32, i32, {0x80}, 8) == 0xffff'ff80u);
                                   expect(done(bits_s, i32, i32, {0x0000'0f00}, 8, 4) ==
                                              0xffff'ffffu &&
                                          done(bits_u, i64, i64, {0xab00}, 8, 8) == 0xabu);
                                   expect(done(bits_insert, i32, i32, {0xffff'ffff, 0}, 8, 8) ==
                                          0xffff'00ffu);
                                   expect(done(carry_add, i32, i64, {most, 1}) == 1u &&
                                          done(carry_add, i32, i32, {1, 1}) == 0u);
                                   expect(done(overflow_sub, i32, i64, {least, 1}) == 1u &&
                                          done(overflow_add, i32, i32, {0x7fff'ffff, 1}) == 1u &&
                                          done(overflow_add, i32, i32, {1, 1}) == 0u);
                                   // The high half of a product, against the same product made
                                   // another way: (a·2³² + b)(c·2³² + d).
                                   std::mt19937_64 random{7};
                                   for (int i = 0; i < 2000; ++i) {
                                       const auto one = random() >> random() % 64,
                                                  other = random() >> random() % 64;
                                       const auto high = done(mul_high_u, i64, i64, {one, other});
                                       // floor(one·other / 2⁶⁴), by long division of the product's
                                       // halves in long double's place: add up partial products.
                                       ir::Bits sum = 0, carry = 0;
                                       for (int bit = 0; bit < 64; ++bit)
                                           if (other >> bit & 1) {
                                               const auto low = one << bit;
                                               carry += bit ? one >> (64 - bit) : 0;
                                               sum += low;
                                               carry += sum < low;
                                           }
                                       expect(fatal(high == carry)) << one << other;
                                       const auto signed_high =
                                           done(mul_high_s, i64, i64, {one, other});
                                       expect(fatal(signed_high == carry - (one >> 63 ? other : 0) -
                                                                       (other >> 63 ? one : 0)));
                                   }
                               }};

UTest Ir__VectorsGoByLanes{"Ir.VectorsGoByLanes", tag{"ir"}, [] {
                               constexpr std::string_view text =
                                   R"(func @vectors 0x0 (i64) -> (i32, i64) {
b0(%0: i64):
    %1 = load v128 16 %0 + 0
    %2 = vector x000102030405060708090a0b0c0d0e0f
    %3 = lanes.add v128 2 %1, %2
    %4 = shuffle %3, %2, x0f0e0d0c0b0a09080706050403021110
    %5 = pick v128 %2, %4
    %6 = lanes.le.u v128 4 %5, %3
    %7 = vector.not v128 %6
    store v128 8 %0 + 16, %4
    %8 = const i32 258
    %9 = splat v128 2 %8
    %10 = vector.and v128 %9, %7
    %11 = lane i32 1 %9, 1
    %12 = lane i64 8 %4, 1
    give %11, %12
}
)";
                               const auto read = ir::parse(text);
                               expect(fatal(read.has_value())) << told(read);
                               expect(ir::verify(*read).empty()) << told(ir::verify(*read));
                               expect(ir::print(*read) == text) << ir::print(*read);
                               std::vector<std::byte> memory(64);
                               for (std::size_t i = 0; i < 16; ++i)
                                   memory[i] = static_cast<std::byte>(0xf0 + i);
                               ir::Machine machine{.memory = memory};
                               const auto out =
                                   ir::run(*read, 0, std::array<ir::Word, 1>{0}, machine);
                               expect(fatal(out.has_value())) << out.error().what;
                               // Two bytes a lane: f3f2 + 0302 = f6f4, …; the last fffe + 0f0e =
                               // 0f0c, its carry gone. Then turned about, but for two.
                               expect((*out)[0].low == 1u) << (*out)[0].low;
                               expect((*out)[1].low == 0x0001'f4f6'f8fa'fcfeull)
                                   << (*out)[1].low;  // bytes 7 to 2 of the sum, then 1 and 0 of
                                                      // the constant
                               expect(std::to_integer<int>(memory[16]) == 0x0f &&
                                      std::to_integer<int>(memory[17]) == 0x0c + 0x00)
                                   << std::to_integer<int>(memory[16])
                                   << std::to_integer<int>(memory[17]);
                               expect(std::to_integer<int>(memory[24]) == 0)
                                   << "8 bytes are stored, no more";
                           }};
