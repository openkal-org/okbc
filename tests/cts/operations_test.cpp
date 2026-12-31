// Every operation of okir that works on values alone, made into a function that reads its operands
// from the memory and writes its result there, run by the interpreter and, written as WebAssembly,
// by Node: both leave the same bytes. It holds the expansions of the back end to the meaning the
// interpreter gives.
import std;
import mcpplibs.mtest;
import mcpplibs.mtest.cts;
import mcpplibs.mtest.e2e;
import okbc.ir;
import okbc.wasm;

using namespace mcpplibs::mtest;
using namespace okbc;
using ir::Op;
using ir::Type;

namespace {

constexpr std::uint64_t kOperands = 0x30000, kResult = 0x40000, kMemory = 0x50000;
constexpr std::size_t kTuples = 48;

std::string node_program() {
    if (const char* named = std::getenv("OKBC_NODE"))
        return named;
    return "node";
}
bool has_node() {
    const auto ran = e2e::run({.argv = {node_program(), "--version"}});
    return ran.started && ran.status == 0;
}
const capability node{"node", {.test = has_node}};

struct Case {
    Op op{};
    Type type{};
    std::vector<Type> operands;
    std::uint8_t extra{0};
    std::int64_t immediate{0};
};

std::string named(const Case& each) {
    std::string out = std::format("{} {}", ir::name_of(each.op), ir::name_of(each.type));
    for (const auto type : each.operands)
        out += std::format(" {}", ir::name_of(type));
    return out + std::format(" extra {} immediate {}", each.extra, each.immediate);
}

// The function of one case, at number `number`.
ir::Function function_of(const Case& each, std::size_t number) {
    ir::Builder build{std::format("t{}", number), {.takes = {Type::i64, Type::i64}, .gives = {}}};
    const auto at = build.parameter(0, 0), to = build.parameter(0, 1);
    std::vector<ir::Value> values;
    for (std::size_t i = 0; i < each.operands.size(); ++i) {
        const auto type = each.operands[i];
        const auto offset = static_cast<std::int64_t>(16 * i);
        switch (type) {
            case Type::i32:
                values.push_back(build.make(Op::load, Type::i32, {at}, offset, 4));
                break;
            case Type::i64:
                values.push_back(build.make(Op::load, Type::i64, {at}, offset, 8));
                break;
            case Type::f32:
                values.push_back(build.make(Op::bitcast, Type::f32,
                                            {build.make(Op::load, Type::i32, {at}, offset, 4)}));
                break;
            case Type::f64:
                values.push_back(build.make(Op::bitcast, Type::f64,
                                            {build.make(Op::load, Type::i64, {at}, offset, 8)}));
                break;
            default:
                values.push_back(build.make(Op::load, Type::v128, {at}, offset, 16));
                break;
        }
    }
    ir::Value made{};
    if (each.op == Op::shuffle) {
        std::array<std::uint8_t, 16> names{};
        std::mt19937 random{static_cast<std::uint32_t>(number)};
        for (auto& name : names)
            name = static_cast<std::uint8_t>(random() % 36);
        made = build.shuffle(values[0], values[1], names);
    } else if (values.size() == 1) {
        made = build.make(each.op, each.type, {values[0]}, each.immediate, each.extra);
    } else if (values.size() == 2) {
        made = build.make(each.op, each.type, {values[0], values[1]}, each.immediate, each.extra);
    } else {
        made = build.make(each.op, each.type, {values[0], values[1], values[2]}, each.immediate,
                          each.extra);
    }
    switch (each.type) {
        case Type::i32:
            build.store(Type::i32, to, made, 0, 4);
            break;
        case Type::i64:
            build.store(Type::i64, to, made, 0, 8);
            break;
        case Type::f32:
            build.store(Type::i32, to, build.make(Op::bitcast, Type::i32, {made}), 0, 4);
            break;
        case Type::f64:
            build.store(Type::i64, to, build.make(Op::bitcast, Type::i64, {made}), 0, 8);
            break;
        default:
            build.store(Type::v128, to, made, 0, 16);
            break;
    }
    build.give({});
    return std::move(build).finish();
}

// Every form of every such operation that the verifier takes: for each operand types and size, a
// few of the numbers.
std::vector<Case> cases() {
    constexpr std::array types{Type::i32, Type::i64, Type::f32, Type::f64, Type::v128};
    constexpr std::array<std::int64_t, 12> immediates{0,  1,  3,  7,  8,          15,
                                                      16, 31, 32, 63, 0xedb88320, 0x82f63b78};
    ir::Module program;
    std::vector<Case> out;
    std::vector<std::vector<Type>> shapes;
    for (const auto a : types) {
        shapes.push_back({a});
        for (const auto b : types) {
            shapes.push_back({a, b});
            for (const auto c : types)
                shapes.push_back({a, b, c});
        }
    }
    for (int code = 0; code < static_cast<int>(Op::count_); ++code) {
        const auto op = static_cast<Op>(code);
        if (!ir::is_pure(op) || op == Op::constant || op == Op::vector)
            continue;
        for (const auto type : types)
            for (const auto& shape : shapes) {
                if (shape.size() == 3 && op != Op::select && op != Op::bit_select &&
                    op != Op::f_fma)
                    continue;
                if (op == Op::shuffle) {
                    if (type == Type::v128 && shape == std::vector{Type::v128, Type::v128})
                        out.push_back({op, type, shape});
                    continue;
                }
                for (const std::uint8_t extra : {0, 1, 2, 4, 8, 13, 32}) {
                    std::vector<std::int64_t> taken;
                    for (const auto immediate : immediates) {
                        const Case each{op, type, shape, extra, immediate};
                        if (ir::verify(program, function_of(each, 0)).empty())
                            taken.push_back(immediate);
                    }
                    // The first, the last and one between: an operation that takes no number is one
                    // case.
                    if (taken.empty())
                        continue;
                    out.push_back({op, type, shape, extra, taken.front()});
                    if (op == Op::extend_s || op == Op::extend_u || op == Op::bits_s ||
                        op == Op::bits_u || op == Op::bits_insert || op == Op::lane ||
                        op == Op::lane_s || op == Op::replace || op == Op::crc) {
                        if (taken.size() > 2)
                            out.push_back({op, type, shape, extra, taken[taken.size() / 2]});
                        if (taken.size() > 1)
                            out.push_back({op, type, shape, extra, taken.back()});
                    }
                }
            }
    }
    return out;
}

// Operands from which carries, overflows, signs, zeros, infinities and values that are not numbers
// come up.
std::vector<std::byte> operands(std::size_t count) {
    std::mt19937_64 random{0x63747321};
    constexpr std::array<std::uint64_t, 16> words{0,
                                                  1,
                                                  2,
                                                  7,
                                                  63,
                                                  64,
                                                  0x7fffffff,
                                                  0x80000000,
                                                  0xffffffff,
                                                  0x7fffffffffffffff,
                                                  0x8000000000000000,
                                                  0xffffffffffffffff,
                                                  0x3f80000000000000 | 0x3f800000,
                                                  0x7ff0000000000000,
                                                  0x7fc000007f800000,
                                                  0x8000000080000000};
    std::vector<std::byte> out(count * 8);
    for (std::size_t i = 0; i < count; ++i) {
        std::uint64_t word = 0;
        switch (random() % 5) {
            case 0:
                word = words[random() % words.size()];
                break;
            case 1:
                word = random() % 70;
                break;
            case 2:
                word = std::bit_cast<std::uint64_t>((static_cast<double>(random() % 4000) - 2000) /
                                                    16);
                break;
            case 3:
                word = static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(
                           (static_cast<float>(random() % 4000) - 2000) / 16)) *
                       0x100000001ull;
                break;
            default:
                word = random();
                break;
        }
        std::memcpy(out.data() + i * 8, &word, 8);
    }
    return out;
}

