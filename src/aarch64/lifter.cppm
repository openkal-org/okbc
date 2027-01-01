// What the files of the decoder share: how the registers and flags of aarch64 are written as the
// variables of an okir function, and the lifter that reads one function's instructions into them.
module okbc.aarch64:lifter;

import std;
import okbc.image;
import okbc.ir;
import okbc.parallel;

namespace okbc::aarch64 {

using ir::Op;
using ir::Type;
using ir::Value;

// ── the variables ──

inline constexpr std::uint32_t kX = 0;  // x0 … x30
inline constexpr std::uint32_t kSp = 31;
inline constexpr std::uint32_t kVector = 32;              // v0 … v31
inline constexpr std::uint32_t kFlagA = 64, kFlagB = 65;  // what the flags are of
inline constexpr std::uint32_t kFlagC = 66;  // the carry that went in, or whether a condition held
inline constexpr std::uint32_t kNzcv = 67;   // the four bits, where nothing else says them
inline constexpr std::uint32_t kFloatA = 68, kFloatB = 69;  // what a comparison of floats is of
inline constexpr std::uint32_t kLocals = 70;

// The words a task keeps: the thread register, and the registers that pass floats and vectors into
// a call and out.
inline constexpr std::int64_t kThreadSlot = ir::word::thread, kVectorSlot = ir::word::vectors;
inline constexpr std::int64_t kMonitorAddressSlot = ir::word::monitor_address,
                              kMonitorValueSlot = ir::word::monitor_value,
                              kMonitorHighSlot = ir::word::monitor_high;
// The frame pointer and the link register, which a call hands to what saves them: a function that
// unwinds or goes back reads them out of the frames in the memory.
inline constexpr std::int64_t kFrameSlot = ir::word::frame, kLinkSlot = ir::word::link;

// How a function of the image is called inside the module: x0 … x8 and sp in, x0 and x1 out.
inline constexpr std::uint32_t kArguments = 9;
inline constexpr std::uint32_t kSystemCall = 0xd4000001;  // svc #0

// What the flags are of, at a place in a function.
struct Flags {
    enum What : std::uint8_t { unknown, add, sub, logic, adc, floats, packed };
    What what{unknown};
    bool wide{true};          // of 64 bits, or of 32
    bool conditional{false};  // `ccmp`: only where the condition in `kFlagC` held, else `otherwise`
    std::uint8_t otherwise{0};  // the four bits where it did not
    bool operator==(const Flags&) const = default;
};

// ── reading a word ──

constexpr std::uint32_t field(std::uint32_t word, int high, int low) {
    return (word >> low) & ((2u << (high - low)) - 1);
}
constexpr bool bit(std::uint32_t word, int at) {
    return (word >> at) & 1;
}
constexpr std::int64_t sign_extend(std::uint64_t value, int bits) {
    const auto up = 64 - bits;
    return static_cast<std::int64_t>(value << up) >> up;
}

// What a word does to the order of instructions.
struct Flow {
    enum Kind : std::uint8_t {
        next,
        jump,
        conditional,
        call,
        call_register,
        leave,
        jump_register,
        stop
    };
    Kind kind{next};
    std::uint64_t target{0};  // of `jump`, `conditional` and `call`
    unsigned reg{0};          // of `call_register` and `jump_register`
};
// The call of the instruction behind it, which a linker writes for a function that is not there:
// what it does is what `adr x30, .+4` does.
constexpr std::uint32_t kCallsNext = 0x94000001, kLinksNext = 0x1000003e;
Flow flow_of(std::uint32_t word, std::uint64_t address);
bool moves_sp(std::uint32_t word);  // whether an instruction writes the stack pointer

// The flags a word leaves; nothing where it leaves them as they were.
std::optional<Flags> flags_left(std::uint32_t word);

// The immediate of a logical instruction: a run of ones, rotated, repeated; nothing where the
// fields say none.
std::optional<std::uint64_t> bit_mask(unsigned n, unsigned immr, unsigned imms, bool wide);

// ── what functions keep of the processor's convention ──

// Registers as bits: x0 … x30, sp (31) and the flags (32); v0 … v31 in a word of their own.
struct Registers {
    std::uint64_t general{0};
    std::uint32_t vector{0};
    constexpr Registers operator|(Registers other) const {
        return {general | other.general, vector | other.vector};
    }
    constexpr Registers operator&(Registers other) const {
        return {general & other.general, vector & other.vector};
    }
    constexpr Registers& operator|=(Registers other) {
        return *this = *this | other;
    }
    constexpr Registers without(Registers other) const {
        return {general & ~other.general, vector & ~other.vector};
    }
    constexpr bool any() const {
        return general || vector;
    }
    bool operator==(const Registers&) const = default;
};

// A register that holds what lay in the frame a function was gone into with: at `offset` from the
// stack pointer or the frame pointer (`base`: 31, 29) it was entered with.
struct FromFrame {
    std::uint8_t to{0}, base{0};
    std::int64_t offset{0};
    auto operator<=>(const FromFrame&) const = default;
};

// What a function does that those who call it see.
struct Effects {
    Registers takes;    // not arguments, whose values at its entry it makes something of
    Registers changes;  // that may hold something else where it returns
    Registers gives;    // that may hold a value its instructions made, after the last of its calls
    Registers wants;    // that pass arguments, and may be read before they are written
    bool returns{false};
    // Of a part of a function held apart, that is gone into with the frame there and takes it down:
    // how far the stack pointer is moved where it returns (nothing: not always as far), and the
    // registers it takes back from that frame.
    std::optional<std::int64_t> moves{0};
    std::vector<FromFrame> restores;
    bool operator==(const Effects&) const = default;
};

// The registers an instruction that is no branch reads, and those it writes.
struct Uses {
    Registers reads, writes;
};
Uses uses_of(std::uint32_t word);

// What is handed to a function that keeps no convention, and how far it moves the stack pointer.
struct Handed {
    Registers those;
    std::int64_t moves{0};
};

// A function of one run of instructions from its beginning to its end.
struct Straight {
    // How its last instruction goes: to where it was called from, to another activation, or on to a
    // function whose return is its own.
    enum Last : std::uint8_t { returns, leaves, on };
    std::uint64_t begin{0}, end{0};
    Last last{returns};
};

struct Convention {
    std::vector<Effects> effects;  // of each function of the image
    // Of each, whether some of it could not be told: it is taken to keep the convention there.
    std::vector<bool> untold;
    std::vector<std::optional<Straight>> straight;
    // The calls and branches whose function is put in there, by their addresses, and those where
    // one that does not keep the convention cannot be, with why.
    std::unordered_set<std::uint64_t> put_in;
    std::unordered_map<std::uint64_t, std::string> refused;
    // Of each function that keeps no convention and is no run to be put in: every register that it,
    // and what it goes on to, reads or writes. They go to it and come back through the memory
    // (`Lifter::hand`).
    std::unordered_map<std::uint32_t, Handed> handed;
    // Whether a function takes what is no argument, changes a register a call keeps, or takes down
    // a frame that it did not make.
    bool unconventional(std::uint32_t function) const;
    // Whether it leaves something in a register that a call need not keep.
    bool sets_scratch(std::uint32_t function) const;
};

// ── what the whole image says ──

struct Context {
    const image::Image& image;
    std::uint64_t base{0};
    bool placed{false};   // a library: its addresses are counted from where its runner places it
    bool binds{false};    // it goes together with other images as it is loaded, each by itself
    bool written{false};  // code a program wrote as it ran (written.cpp)
    // The function of the module that each function of the image is, by the address it begins at.
    std::unordered_map<std::uint64_t, std::uint32_t> function_at;
    // The pointers of the image's data, by the address of the word that holds each.
    std::unordered_map<std::uint64_t, const image::Pointer*> pointer_at;
    // Of `Image::systems`: the function that finds each, by its number in the module.
    std::unordered_map<std::uint32_t, std::uint32_t> area_found_by;
    // The number in the module of each import of the image (kNone: not a function), and the first
    // that is one of the module's imports rather than a function of its own.
    std::vector<std::uint32_t> callee_of_import;
    std::uint32_t first_import{0};
    std::uint32_t clock{ir::kNone};    // the import that gives the time, where the image asks it
    bool hears{false};                 // some of `Image::systems` has a function to be told
    ir::Signature internal;            // of a function of the image
    ir::Signature external;            // of an import
    std::uint32_t signature_index{0};  // of `internal`, for calls through an address
    // Of each of the functions that stand for a name of another image, from `first_bound' on.
    std::uint32_t first_bound{ir::kNone}, bound{0};
    // Whether exceptions pass through frames of this image, so that every call hands on the frame
    // and link registers; and the functions that save their registers to be gone back to, as
    // `setjmp` does, by their numbers.
    bool frames{false};
    std::unordered_set<std::uint32_t> saving;
    // What stands behind the call of `setjmp` in a function that hands its own return address on to
    // it, as musl's `sigsetjmp` does: the activation that is gone back to is its caller's.
    std::vector<image::Range> behind;
    // Whether the program can begin a copy of itself (`kal_space_start`), on whose engine stack
    // none of the caller's activations are. Each activation then writes what it holds to a record
    // as a `copy` passes it on the way out, and is made anew from that record behind the same call.
    bool copies{false};
    std::uint32_t starts_copy{ir::kNone};  // the function that begins one
    std::uint32_t next{ir::kNone};         // and the one that makes the next activation anew
    std::vector<bool> leads;  // of each function of the image: whether one may be begun beneath it
    const Convention* convention{nullptr};  // none while it is being found
    std::vector<bool> returns;              // of each function of the image: `may_return`
    // The numbers, as `target_of` gives them, of the imports that end a program.
    std::unordered_set<std::uint32_t> ends;
    // The addresses of code the image's data points at, sorted.
    std::span<const std::uint64_t> pointed;
    // The addresses that two instructions in a row make (ADRP, ADD), sorted: where something of the
    // image's data begins.
    std::span<const std::uint64_t> referred;
    // Of instruction words read ahead: which of x0 … x30 each writes (bits 0 to 30) and reads
    // (bits 32 to 62).
    const std::unordered_map<std::uint32_t, std::uint64_t>* used{nullptr};
    // Of each function of the image: which of x0 … x18 and x30 it, or what it goes on to, may
    // write. A compiler that knows its callee keeps values in the others across the call.
    const std::vector<std::uint32_t>* clobbered{nullptr};

