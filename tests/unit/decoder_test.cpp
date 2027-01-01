// The decoder held to a processor. Every instruction of data/aarch64.txt is run by the processor,
// or qemu-aarch64, and, as the okir it is read into, by the interpreter, both from the same
// registers, and every register and flag is compared after it.
import std;
import mcpplibs.mtest;
import mcpplibs.mtest.e2e;
import okbc.aarch64;
import okbc.ir;

using namespace mcpplibs::mtest;
using namespace okbc;

namespace {

// What the program under qemu reads and writes for one instruction: x0 … x30, sp, the flags as NZCV
// holds them (bits 31 … 28), a word of padding, and v0 … v31.
struct State {
    std::array<std::uint64_t, 31> x{};
    std::uint64_t sp{0};
    std::uint64_t nzcv{0};
    std::uint64_t padding{0};
    std::array<std::array<std::uint64_t, 2>, 32> v{};
};
static_assert(sizeof(State) == 784);

const capability clang_compiler{"clang", {.program = {"clang"}}};

// What runs a program of aarch64 for Linux here: nothing where it is the processor's own, else an
// emulator, under either of the names it goes by. No value where neither is.
std::optional<std::vector<std::string>> runner_of(const std::string& program) {
    const auto said = e2e::run({.argv = {"uname", "-sm"}});
    if (said.status != 0 || !said.out.starts_with("Linux"))
        return std::nullopt;
    if (said.out.starts_with("Linux aarch64"))
        return std::vector<std::string>{program};
    for (const std::string name : {"qemu-aarch64", "qemu-aarch64-static"}) {
        const auto ran = e2e::run({.argv = {name, "--version"}});
        if (ran.started && ran.status == 0)
            return std::vector<std::string>{name, program};
    }
    return std::nullopt;
}
const capability
    linux_processor{"a processor of aarch64 that runs programs of Linux, or an emulator",
                    {.test = [] { return runner_of("").has_value(); }}};

struct Instruction {
    std::string text;
    int line{0};
};

std::vector<Instruction> listed(const std::filesystem::path& file) {
    std::ifstream in{file};
    std::vector<Instruction> out;
    std::string line;
    for (int number = 1; std::getline(in, line); ++number)
        if (!line.empty() && !line.starts_with("//"))
            out.push_back({line, number});
    return out;
}

// States from which carries, overflows, signs, zeros, infinities and values that are not numbers
// all come up.
std::vector<State> states(std::size_t count) {
    std::mt19937_64 random{0x6f6b6263};
    constexpr std::array<std::uint64_t, 12> words{0,
                                                  1,
                                                  2,
                                                  63,
                                                  0xff,
                                                  0x7fffffff,
                                                  0x80000000,
                                                  0xffffffff,
                                                  0x7fffffffffffffff,
                                                  0x8000000000000000,
                                                  0xffffffffffffffff,
                                                  0xfffffffffffffffe};
    // The later ones are about what half precision can hold: its most, halfway to the next, its
    // least with a leading digit, its least, half of that.
    constexpr std::array<std::uint32_t, 26> singles{0x00000000, 0x80000000, 0x3f800000, 0xbf800000,
                                                    0x40200000, 0x7f800000, 0xff800000, 0x7fc00000,
                                                    0x00000001, 0x7f7fffff, 0x4f000000, 0xcf000001,
                                                    0x3effffff, 0x80800000, 0x477fe000, 0x477fefff,
                                                    0x477ff000, 0xc7800000, 0x38800000, 0x387fe000,
                                                    0x387ff000, 0x33800000, 0x33000000, 0x33000001,
                                                    0x33c00000, 0x3f801000};
    constexpr std::array<std::uint64_t, 20> doubles{0x0000000000000000, 0x8000000000000000,
                                                    0x3ff0000000000000, 0xc004000000000000,
                                                    0x7ff0000000000000, 0xfff0000000000000,
                                                    0x7ff8000000000000, 0x0000000000000001,
                                                    0x7fefffffffffffff, 0x43e0000000000000,
                                                    0xc3e0000000000001, 0x3fdfffffffffffff,
                                                    0x40effc0000000000, 0x40effdffffffffff,
                                                    0x40effe0000000000, 0x3f10000000000000,
                                                    0x3e70000000000000, 0x3e60000000000000,
                                                    0x3e60000000000001, 0x3ff0020000000000};
    const auto pick = [&](const auto& from) { return from[random() % from.size()]; };
    const auto word = [&]() -> std::uint64_t {
        switch (random() % 4) {
            case 0:
                return pick(words);
            case 1:
                return random() % 130;
            default:
                return random();
        }
    };
    const auto half = [&]() -> std::uint64_t {
        switch (random() % 5) {
            case 0:
                return pick(singles);
            case 1:
                return static_cast<std::uint32_t>(std::bit_cast<std::uint32_t>(
                    static_cast<float>(static_cast<int>(random() % 2000) - 1000) / 8));
            case 2:
                return static_cast<std::uint32_t>(pick(words));
            default:
                return static_cast<std::uint32_t>(random());
        }
    };
    const auto lane = [&]() -> std::uint64_t {
        switch (random() % 4) {
            case 0:
                return pick(doubles);
            case 1:
                return word();
            default:
                {
                    const auto low = half();
                    return low | half() << 32;
                }
        }
    };
    std::vector<State> out(count);
    for (auto& state : out) {
        for (auto& each : state.x)
            each = word();
        state.sp = word();
        state.nzcv = (random() % 16) << 28;
        for (auto& each : state.v)
            each = {lane(), lane()};
    }
    // The first is all zeros: what a division by zero and an empty count do.
    if (!out.empty())
        out.front() = {};
    return out;
}

// The registers loaded from `state`, the instruction, the registers stored back.
std::string probes_of(std::span<const Instruction> instructions) {
    std::string out = ".text\n.macro LOAD\n adrp x9, save\n add x9, x9, :lo12:save\n";
    for (int r = 19; r < 31; r += 2)
        out += std::format(" stp x{}, x{}, [x9, #{}]\n", r, r + 1, (r - 19) * 8);
    out += " mov x10, sp\n str x10, [x9, #96]\n mrs x10, tpidr_el0\n str x10, [x9, #104]\n";
    for (int r = 8; r < 16; r += 2)
        out += std::format(" stp d{}, d{}, [x9, #{}]\n", r, r + 1, 112 + (r - 8) * 8);
    out += " adrp x0, state\n add x0, x0, :lo12:state\n add x1, x0, #272\n";
    for (int r = 0; r < 32; r += 2)
        out += std::format(" ldp q{}, q{}, [x1, #{}]\n", r, r + 1, r * 16);
    out += " ldr x1, [x0, #256]\n msr nzcv, x1\n ldr x1, [x0, #248]\n mov sp, x1\n";
    for (int r = 1; r < 31; r += 2)
        out += std::format(" ldp x{}, x{}, [x0, #{}]\n", r, r + 1, r * 8);
    out += " ldr x0, [x0]\n.endm\n";
    out += ".macro STORE\n msr tpidr_el0, x0\n adrp x0, state\n add x0, x0, :lo12:state\n";
    for (int r = 1; r < 31; r += 2)
        out += std::format(" stp x{}, x{}, [x0, #{}]\n", r, r + 1, r * 8);
    out += " mrs x1, tpidr_el0\n str x1, [x0]\n mrs x1, nzcv\n str x1, [x0, #256]\n mov x1, sp\n "
           "str x1, [x0, #248]\n add x1, x0, #272\n";
    for (int r = 0; r < 32; r += 2)
        out += std::format(" stp q{}, q{}, [x1, #{}]\n", r, r + 1, r * 16);
    out += " adrp x9, save\n add x9, x9, :lo12:save\n ldr x10, [x9, #104]\n msr tpidr_el0, x10\n";
    for (int r = 8; r < 16; r += 2)
        out += std::format(" ldp d{}, d{}, [x9, #{}]\n", r, r + 1, 112 + (r - 8) * 8);
    for (int r = 19; r < 31; r += 2)
        out += std::format(" ldp x{}, x{}, [x9, #{}]\n", r, r + 1, (r - 19) * 8);
    out += " ldr x10, [x9, #96]\n mov sp, x10\n ret\n.endm\n";
    for (std::size_t i = 0; i < instructions.size(); ++i)
        out += std::format("probe_{0}:\n LOAD\nat_{0}:\n {1}\n STORE\n", i, instructions[i].text);
    out += ".data\n.balign 8\n.global probes\nprobes:\n";
    for (std::size_t i = 0; i < instructions.size(); ++i)
        out += std::format(" .quad probe_{}\n", i);
    out += ".global words\nwords:\n";
    for (std::size_t i = 0; i < instructions.size(); ++i)
        out += std::format(" .quad at_{}\n", i);
    out += std::format(".global count\ncount:\n .quad {}\n.bss\n.balign 16\nsave:\n .zero 176\n",
                       instructions.size());
    return out;
}

// Reads states until there are none; writes each instruction's word, then what each made of each
// state.
constexpr std::string_view kMain = R"(
typedef unsigned long u64;
struct state_type { u64 x[31]; u64 sp; u64 nzcv; u64 padding; unsigned char v[32][16]; } __attribute__((aligned(16)));
struct state_type state;
extern void (*const probes[])(void);
extern const unsigned *const words[];
extern const u64 count;
static long call(long number, long a, long b, long c) {
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
    return x0;
}
__attribute__((no_builtin)) static void copy(void *to, const void *from, u64 length) {
    for (u64 i = 0; i < length; ++i) ((volatile unsigned char *)to)[i] = ((const unsigned char *)from)[i];
}
static int filled(void *to, u64 length) {
    for (u64 at = 0; at < length;) {
        long got = call(63, 0, (long)to + at, length - at);
        if (got <= 0) return 0;
        at += got;
    }
    return 1;
}
static void put(const void *from, u64 length) {
    for (u64 at = 0; at < length;) {
        long done = call(64, 1, (long)from + at, length - at);
        if (done <= 0) call(93, 2, 0, 0);
        at += done;
    }
}
void _start(void) {
    static struct state_type given;
    for (u64 i = 0; i < count; ++i) put(words[i], 4);
    while (filled(&given, sizeof given))
        for (u64 i = 0; i < count; ++i) {
            copy(&state, &given, sizeof state);
            probes[i]();
            put(&state, sizeof state);
        }
    call(93, 0, 0, 0);
}
)";