// Where the result is arithmetic on floating point, two values that are not numbers are the same
// whatever their bits.
bool same(const std::byte* one, const std::byte* other, const Case& each) {
    if (std::memcmp(one, other, 16) == 0)
        return true;
    switch (each.op) {
        case Op::f_add:
        case Op::f_sub:
        case Op::f_mul:
        case Op::f_div:
        case Op::f_min:
        case Op::f_max:
        case Op::f_sqrt:
        case Op::f_ceil:
        case Op::f_floor:
        case Op::f_trunc:
        case Op::f_nearest:
        case Op::f_fma:
        case Op::f_demote:
        case Op::f_promote:
            break;
        default:
            return false;
    }
    const int width = each.type == Type::v128 ? each.extra : each.type == Type::f32 ? 4 : 8;
    for (int at = 0; at < 16; at += width) {
        if (std::memcmp(one + at, other + at, static_cast<std::size_t>(width)) == 0)
            continue;
        if (width == 4) {
            float a, b;
            std::memcpy(&a, one + at, 4), std::memcpy(&b, other + at, 4);
            if (!std::isnan(a) || !std::isnan(b))
                return false;
        } else {
            double a, b;
            std::memcpy(&a, one + at, 8), std::memcpy(&b, other + at, 8);
            if (!std::isnan(a) || !std::isnan(b))
                return false;
        }
    }
    return true;
}