    // Whether a function of the module calls one of another image, by its name.
    bool is_bound(std::uint32_t function) const {
        return function >= first_bound && function - first_bound < bound;
    }
    // An address of the image, in a function that is being built.
    ir::Value address_in(ir::Builder& build, std::uint64_t address) const {
        const auto at = static_cast<std::int64_t>(base + address);
        return placed ? build.make(ir::Op::place, ir::Type::i64, {}, at)
                      : build.constant(ir::Type::i64, at);
    }
    std::uint32_t word_at(std::uint64_t address) const {
        std::uint32_t out = 0;
        if (address + 4 <= image.memory.size())
            std::memcpy(&out, image.memory.data() + address, 4);
        return out;
    }
};

// Where a call goes: a function of the module or an import, or nothing.
struct Target {
    std::uint32_t callee{ir::kNone};
    bool imported{false};
};
// Whether instructions stand around `address`, looked at from `begin` on at the earliest, or
// constants that read as some here and there (find.cpp).
bool is_code(const image::Image& image, std::uint64_t begin, std::uint64_t address);

// The place of written code whose address the instructions at `at` make, if they make one.
std::optional<std::uint64_t> made_within(const Context& context, std::uint64_t at);
Target target_of(const Context& context,
                 std::uint64_t address);  // through a stub of the procedure linkage table
// The function whose address the word at `at` holds.
Target held_at(const Context& context, std::uint64_t at);

// `used` and `clobbered`: what `Context` is to say of them, filled before anything is read by them.
Convention convention_of(const Context& context, std::span<const image::Function> functions,
                         std::span<const std::uint64_t> limits, Pool& pool,
                         std::unordered_map<std::uint32_t, std::uint64_t>& used,
                         std::vector<std::uint32_t>& clobbered,
                         const std::function<void(std::uint32_t, std::uint32_t)>& found);

// Where the addresses of the instructions that are put in lie: past any image's. Each is one of the
// image's, run in the place of a call or a branch to its function.
inline constexpr std::uint64_t kPutInAt = std::uint64_t{1} << 62;

// Whether the call through a register at `at` is that of a thread-local variable's descriptor, as
// the ABI writes it: `adrp x0; ldr xN, [x0, #:lo12:]; add x0, x0, #:lo12:; blr xN`. What it calls
// keeps every register but x0, x30 and the flags, and the compiler keeps values in them across it.
// A call of another kind written so changes nothing by being taken for one: a compiled program
// reads after a call no register that the call may have changed.
bool calls_descriptor(const Context& context, std::uint64_t at);
// What an ADRP at `at` makes.
std::uint64_t page_of(std::uint32_t word, std::uint64_t at);
// The address of the descriptor whose function is called so at `at`.
std::uint64_t descriptor_at(const Context& context, std::uint64_t at);

// Which of x0 … x30 an instruction writes and reads, as `Context::used` says it.
std::uint64_t general_used(std::uint32_t word);

// Of each function of the image, whether a call of it may come back: false only where no way
// through it reaches a return or a jump through a register.
std::unordered_set<std::uint32_t> ending_imports(const Context& context);
std::vector<bool> may_return(const Context& context, std::span<const image::Function> functions,
                             std::span<const std::uint64_t> limits);

// A jump through a register, as the reading of its function found it. A call where it says
// nothing.
struct JumpTo {
    std::vector<std::uint64_t> places;  // of the function: a switch's cases, or what it may hold
    bool anywhere{false};               // to whichever of the landings the register says
    std::string_view why;               // a switch or a made address whose places are not known
};
// The jumps through a register of one function.
struct Jumps {
    std::map<std::uint64_t, JumpTo> at;
    // The places a jump that goes anywhere may come to: those marked (BTI), those the function
    // makes the address of and those the image's data points at. Sorted.
    std::vector<std::uint64_t> landings;
};
Jumps read_jumps(const Context& context, const image::Function& function, std::uint64_t end);

// ── one function ──

class Lifter {
public:
    // `free` is where in the memory what the function keeps there may lie. `written_vectors` and
    // `written_kept` are what an earlier reading of the function found it to write. `jumps`, where
    // given, is where the reading of its jumps is kept for every lifting of it under one context.
    Lifter(const Context& context, const image::Function& function, std::uint64_t end,
           std::uint32_t written_vectors, std::uint64_t free = 0, std::uint32_t written_kept = 0,
           std::optional<Jumps>* jumps = nullptr)
        : context_{context},
          function_{function},
          end_{end},
          written_{written_vectors},
          saved_{written_kept},
          jumps_{jumps ? *jumps : own_jumps_},
          free_{free},
          build_{function.name, context.internal, context.base + function.address} {
        for (std::uint32_t i = 0; i < kLocals; ++i)
            build_.local(i >= kVector && i < kVector + 32 ? Type::v128
                         : i == kFlagC || i == kNzcv      ? Type::i32
                         : i >= kFloatA                   ? Type::f64
                                                          : Type::i64);
    }