// Arithmetic on floating point gives some value that is not a number where the processor gives one:
// which one is not held. What moves or changes the sign of a value keeps every bit.
bool numbers_only(std::string_view text) {
    const auto name = text.substr(0, text.find(' '));
    if (!name.starts_with("f"))
        return false;
    for (const std::string_view exact : {"fmov", "fabs", "fneg", "fcsel"})
        if (name == exact)
            return false;
    return true;
}

bool same(std::array<std::uint64_t, 2> one, std::array<std::uint64_t, 2> other, bool any_nan) {
    if (one == other)
        return true;
    if (!any_nan)
        return false;
    const auto singles = [&] {
        const auto a = std::bit_cast<std::array<float, 4>>(one),
                   b = std::bit_cast<std::array<float, 4>>(other);
        for (int i = 0; i < 4; ++i)
            if (std::bit_cast<std::uint32_t>(a[i]) != std::bit_cast<std::uint32_t>(b[i]) &&
                !(std::isnan(a[i]) && std::isnan(b[i])))
                return false;
        return true;
    };
    const auto doubles = [&] {
        const auto a = std::bit_cast<std::array<double, 2>>(one),
                   b = std::bit_cast<std::array<double, 2>>(other);
        for (int i = 0; i < 2; ++i)
            if (one[i] != other[i] && !(std::isnan(a[i]) && std::isnan(b[i])))
                return false;
        return true;
    };
    return singles() || doubles();
}

