// What a function takes and gives after narrowing: a function on a cycle of calls drops every
// parameter nothing reads, since each is a part of every frame; another does so only where the
// calls get shorter by more than the function that keeps it callable through an address costs. Both
// compute what they computed.
import std;
import mcpplibs.mtest;
import okbc.ir;
import okbc.pass;

using namespace mcpplibs::mtest;
using namespace okbc;

namespace {

// @deep calls itself; @ping and @pong call one another; @once is called from nowhere. None reads
// the third and fourth.
constexpr std::string_view kCalls = R"(signature 0 (i64, i64, i64, i64) -> (i64, i64)
func @once 0x100 (i64, i64, i64, i64) -> (i64, i64) {
b0(%0: i64, %1: i64, %2: i64, %3: i64):
    %4, %5 = call @deep(%0, %1, %2, %3)
    %6, %7 = call @ping(%4, %5, %2, %3)
    give %6, %7
}
func @deep 0x200 (i64, i64, i64, i64) -> (i64, i64) {
b0(%0: i64, %1: i64, %2: i64, %3: i64):
    %4 = const i64 0
    %5 = eq i32 %0, %4
    branch %5 b1(), b2()
b1():
    give %1, %0
b2():
    %6 = const i64 -1
    %7 = add i64 %0, %6
    %8 = add i64 %1, %0
    %9, %10 = call @deep(%7, %8, %2, %3)
    give %9, %10
}
func @ping 0x300 (i64, i64, i64, i64) -> (i64, i64) {
b0(%0: i64, %1: i64, %2: i64, %3: i64):
    %4 = const i64 0
    %5 = eq i32 %0, %4
    branch %5 b1(), b2()
b1():
    give %0, %1
b2():
    %6 = const i64 -1
    %7 = add i64 %0, %6
    %8, %9 = call @pong(%7, %1, %2, %3)
    give %8, %9
}
func @pong 0x400 (i64, i64, i64, i64) -> (i64, i64) {
b0(%0: i64, %1: i64, %2: i64, %3: i64):
    %4, %5 = call @ping(%0, %1, %2, %3)
    give %4, %5
}
)";

std::vector<std::uint64_t> results(const ir::Module& program, std::uint32_t function) {
    ir::Machine machine;
    std::vector<ir::Word> arguments(program.functions[function].signature.takes.size());
    if (arguments.size() > 1)
        arguments[0].low = 5, arguments[1].low = 7;
    const auto out = ir::run(program, function, arguments, machine);
    std::vector<std::uint64_t> words;
    if (out)
        for (const auto& each : *out)
            words.push_back(each.low);
    return words;
}

}  // namespace

UTest Narrow__ARecursionDropsWhatItDoesNotRead{"Narrow.ARecursionDropsWhatItDoesNotRead",
                                               tag{"pass"}, [] {
                                                   auto read = ir::parse(kCalls);
                                                   expect(fatal(read.has_value()))
                                                       << (read ? "" : read.error().what);
                                                   const auto before = results(*read, 0);
                                                   pass::narrow(*read, 4);
                                                   const auto wrong = ir::verify(*read);
                                                   expect(fatal(wrong.empty()))
                                                       << (wrong.empty() ? "" : wrong.front().what);
                                                   const auto takes = [&](std::uint32_t function) {
                                                       return read->functions[function]
                                                           .signature.takes.size();
                                                   };
                                                   expect(takes(0) == 4uz)
                                                       << "nothing calls it: nothing is saved, and "
                                                          "it keeps the module's signature";
                                                   expect(takes(1) == 2uz) << "it calls itself";
                                                   expect(takes(2) == 2uz)
                                                       << "it calls itself through another";
                                                   expect(takes(3) == 2uz) << "the other";
                                                   expect(results(*read, 0) == before &&
                                                          before.size() == 2)
                                                       << "the results are those of before";
                                               }};

namespace {

// @two calls @leaf and @walks, handing each the frame's words; @walks reads the link, @leaf
// neither.
constexpr std::string_view kFrames = R"(signature 0 (i64, i64, i64, i64) -> (i64, i64)
func @two 0x100 (i64, i64, i64, i64) -> (i64, i64) {
b0(%0: i64, %1: i64, %2: i64, %3: i64):
    slot.set i64 %2, 12
    slot.set i64 %3, 13
    %4, %5 = call @leaf(%0, %1, %2, %3)
    slot.set i64 %2, 12
    slot.set i64 %3, 13
    %6, %7 = call @walks(%4, %5, %2, %3)
    give %6, %7
}
func @leaf 0x200 (i64, i64, i64, i64) -> (i64, i64) {
b0(%0: i64, %1: i64, %2: i64, %3: i64):
    give %0, %1
}
func @walks 0x300 (i64, i64, i64, i64) -> (i64, i64) {
b0(%0: i64, %1: i64, %2: i64, %3: i64):
    %4 = slot.get i64 13
    give %4, %1
}
)";

}  // namespace

UTest Narrow__TheFramesWordsGoOnlyWhereTheyAreRead{"Narrow.TheFramesWordsGoOnlyWhereTheyAreRead",
                                                   tag{"pass"}, [] {
                                                       auto read = ir::parse(kFrames);
                                                       expect(fatal(read.has_value()))
                                                           << (read ? "" : read.error().what);
                                                       pass::narrow(*read, 3);
                                                       expect(ir::verify(*read).empty());
                                                       const auto text = ir::print(*read);
                                                       const auto body =
                                                           text.substr(text.find("func @two"),
                                                                       text.find("func @leaf") -
                                                                           text.find("func @two"));
                                                       const auto count =
                                                           [&](std::string_view what) {
                                                               std::size_t found = 0;
                                                               for (auto at = body.find(what);
                                                                    at != std::string::npos;
                                                                    at = body.find(what, at + 1))
                                                                   ++found;
                                                               return found;
                                                           };
                                                       expect(count(", 13") == 1uz)
                                                           << "the link goes to the one that reads "
                                                              "it: "
                                                           << text;
                                                       expect(count(", 12") == 0uz)
                                                           << "nothing reads the frame pointer: "
                                                           << text;
                                                   }};