    // The function, with a trap where an instruction or a branch could not be read, each said in
    // `problems`.
    ir::Function lift();
    std::expected<ir::Function, std::string>
    single(std::uint32_t word);  // one instruction, every register in and out
    // The blocks of the function, and where each may go on within it.
    struct Node {
        std::uint64_t begin{0}, end{0};
        std::vector<std::uint64_t> after;
    };
    std::vector<Node> graph();
    const std::vector<std::pair<std::uint64_t, std::string>>& problems() const {
        return problems_;
    }
    std::uint32_t written_vectors() const {
        return written_now_;
    }  // the vector registers its instructions write
    // The registers a call keeps that they write: x19 … x28 in bits 0 to 9, v8 … v15 in bits 10
    // to 17.
    std::uint32_t written_kept() const {
        return saved_now_;
    }
    // What the function keeps in the memory, from `free`: of a jump through a register whose table
    // is not known, which of the places it may come to each instruction is. Empty where it needs
    // none.
    const std::vector<std::byte>& kept_in_memory() const {
        return map_;
    }
    // The instructions that were read as such: those control comes to.
    void reached(std::vector<image::Range>& into) const {
        for (const auto& [start, block] : blocks_)
            if (block.begin < kPutInAt)  // what is put in is read where its function is
                into.push_back({block.begin, block.end});
    }
private:
    // An instruction put in: what it is, where in the image it lies, and where it goes; `links`
    // where it goes into a run put in as a call would, and `through` where it calls in a run's
    // last call's place, which goes back where the run was called from.
    struct Placed {
        std::uint32_t word{0};
        std::uint64_t real{0};
        Flow flow;
        bool links{false}, through{false};
    };
    std::uint32_t word_of(std::uint64_t at) const;
    std::uint64_t real_of(std::uint64_t at) const;
    Flow flow_at(std::uint64_t at) const;
    std::uint64_t limit_of(std::uint64_t at) const;  // where what `at` is of ends
    bool inside(std::uint64_t at) const;             // of this function, or put into it
    bool links(std::uint64_t at) const {
        return at >= kPutInAt ? placed_[(at - kPutInAt) / 4].links : linking_.contains(at);
    }
    bool through(std::uint64_t at) const {
        return at >= kPutInAt && placed_[(at - kPutInAt) / 4].through;
    }
    // The flow of the call or branch at `at` of the function, as it is when its function is put in.
    Flow resolve(std::uint64_t at);
    // The function put in: where its first instruction lies. `after`: where a call of it goes on;
    // nothing for a branch, whose function returns for this one.
    std::uint64_t put(std::uint32_t function, std::optional<std::uint64_t> after,
                      std::vector<std::uint32_t>& within);
    std::vector<Placed> placed_;
    std::vector<std::uint64_t> placed_end_;  // of each placed instruction: where its run ends
    std::map<std::uint64_t, Flow> redirected_;
    std::set<std::uint64_t> linking_;
    // The blocks of the function, found by following where its instructions go.
    struct Block {
        std::uint64_t begin{0}, end{0};
        std::vector<std::uint64_t> after;  // the blocks it goes to, by their beginnings
        std::vector<std::uint64_t> table;  // of a switch: the target of each entry
        bool anywhere{false};              // a jump to whichever of `landings_` its register says
        std::uint64_t table_low{0};
        ir::Block at{ir::kNone};
        Flags flags_in, flags_out;
    };
    void discover();
    // Where the jump at `at` goes.
    JumpTo jump_through(std::uint64_t at);
    void jump_anywhere(Value address);  // to the instruction of the function the register names, or
                                        // to another function
    // 16 bytes changed as one, under the lock: `compare` and `store` of two doublewords, with every
    // other such change shut out. Gives what was there.
    std::pair<Value, Value> change_pair(Value address, Value expected_low, Value expected_high,
                                        Value low, Value high, Value on);
    // Where the function can be come back into: after a call of one that saves its registers, and
    // where its table of exceptions says. `sets` are the variables holding what the registers held
    // at such a call.
    struct Resume {
        std::uint64_t address{0};
        std::vector<std::pair<std::uint32_t, std::uint32_t>>
            sets;  // (register's variable, the one its value is kept in)
    };
    void find_resumes();
    void enter_resumes();
    // Copies of the program (`Context::copies`).
    bool leads(const Target& target) const;  // whether a copy may be begun beneath a call of it
    // What the activation's record holds of it: the registers a call keeps, the frame and stack
    // pointers, what was kept at calls of `setjmp`, by their slots (`ir::record`).
    std::vector<std::pair<std::int64_t, std::uint32_t>> held_variables() const;
    void hold(Value site);  // before a call that a copy may be begun beneath
    void enter_anew();
    // The function that makes the system call at `at`, where the image has one.
    std::optional<std::uint32_t> system_called(std::uint64_t at) const;
    // Of each system call that a copy may be begun beneath, by the address behind it: what it
    // leaves as it was, and the code behind it reads, of the registers a call does not keep. They
    // are handed through the memory, as to a function that keeps no convention.
    void find_across();
    std::map<std::uint64_t, Handed> across_;
    // Loops keep the one way in that they have, their header. What enters one elsewhere — an
    // activation made anew behind a call in it, or come back into at a landing pad — goes by the
    // header, which is told where to go on.
    void find_loops();
    const std::vector<std::uint64_t>& loops_of(std::uint64_t address) const;
    // The headers that control from `from` (nothing: from outside the blocks) passes to reach `to`.
    std::vector<std::uint64_t> entered(std::optional<std::uint64_t> from, std::uint64_t to) const;
    void find_routes();
    ir::Block block_to(std::uint64_t address);  // from the block being written
    void write_routes();
    void write(const Block& block);
    bool saves(const Target& target) const {
        return !target.imported && context_.saving.contains(target.callee);
    }
    void hand_on(Value link, bool to_saving);  // the frame and link registers, before a call
    void
    watch(std::uint32_t word);  // whether this block replaces sp with what it reads from the memory
    void flags_through();