std::vector<ir::Word> arguments_of(const State& state) {
    std::vector<ir::Word> out;
    out.reserve(65);
    for (const auto each : state.x)
        out.emplace_back(each);
    out.emplace_back(state.sp);
    out.emplace_back(state.nzcv >> 28);
    for (const auto& each : state.v)
        out.emplace_back(each[0], each[1]);
    return out;
}

// What differs between the processor's state and the interpreter's results, the first few of it.
std::string difference(const State& processor, std::span<const ir::Word> results, bool any_nan) {
    std::string out;
    int shown = 0;
    const auto say = [&](std::string name, std::uint64_t want_high, std::uint64_t want,
                         std::uint64_t got_high, std::uint64_t got) {
        if (++shown <= 3)
            out += std::format(" {}: processor {:x}:{:x}, okir {:x}:{:x};", name, want_high, want,
                               got_high, got);
    };
    for (int r = 0; r < 31; ++r)
        if (results[r].low != processor.x[r])
            say(std::format("x{}", r), 0, processor.x[r], 0, results[r].low);
    if (results[31].low != processor.sp)
        say("sp", 0, processor.sp, 0, results[31].low);
    if ((results[32].low & 15) != processor.nzcv >> 28)
        say("nzcv", 0, processor.nzcv >> 28, 0, results[32].low);
    for (int k = 0; k < 32; ++k)
        if (!same(processor.v[k], {results[33 + k].low, results[33 + k].high}, any_nan))
            say(std::format("v{}", k), processor.v[k][1], processor.v[k][0], results[33 + k].high,
                results[33 + k].low);
    return out;
}

}  // namespace