constexpr std::string_view kDriver = R"(
import { readFileSync, writeFileSync } from "node:fs";
const [wasm, inputs, outputs, count] = process.argv.slice(2);
const memory = new WebAssembly.Memory({ initial: 16, maximum: 65536, shared: true });
const made = new WebAssembly.Module(readFileSync(wasm));
const room = new WebAssembly.Global({ value: "i32", mutable: true }, 0x7fffffff), deeper = () => { throw new Error("no room"); };
const { exports } = new WebAssembly.Instance(made, { okbc: { memory, started: new WebAssembly.Global({ value: "i32" }, 0), room, deeper }, kal: {} });
const given = readFileSync(inputs), tuples = Number(count), cases = given.length / 48 / tuples;
const out = Buffer.alloc(cases * tuples * 16), bytes = new Uint8Array(memory.buffer);
for (let c = 0; c < cases; ++c) {
    const call = exports["okbc.export.t" + c];
    for (let t = 0; t < tuples; ++t) {
        const at = c * tuples + t;
        bytes.set(given.subarray(at * 48, at * 48 + 48), 0x30000);
        bytes.fill(0, 0x40000, 0x40010);
        call(0x30000n, 0x40000n);
        out.set(bytes.subarray(0x40000, 0x40010), at * 16);
    }
}
writeFileSync(outputs, out);
)";

// The cases, each a function, run over `tuples` sets of operands each, by the interpreter and,
// written as WebAssembly, by Node: how many cases differ, and the first difference of each
// operation. An error where nothing could be compared.
std::expected<std::pair<std::size_t, std::string>, std::string>
differences(const std::vector<Case>& all, const std::vector<std::byte>& given, std::size_t tuples) {
    ir::Module program;
    ir::Signature internal;
    internal.takes.assign(10, Type::i64), internal.gives.assign(2, Type::i64);
    program.signatures.push_back(internal);
    for (std::size_t i = 0; i < all.size(); ++i) {
        program.functions.push_back(function_of(all[i], i));
        program.exports.push_back({program.functions.back().name, static_cast<std::uint32_t>(i)});
    }
    const auto written = wasm::write(program, {.base = 0x10000,
                                               .end = 0x20000,
                                               .entry = 0,
                                               .digest = {},
                                               .weak = {},
                                               .version = "cts",
                                               .features = {}});
    if (!written)
        return std::unexpected(written.error().what);

    const auto there = temp_dir();
    const auto write = [&](std::string_view name, std::span<const std::byte> bytes) {
        std::ofstream{there / name, std::ios::binary}
            .write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    };
    write("module.wasm", *written);
    write("operands", given);
    std::ofstream{there / "drive.mjs"} << kDriver;
    const auto ran = e2e::run({.argv = {node_program(), "drive.mjs", "module.wasm", "operands",
                                        "results", std::to_string(tuples)},
                               .cwd = there,
                               .timeout = std::chrono::minutes{3}});
    if (!ran.started || ran.status != 0)
        return std::unexpected("node: " + ran.err);
    std::ifstream in{there / "results", std::ios::binary};
    const std::vector<char> raw{std::istreambuf_iterator<char>{in}, {}};
    if (raw.size() != all.size() * tuples * 16)
        return std::unexpected("results of another size");
    const auto* results = reinterpret_cast<const std::byte*>(raw.data());

    std::vector<std::byte> memory(kMemory);
    std::string report;
    std::set<std::string_view> named_ops;
    std::size_t wrong = 0;
    for (std::size_t c = 0; c < all.size(); ++c) {
        for (std::size_t t = 0; t < tuples; ++t) {
            const auto at = c * tuples + t;
            std::memcpy(memory.data() + kOperands, given.data() + at * 48, 48);
            std::memset(memory.data() + kResult, 0, 16);
            ir::Machine machine;
            machine.memory = memory;
            const std::array<ir::Word, 2> arguments{ir::Word{kOperands}, ir::Word{kResult}};
            const auto ran_here =
                ir::run(program, static_cast<std::uint32_t>(c), arguments, machine);
            if (ran_here && same(memory.data() + kResult, results + at * 16, all[c]))
                continue;
            ++wrong;
            if (named_ops.insert(ir::name_of(all[c].op)).second) {
                std::uint64_t here[2], there_[2], from[6];
                std::memcpy(here, memory.data() + kResult, 16),
                    std::memcpy(there_, results + at * 16, 16),
                    std::memcpy(from, given.data() + at * 48, 48);
                report += std::format("{}: operands {:x}:{:x} {:x}:{:x} {:x}:{:x}, interpreter "
                                      "{:x}:{:x}, wasm {:x}:{:x}{}\n",
                                      named(all[c]), from[1], from[0], from[3], from[2], from[5],
                                      from[4], here[1], here[0], there_[1], there_[0],
                                      ran_here ? "" : " " + ran_here.error().what);
            }
            break;
        }
    }
    return std::pair{wrong, report};
}