    // One instruction, not a branch. False where it is not known; `why` says more.
    bool instruction(std::uint32_t word);
    bool data_immediate(std::uint32_t word);
    bool data_register(std::uint32_t word);
    bool system(std::uint32_t word);
    bool load_store(std::uint32_t word);
    bool load_store_register(std::uint32_t word);
    bool load_store_pair(std::uint32_t word);
    bool load_literal(std::uint32_t word);
    bool exclusive(std::uint32_t word);
    bool atomic(std::uint32_t word);
    bool vector_structures(std::uint32_t word);
    bool scalar_float(std::uint32_t word);
    bool vector(std::uint32_t word);
    std::optional<bool> crypto(std::uint32_t word);  // nothing where it is none of these
    Value rotated(Value value, int right) {
        return two(Op::rotr, value, wide_constant(build_.type_of(value) == Type::i64, right));
    }
    bool vector_copy(std::uint32_t word);
    bool vector_immediate(std::uint32_t word);
    bool vector_shift(std::uint32_t word);
    bool vector_permute(std::uint32_t word);
    bool vector_table(std::uint32_t word);
    bool vector_three(std::uint32_t word);
    bool vector_long(std::uint32_t word);
    bool vector_two(std::uint32_t word);
    bool vector_across(std::uint32_t word);
    bool vector_element(std::uint32_t word);
    Value pairwise(Value one, Value other, int lane, Op op, bool whole);
    Value upper_half_into(Value low, Value narrowed);
    Value spread(Value of, int index, int lane);
    std::pair<Value, Value> pairs_of(Value one, Value other, int lane, bool whole);
    Value saturating(Value one, Value other, int lane, bool adds, bool by_sign);
    Value shifted_by(Value one, Value other, int lane, int count, bool by_sign, bool rounds,
                     bool saturates);
    Value doubling_high(Value one, Value other, int lane, bool rounds);
    Value carryless(Value one, Value other, int lane, int bits);
    Value dot(Value one, Value other, bool by_sign);
    Value times_extended(Value one, Value other, int lane);  // FMULX
    Value lanes_number(Value one, Value other, int lane,
                       bool greatest);  // a number is taken over a quiet NaN
    Value scalar_number(Value one, Value other, bool greatest);
    Value to_odd(Value value);  // a double rounded to a single's bits, to odd where it is not exact
    Value splat_of(std::int64_t value, int lane) {
        return build_.make(Op::splat, Type::v128, {lane == 8 ? i64(value) : i32(value)}, 0,
                           static_cast<std::uint8_t>(lane));
    }
    Value lanes_by(Op op, Value value, int by, int lane) {
        return build_.make(op, Type::v128, {value, i32(by)}, 0, static_cast<std::uint8_t>(lane));
    }