UTest decoder{"instructions do what the processor does", timeout{std::chrono::minutes{5}}, [] {
                  "registers, flags and vectors"_test[clang_compiler][linux_processor] = [] {
                      const auto data =
                          std::filesystem::path{std::source_location::current().file_name()}
                              .parent_path() /
                          "data" / "aarch64.txt";
                      const auto instructions = listed(data);
                      expect(fatal(!instructions.empty()))
                          << "no instructions in " << data.string();

                      const auto there = temp_dir();
                      std::ofstream{there / "probes.s"} << probes_of(instructions);
                      std::ofstream{there / "main.c"} << kMain;
                      const auto built = e2e::run(
                          {.argv = {"clang", "--no-default-config", "--target=aarch64-linux-gnu",
                                    "-march=armv8.5-a+dotprod+aes+sha2+sha3+crc", "-O1",
                                    "-ffreestanding", "-nostdlib", "-static", "-fuse-ld=lld",
                                    "main.c", "probes.s", "-o", "probe"},
                           .cwd = there,
                           .timeout = std::chrono::minutes{2}});
                      expect(fatal(e2e::succeeded(built)));

                      const auto from = states(24);
                      std::string input(reinterpret_cast<const char*>(from.data()),
                                        from.size() * sizeof(State));
                      const auto ran = e2e::run({.argv = *runner_of((there / "probe").string()),
                                                 .cwd = there,
                                                 .input = std::move(input),
                                                 .timeout = std::chrono::minutes{2}});
                      expect(fatal(e2e::succeeded(ran)));
                      expect(fatal(ran.out.size() ==
                                   instructions.size() * (4 + from.size() * sizeof(State))))
                          << "the program wrote " << ran.out.size() << " bytes";

                      std::vector<std::uint32_t> words(instructions.size());
                      std::memcpy(words.data(), ran.out.data(), words.size() * 4);
                      const auto* made = ran.out.data() + words.size() * 4;

                      std::vector<std::string> wrong;
                      std::size_t compared = 0;
                      for (std::size_t i = 0; i < instructions.size(); ++i) {
                          const auto name =
                              std::format("line {}: {} ({:08x})", instructions[i].line,
                                          instructions[i].text, words[i]);
                          const auto program = aarch64::lift_one(words[i], 0x1000);
                          if (!program) {
                              wrong.push_back(name + ": not read: " + program.error());
                              continue;
                          }
                          const bool any_nan = numbers_only(instructions[i].text);
                          for (std::size_t s = 0; s < from.size(); ++s) {
                              State processor;
                              std::memcpy(&processor,
                                          made + (s * instructions.size() + i) * sizeof(State),
                                          sizeof(State));
                              ir::Machine machine;
                              const auto results =
                                  ir::run(*program, 0, arguments_of(from[s]), machine);
                              if (!results) {
                                  wrong.push_back(name + ": " + results.error().what);
                                  break;
                              }
                              if (auto found = difference(processor, *results, any_nan);
                                  !found.empty()) {
                                  wrong.push_back(std::format("{}, state {}:{}", name, s, found));
                                  break;
                              }
                              ++compared;
                          }
                      }
                      metric("instructions", static_cast<double>(instructions.size()), "");
                      // The first of each mnemonic: enough to see every kind that differs.
                      std::string report;
                      std::set<std::string> named;
                      for (const auto& each : wrong) {
                          const auto from_here = each.find(": ") + 2;
                          if (named
                                  .insert(
                                      each.substr(from_here, each.find(' ', from_here) - from_here))
                                  .second)
                              report += each + "\n";
                      }
                      expect(wrong.empty()) << wrong.size() << " of " << instructions.size()
                                            << " instructions differ\n"
                                            << report;
                      expect(compared > 0u);
                  };
              }};