// Singles whose product and sum, rounded to a double and then to a single, are not what one
// rounding gives: the double falls halfway between two singles, or among the subnormal ones, and
// the exact value does not.
struct Triple {
    float first, second, addend;
};
constexpr std::array<Triple, 4> kHalfway{{
    {0x1.000002p-12f, 0x1.fffffcp-13f,
     0x1.000002p0f},  // just below halfway: the even neighbour is wrong
    {8392705.0f * 0x1p-35f, 8384513.0f * 0x1p-35f,
     1.0f},  // just above it: 2^46 + 1 is their product
    {-0x1.000002p-12f, 0x1.fffffcp-13f, -0x1.000002p0f},
    {8392705.0f * 0x1p-98f, 8384513.0f * 0x1p-98f, 0x1p-127f},  // among the subnormal singles
}};

}  // namespace

CTS operations{"operations of okir are the same in wasm", timeout{std::chrono::minutes{5}}, [] {
                   "results, run by the interpreter and by Node"_test[node] = [] {
                       const auto all = cases();
                       expect(fatal(all.size() > 200u)) << all.size() << " cases";
                       const auto made = differences(all, operands(all.size() * kTuples * 6),
                                                     kTuples);  // 48 bytes a tuple
                       expect(fatal(made.has_value())) << (made ? "" : made.error());
                       metric("cases", static_cast<double>(all.size()), "");
                       expect(made->first == 0u)
                           << made->first << " of " << all.size() << " cases differ\n"
                           << made->second;
                   };

                   "a fused multiply-add rounds once where two roundings would differ"_test[node] =
                       [] {
                           for (const auto& [first, second, addend] : kHalfway)
                               expect(
                                   std::fma(first, second, addend) !=
                                   static_cast<float>(static_cast<double>(first) * second + addend))
                                   << "the operands are not such a case";
                           // Four sets, each lane in turn holding each triple, among them lanes
                           // where one rounding and two agree.
                           std::vector<Case> all;
                           all.push_back(
                               {Op::f_fma, Type::f32, {Type::f32, Type::f32, Type::f32}, 0, 0});
                           all.push_back(
                               {Op::f_fma, Type::v128, {Type::v128, Type::v128, Type::v128}, 4, 0});
                           constexpr std::size_t kSets = 8;
                           std::vector<std::byte> given(all.size() * kSets * 48);
                           for (std::size_t c = 0; c < all.size(); ++c)
                               for (std::size_t set = 0; set < kSets; ++set)
                                   for (std::size_t lane = 0; lane < 4; ++lane) {
                                       Triple each = kHalfway[(set + lane) % 4];
                                       if (set >= 4 && lane != 0)
                                           each = {1.5f, static_cast<float>(lane), 0.25f};
                                       const std::array<float, 3> values{each.first, each.second,
                                                                         each.addend};
                                       for (std::size_t i = 0; i < 3; ++i)
                                           std::memcpy(given.data() + (c * kSets + set) * 48 +
                                                           i * 16 + lane * 4,
                                                       &values[i], 4);
                                   }
                           const auto made = differences(all, given, kSets);
                           expect(fatal(made.has_value())) << (made ? "" : made.error());
                           expect(made->first == 0u) << made->second;
                       };
               }};