    void end_block(const Block& block, const Flow& flow);
    void call(const Target& target);
    void call_through(Value address);
    void call_at(std::uint64_t address);  // what begins there, of the image or of other code
    // What a thread has of the variables of the image that the instruction being read is of: its
    // number among `Image::systems`. `area`: where the calling thread's begins, asked for once and
    // then held in a word of the task.
    std::optional<std::uint32_t> system_here() const;
    Value area(std::uint32_t which);
    // A descriptor's call that what the front end noted tells the end of; false: of any other.
    bool describe();
    // A system call, by the function that the front end wrote for it; false: there is none.
    bool call_system();
    // What `calls` calls changes no register but x0.
    void keeping(const std::function<void()>& calls);
    // The registers of a call that keeps no convention: below the stack pointer of the call, where
    // no function has anything, each at a place of its own.
    const Handed* handed_to(const Target& target) const;
    void hand(const Registers& those, Value stack, Value link);
    void take_back(const Registers& those, Value stack);
    void take_back(const Handed& from);  // after the call: where the stack pointer is then
    void before_call();
    void after_call();
    // Gives x0 and x1, the vector results in their words, and what the function was handed, but
    // where what it went on to `gave_back' that.
    void leave(bool gave_back = false);
    void tail(std::uint64_t address);
    void leave_to(std::uint32_t address);  // for another activation, by the register of its address

    // What could not be read, at the instruction being read: the block ends in a trap there.
    bool fail(std::string why) {
        problems_.push_back({real_of(now_), std::move(why)});
        stopped_ = true;
        return false;
    }

    // ── values ──
    Value constant(Type type, std::int64_t value) {
        return build_.constant(type, value);
    }
    Value i64(std::int64_t value) {
        return build_.constant(Type::i64, value);
    }
    Value placed_at(std::uint64_t address) {  // an address of the image
        return context_.address_in(build_, address);
    }
    Value i32(std::int64_t value) {
        return build_.constant(Type::i32, value);
    }
    Value wide_constant(bool wide, std::int64_t value) {
        return wide ? i64(value) : i32(value);
    }
    static Type width(bool wide) {
        return wide ? Type::i64 : Type::i32;
    }
    Value two(Op op, Value one, Value other) {
        return build_.make(op, build_.type_of(one), {one, other});
    }
    Value add(Value one, Value other) {
        return two(Op::add, one, other);
    }
    Value compare(Op op, Value one, Value other) {
        return build_.make(op, Type::i32, {one, other});
    }
    Value one_of(Op op, Value value) {
        return build_.make(op, build_.type_of(value), {value});
    }
    Value complement(Value value) {
        return two(Op::bit_xor, value, wide_constant(build_.type_of(value) == Type::i64, -1));
    }
    Value select(Value on, Value one, Value other) {
        return build_.make(Op::select, build_.type_of(one), {on, one, other});
    }
    Value invert(Value one) {
        return build_.make(Op::eq, Type::i32, {one, i32(0)});
    }  // of an i32 that is 0 or 1
    Value trunc(Value value) {
        return build_.type_of(value) == Type::i64 ? build_.make(Op::trunc, Type::i32, {value})
                                                  : value;
    }
    Value extend(Value value, bool by_sign, int from, Type to) {
        return build_.make(by_sign ? Op::extend_s : Op::extend_u, to, {value}, from);
    }
    Value zero_extend(Value value) {
        return build_.type_of(value) == Type::i32 ? extend(value, false, 32, Type::i64) : value;
    }
    Value shift_by(Op op, Value value, std::uint32_t amount) {
        return amount ? two(op, value, wide_constant(build_.type_of(value) == Type::i64, amount))
                      : value;
    }

    // ── registers; 31 is zero, or sp where the instruction says so ──
    Value x(unsigned reg) {
        return reg == 31 ? i64(0) : build_.get(Type::i64, kX + reg);
    }
    Value w(unsigned reg) {
        return reg == 31 ? i32(0) : build_.get(Type::i32, kX + reg);
    }
    Value reg(unsigned reg_, bool wide) {
        return wide ? x(reg_) : w(reg_);
    }
    Value x_or_sp(unsigned reg) {
        return build_.get(Type::i64, reg == 31 ? kSp : kX + reg);
    }
    Value reg_or_sp(unsigned reg_, bool wide) {
        return wide ? x_or_sp(reg_) : build_.get(Type::i32, reg_ == 31 ? kSp : kX + reg_);
    }
    void wrote(unsigned reg) {  // of the general registers, those a call keeps
        if (reg >= 19 && reg <= 28)
            saved_now_ |= 1u << (reg - 19);
    }
    void set(unsigned reg, Value value) {
        wrote(reg);
        if (reg != 31)
            build_.set(kX + reg, value);
    }
    void set_or_sp(unsigned reg, Value value) {
        wrote(reg);
        build_.set(reg == 31 ? kSp : kX + reg, value);
    }
    Value v(unsigned reg) {
        return build_.get(Type::v128, kVector + reg);
    }
    void set_v(unsigned reg, Value value) {
        if (reg < 8)
            written_now_ |= 1u << reg;
        if (reg >= 8 && reg < 16)
            saved_now_ |= 1u << (10 + reg - 8);
        build_.set(kVector + reg, value);
    }
    // The low part of a vector register as a scalar of `bytes`: an integer, or a float.
    Value scalar(unsigned reg, int bytes, bool floating);
    void set_scalar(unsigned reg, Value value);  // the rest of the register 0
    // A number of half precision, by its bits, as one of single precision; and the bits of the
    // half nearest to a number of single or double precision, the even one of two.
    Value from_half(Value bits);
    Value to_half(Value value);
    Value zero_vector() {
        return build_.vector({});
    }
    // All ones in the lowest `bytes`.
    Value low_bytes(int bytes) {
        std::array<std::uint8_t, 16> ones{};
        for (int i = 0; i < bytes; ++i)
            ones[static_cast<std::size_t>(i)] = 0xff;
        return build_.vector(ones);
    }
    Value low_half() {
        return low_bytes(8);
    }
    // The register takes the lowest `bytes` of the value, and 0 above.
    void finish(unsigned reg, Value value, int bytes) {
        set_v(reg, bytes == 16
                       ? value
                       : build_.make(Op::vector_and, Type::v128, {value, low_bytes(bytes)}));
    }
    Value in_lanes(Op op, Value one, Value other, int lane) {
        return build_.make(op, Type::v128, {one, other}, 0, static_cast<std::uint8_t>(lane));
    }
    Value in_lanes(Op op, Value one, int lane) {
        return build_.make(op, Type::v128, {one}, 0, static_cast<std::uint8_t>(lane));
    }
    Value lane_of(Value vector_, int index, int lane, bool by_sign = false) {
        return build_.make(by_sign ? Op::lane_s : Op::lane, lane == 8 ? Type::i64 : Type::i32,
                           {vector_}, index, static_cast<std::uint8_t>(lane));
    }
    Value with_lane(Value vector_, int index, int lane, Value value) {
        return build_.make(Op::replace, Type::v128, {vector_, value}, index,
                           static_cast<std::uint8_t>(lane));
    }
    Value bitwise(Op op, Value one, Value other) {
        return build_.make(op, Type::v128, {one, other});
    }

    // ── flags ──
    void set_flags(Flags flags, Value a, Value b);
    Value condition(unsigned cond);  // an i32: whether it holds here
    Value condition_of(unsigned cond, const Flags& flags);
    Value four_bits(const Flags& flags);  // N Z C V as the bits 3 to 0 of an i32
    static bool holds_of_bits(unsigned cond, unsigned nzcv);

    // ── memory ──
    Value load(Value address, std::int64_t offset, int bytes, Type type, bool by_sign);
    void store(Value address, std::int64_t offset, int bytes, Value value);

    const Context& context_;
    const image::Function& function_;
    std::uint64_t end_;      // where the next function begins
    std::uint32_t written_;  // the vector registers of the eight that its instructions write
    std::uint32_t saved_;    // the registers a call keeps that they write
    std::uint32_t saved_now_{0};
    std::set<std::uint64_t> entries_;  // behind the calls a copy may be begun beneath
    std::map<std::uint64_t, std::vector<std::uint64_t>>
        loops_;  // of each block, the headers of the loops about it, the outermost first
    std::map<std::uint64_t, std::uint32_t> ways_;  // the places entered by a header, from 1
    std::vector<std::uint64_t> way_to_;            // and the place of each
    // Of a header: for each of those that pass it, the next header or the place itself.
    std::map<std::uint64_t, std::map<std::uint32_t, std::uint64_t>> routes_;
    std::map<std::uint64_t, ir::Block> route_at_;  // where a header sends what is told where
    std::map<std::pair<std::uint64_t, std::uint32_t>, ir::Block>
        entering_;                     // (header, way): tells the header and goes there
    std::optional<std::uint64_t> at_;  // the block being written
    std::uint32_t told_{0};            // the variable that says where to go on, 0: nowhere
    std::optional<Jumps> own_jumps_;
    std::optional<Jumps>& jumps_;  // read when the first jump through a register is met
    std::vector<Resume> resumes_;
    std::uint32_t read_from_memory_{
        0};  // registers loaded in this block through a base that is no frame's
    const Handed* handed_{nullptr};  // what this function is handed, if it is
    std::uint32_t constant_{0};      // registers given a constant in this block
    bool replaces_sp_{false};
    std::optional<Value> moves_sp_by_;  // what was added to sp in this block, where it is known
                                        // only as the function runs
    bool tail_{false};                  // the call being written does not come back here
    // The places a jump that goes anywhere may come to, as `Jumps::landings` says them.
    std::vector<std::uint64_t> landings_;
    std::uint64_t free_{0};
    std::vector<std::byte> map_;
    // Where more than one jump of the function goes anywhere, they go by one block, which finds
    // the place the register names: the ways are then as many as the jumps and the places.
    bool shared_{false};
    ir::Block dispatch_{ir::kNone};
    std::uint32_t jumped_{0};  // the variable that holds the address jumped to

    // ── code that a program wrote as it ran (written.cpp) ──

    void begin_written();
    std::uint64_t code_begin() const;
    void go_by(Value address, bool returns);
    void go_out(Value address);
    void write_ways_on();
    bool goes_out_{false};        // it goes to where it is not known
    std::uint32_t left_by_{0};    // the variable of the address that it is left by,
    std::uint32_t returning_{0};  // and that of whether it goes on by a return
    std::uint32_t written_now_{0};
    ir::Builder build_;
    std::map<std::uint64_t, Block> blocks_;  // by where each begins
    Flags flags_;                            // here
    std::uint64_t now_{0};                   // the address of the instruction being read
    std::vector<std::pair<std::uint64_t, std::string>> problems_;
    std::set<std::uint64_t> refused_;  // the jumps through a register that cannot be followed
    bool stopped_{false};
};

}  // namespace okbc::aarch64
