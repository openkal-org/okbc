// okir: the form of a program between what it is read from and what it is written as. It names no
// processor: a value has a type and is given once (SSA), a block takes parameters, an address is an
// i64. Every operation is defined for every input; docs/spec/okir.md states each. The form is
// okbc's own and is not kept between versions.
//
// A function is flat: its blocks, instructions, operands and values lie in arrays and name each
// other by index, so that it can be handed on, copied and compared as bytes.
export module okbc.ir;

import std;

export namespace okbc::ir {

enum class Type : std::uint8_t { none, i32, i64, f32, f64, v128 };

using Value = std::uint32_t;
using Block = std::uint32_t;
inline constexpr std::uint32_t kNone = 0xffff'ffff;

// The words of a task by number (`slot_get`, `slot_set`). A module in which a copy of the program
// can be begun (see `Function::entries`) has `resume` as well.
namespace word {
inline constexpr std::int64_t thread = 0, vectors = 1;  // v0 … v7 in words 1 … 8
inline constexpr std::int64_t monitor_address = 9, monitor_value = 10, monitor_high = 11;
inline constexpr std::int64_t frame = 12, link = 13;  // x29 and x30, as a call hands them on
inline constexpr std::int64_t resume =
    14;  // the record the next activation is made anew from, or 0
inline constexpr std::uint32_t plain = 14, with_resumption = 15;  // how many there are
// From here on, where the image has such: what the task has of the variables of threads of each
// image, or 0 where that is not known.
inline constexpr std::int64_t areas = with_resumption;
inline constexpr std::int64_t most = 1024;
}  // namespace word

// How far below the stack pointer code may have put what it goes on with beside the arguments of a
// call, for what it goes to: registers that no call hands over. Until that has begun nothing else
// is written there.
inline constexpr std::int64_t handed_below = 768;

// Words among the first 65536 bytes of the memory, where nothing of an image lies, that every
// module over it shares: the one that 16 bytes are changed under, which wasm cannot do in one, and
// the one that stops the program, and before it the one that says that the program is asked for
// something, which are read as one; whether it hears that now; and the numbers of the images that
// lie in each part of the memory (docs/spec/module.md, M-21, M-29, M-26).
namespace low {
inline constexpr std::uint64_t changes = 108, lock = 112, hearing = 116, asked = 120, stop = 124,
                               images = 32768;
}  // namespace low

// What an activation keeps in its record for a copy of the program to make it anew with, by number
// (`hold`, `held`). The lower halves of v8 … v15 are kept, as a call keeps them.
namespace record {
inline constexpr std::int64_t x19 = 0;  // x19 … x28
inline constexpr std::int64_t fp = 10, sp = 11;
inline constexpr std::int64_t d8 = 12;  // v8 … v15
inline constexpr std::int64_t site =
    20;  // which call the activation was in, or -1: one left behind
inline constexpr std::int64_t kept = 21;  // from here, what was kept at the calls of `setjmp`
}  // namespace record

enum class Op : std::uint8_t {
    constant,  // the bits of `immediate`
    place,     // an address of what is placed where its runner says: `immediate` past that
    // Two integers of one type.
    add,
    sub,
    mul,
    mul_high_s,
    mul_high_u,
    div_s,
    div_u,
    bit_and,
    bit_or,
    bit_xor,
    shl,
    shr_s,
    shr_u,
    rotr,
    // One integer.
    clz,
    ctz,
    byte_swap,
    bit_reverse,  // `ctz`: the zeros below the lowest one; of 0, the width, as `clz`
    popcount,     // the ones
    // The lowest `immediate` bits of an integer, widened; an i64 cut to its lower half.
    extend_s,
    extend_u,
    trunc,
    // A run of bits: `immediate` is where it begins, `extra` how many there are.
    bits_s,
    bits_u,
    bits_insert,
    // An i32, 0 or 1.
    eq,
    ne,
    lt_s,
    lt_u,
    le_s,
    le_u,
    carry_add,
    overflow_add,
    overflow_sub,
    select,  // the second where the first is not 0, else the third
    // Memory: an address, `immediate` added to it, `extra` bytes. A load widens (`load_s` by the
    // sign).
    load,
    load_s,
    store,
    // The same, at once for every task, in one order for all of them.
    atomic_load,
    atomic_store,
    atomic_add,
    atomic_and,
    atomic_or,
    atomic_xor,
    atomic_swap,  // gives what was there
    atomic_cas,   // (address, expected, new): stores `new` where `expected` was, and gives what was
                  // there
    fence,
    memory_copy,  // (to, from, count): as if through a copy of its own
    memory_fill,  // (to, byte, count)
    // The variables of a function, numbered by `immediate`: what a decoder writes registers as.
    // `okbc.pass` makes them values; nothing after it meets them.
    get,
    set,
    // The words a task keeps besides its memory, numbered by `immediate`. Word 0 is the thread's.
    slot_get,
    slot_set,
    call,  // of `callee`: a function of the module or, from `Module::functions.size()`, an import
    call_indirect,  // of the function at the address the first operand gives; `callee` is the
                    // signature's index
    // Floating point (IEEE 754, round to nearest even). Of type v128, the same in every lane of
    // `extra` bytes.
    f_add,
    f_sub,
    f_mul,
    f_div,
    f_min,
    f_max,
    f_neg,
    f_abs,
    f_sqrt,
    f_ceil,
    f_floor,
    f_trunc,
    f_nearest,
    f_fma,  // one rounding: the first times the second, plus the third
    f_eq,
    f_lt,
    f_le,  // an i32, or in lanes all ones or 0
    convert_s,
    convert_u,  // an integer to the nearest float
    truncate_s,
    truncate_u,  // a float to an integer, toward zero, held to what fits; of a NaN, 0
    f_demote,
    f_promote,
    bitcast,  // the same bits as another type of the same width
    // Vectors of 16 bytes, in lanes of `extra` bytes.
    vector,  // the bytes of `Function::wide[immediate]`
    splat,   // an integer in every lane
    lane,
    lane_s,   // the lane numbered `immediate`, widened by zeros, or by its sign
    replace,  // (vector, integer): the lane numbered `immediate` replaced
    shuffle,  // of the 32 bytes of two, those `Function::wide[immediate]` names; 0 for 32 and up
    pick,  // of the bytes of the first, those the bytes of the second name; 0 where there is none
    vector_and,
    vector_or,
    vector_xor,
    vector_andnot,
    vector_not,
    bit_select,  // (mask, ones, zeros): each bit of `ones` where the mask has 1, else of `zeros`
    lanes_add,
    lanes_sub,
    lanes_mul,
    lanes_eq,
    lanes_lt_s,
    lanes_lt_u,
    lanes_le_s,
    lanes_le_u,  // a comparison's lane is all ones or 0
    lanes_min_s,
    lanes_min_u,
    lanes_max_s,
    lanes_max_u,
    lanes_shl,
    lanes_shr_s,
    lanes_shr_u,  // every lane by an i32, modulo the lane's width
    lanes_neg,
    lanes_abs,
    lanes_popcount,
    lanes_add_sat_s,
    lanes_add_sat_u,
    lanes_sub_sat_s,
    lanes_sub_sat_u,
    lanes_avg_u,  // (a + b + 1) / 2
    lanes_q15,    // (a × b + 0x4000) >> 15 of signed lanes of 2 bytes, held to their range
    lanes_dot,  // of signed lanes of 2 bytes: the two products of each pair added, into lanes of 4
    // The lower or the upper half of the lanes of the half width, each widened to `extra` bytes.
    widen_low_s,
    widen_low_u,
    widen_high_s,
    widen_high_u,
    // The lanes of two vectors, of `extra` bytes, held to half of it: the first's below, the
    // second's above.
    narrow,
    narrow_s,
    narrow_u,
    aes_sub,
    aes_unsub,  // every byte of a vector through the S-box of AES, or back through it
    carryless,  // (i64, i64) → v128: the product of the two as polynomials over GF(2)
    crc,  // (i32, i64) → i32: from the first, the reflected CRC by the polynomial `immediate` of
          // the lowest `extra` bytes of the second
    // Leaving activations from the middle and coming back into one (see `Function::resumes`).
    protect,   // (i64): the stack pointer the activation was entered with; it may be come back into
               // from now
    leave_to,  // (address, sp, x0, x1): out of this activation and those above, into the innermost
               // that resumes there
    resumed,   // i32: which of `resumes` the activation was come back into, from 1; 0 on a first
               // entry
    caught,    // i64: what it was come back with, x0 (`immediate` 0) or x1 (1)
    // A copy of the program (see `Function::entries`).
    hold,    // (value): what the activation keeps at `immediate` of its record, through the call
             // that follows
    held,    // (i64 record): what the record holds at `immediate`
    unwind,  // (i64): out of every activation, each writing its record below what the address names
    hear,    // (i64 sp): at the head of a loop, where the program is asked for something: the
             // function whose address is at the address `immediate` is called, its stack ending
             // at sp
    count_
};

struct Instruction {
    Op op{Op::constant};
    Type type{Type::none};  // of the result, or of what is stored
    std::uint8_t result_count{0};
    std::uint8_t extra{0};
    std::uint32_t operand_first{0}, operand_count{0};  // in `Function::operands`
    Value result{kNone};                               // the first; the others follow it
    std::uint32_t callee{kNone};
    std::int64_t immediate{0};
    std::uint64_t address{0};  // of the instruction it was read from
};

enum class End : std::uint8_t { none, jump, branch, choose, give, trap };

// Where a block goes on, and what it gives the block there.
struct Edge {
    Block to{kNone};
    std::uint32_t argument_first{0}, argument_count{0};  // in `Function::operands`
};

struct BlockBody {
    Value parameter{kNone};
    std::uint32_t parameter_count{0};
    std::uint32_t instruction_first{0}, instruction_count{0};
    // How it ends. `jump`: one edge. `branch`: `on` is not 0, the first; else the second. `choose`:
    // the edge numbered `on`, the last where there is none. `give`: the operands are the function's
    // results.
    End end{End::none};
    Value on{kNone};
    std::uint32_t edge_first{0}, edge_count{0};
    std::uint32_t operand_first{0}, operand_count{0};
    std::uint64_t address{0};  // of the instruction that ends it
};

struct Signature {
    std::vector<Type> takes, gives;
    bool operator==(const Signature&) const = default;
};

struct Function {
    std::string name;
    std::uint64_t address{0};
    Signature signature;
    std::vector<Type> locals;  // the variables `get` and `set` name
    std::vector<BlockBody>
        blocks;  // the first is where it begins: its parameters are the function's
    std::vector<Instruction> instructions;
    std::vector<Value> operands;
    std::vector<Edge> edges;
    std::vector<Type> values;                        // the type of each
    std::vector<std::array<std::uint8_t, 16>> wide;  // the constants of vectors
    // A function that can be come back into: a `leave.to` thrown while an activation of it runs, to
    // one of `resumes` with a stack pointer below what `protect` was given, ends what runs above
    // and begins the function again at its first block, `resumed` saying which. Its parameters are
    // as given; the variables keep their values.
    std::vector<std::uint64_t> resumes;
    std::vector<std::uint32_t>
        kept;  // the variables that stay variables, for a resumed activation to go on with
    // The addresses behind its calls under which a copy of the program may be begun, in order. A
    // function with any writes its record where an `unwind` passes, from what it holds, and begins
    // by reading `word::resume`: 0, or the record it is made anew from.
    std::vector<std::uint64_t> entries;

    std::span<const Value> operands_of(const Instruction& of) const {
        return std::span(operands).subspan(of.operand_first, of.operand_count);
    }
    std::span<const Value> operands_of(const BlockBody& of) const {
        return std::span(operands).subspan(of.operand_first, of.operand_count);
    }
    std::span<const Value> arguments_of(const Edge& of) const {
        return std::span(operands).subspan(of.argument_first, of.argument_count);
    }
    std::span<const Edge> edges_of(const BlockBody& of) const {
        return std::span(edges).subspan(of.edge_first, of.edge_count);
    }
    std::span<const Instruction> instructions_of(const BlockBody& of) const {
        return std::span(instructions).subspan(of.instruction_first, of.instruction_count);
    }
};

struct Import {
    std::string name;
    Signature signature;
};

struct Data {
    std::uint64_t address{0};
    std::vector<std::byte> bytes;
};

struct Export {
    std::string name;
    std::uint32_t function{kNone};
};

struct Module {
    std::vector<Function> functions;
    std::vector<Import> imports;
    std::vector<Signature> signatures;  // of the calls through an address
    std::vector<Data> data;
    std::vector<Export> exports;  // the functions a runner calls by name
    // The addresses a call may go to that is not to a name, and the function each is.
    std::map<std::uint64_t, std::uint32_t> callable;

    const Signature* signature_of(std::uint32_t callee) const {
        if (callee < functions.size())
            return &functions[callee].signature;
        const auto at = callee - functions.size();
        return at < imports.size() ? &imports[at].signature : nullptr;
    }
};

// What is wrong, and where: the function, and the address the code there was read from.
struct Problem {
    std::string function;
    std::uint64_t address{0};
    std::string what;
};

// ── writing one ──

// A function built front to back: a block is opened, filled and ended before the next.
class Builder {
public:
    explicit Builder(std::string name, Signature signature, std::uint64_t address = 0);

    Block block(std::span<const Type> parameters = {});  // made, not opened
    Block block(std::initializer_list<Type> parameters) {
        return block(std::span(parameters.begin(), parameters.size()));
    }
    void open(Block at);
    bool is_open() const {
        return open_ != kNone;
    }
    Value parameter(Block of, std::uint32_t index) const {
        return function_.blocks[of].parameter + index;
    }
    void read_from(std::uint64_t address) {
        address_ = address;
    }
    std::uint32_t local(Type type);  // a new variable
    Type type_of_local(std::uint32_t variable) const {
        return function_.locals[variable];
    }

    Value constant(Type type, std::int64_t bits);
    Value vector(const std::array<std::uint8_t, 16>& bytes);
    Value shuffle(Value one, Value other, const std::array<std::uint8_t, 16>& bytes);
    Value make(Op op, Type type, std::initializer_list<Value> operands, std::int64_t immediate = 0,
               std::uint8_t extra = 0);
    // An operation that gives nothing.
    void act(Op op, Type type, std::initializer_list<Value> operands, std::int64_t immediate = 0,
             std::uint8_t extra = 0);
    // The operation `like`, of other operands: what a rewriter copies an operation with. Gives its
    // first result.
    Value repeat(const Instruction& like, std::span<const Value> operands,
                 std::span<const Type> results);
    Value get(Type type, std::uint32_t local) {
        return make(Op::get, type, {}, local);
    }
    void set(std::uint32_t local, Value value) {
        act(Op::set, type_of(value), {value}, local);
    }
    void store(Type type, Value address, Value value, std::int64_t offset, std::uint8_t bytes);
    // The first result; the others follow it.
    Value call(std::uint32_t callee, const Signature& signature, std::span<const Value> arguments);
    Value call_indirect(Value address, std::uint32_t signature_index, const Signature& signature,
                        std::span<const Value> arguments);

    void jump(Block to, std::span<const Value> arguments = {});
    void branch(Value on, Block then, std::span<const Value> then_arguments, Block otherwise,
                std::span<const Value> otherwise_arguments);
    void branch(Value on, Block then, Block otherwise) {
        branch(on, then, {}, otherwise, {});
    }
    void choose(Value on, std::span<const std::pair<Block, std::vector<Value>>>
                              edges);  // the last: where none is numbered so
    void give(std::span<const Value> results);
    void trap();

    Type type_of(Value value) const {
        return function_.values[value];
    }
    Function finish() && {
        return std::move(function_);
    }
private:
    Value values(std::span<const Type> types);
    std::uint32_t keep(std::span<const Value> operands);
    Edge edge(Block to, std::span<const Value> arguments);
    void ends(End how, Value on, std::span<const Edge> edges);
    void add(Instruction made);

    Function function_;
    Block open_{kNone};
    std::uint64_t address_{0};
};

// The instructions of each block in an order that follows from what the function computes, and the
// values numbered by it: the same function, however it was made.
void canonical(Function& function);

// Whether an operation reads what may change (memory, a word of a task, a variable), and whether it
// changes something.
bool reads_state(Op op);
bool writes_state(Op op);

// ── what an operation is ──

std::string_view name_of(Op op);
std::string_view name_of(Type type);
int width_of(Type type);  // in bits
bool has_result(Op op);   // of a call, its signature says
// An operation whose result follows from its operands alone: it reads nothing else and does nothing
// else.
bool is_pure(Op op);

// A value as it runs: an i32 or an f32 is in the lowest 32 bits, the rest 0; `high` is a vector's
// alone.
using Bits = std::uint64_t;
struct Word {
    Bits low{0}, high{0};
    constexpr Word() = default;
    constexpr Word(Bits bits, Bits more = 0) : low{bits}, high{more} {}
    constexpr bool operator==(const Word&) const = default;
};

// What a pure operation of `function` gives, of operands of the types given; nothing for one that
// is not pure. The interpreter and every pass that works a value out ahead go by this alone.
std::optional<Word> evaluate(const Function& function, const Instruction& each,
                             std::span<const Word> operands, std::span<const Type> types);

// ── reading one ──

std::string print(const Module& program);
std::string print(const Function& function, const Module& program);
std::expected<Module, Problem> parse(std::string_view text);  // what `print` wrote, or a person

// What does not hold of a module, all of it: a value used before it is given, a type that does not
// fit, a block that does not end, an edge that leads nowhere, a call that no signature fits.
std::vector<Problem> verify(const Module& program);
std::vector<Problem> verify(const Module& program, const Function& function);

// The block every way to each block goes through last (its own index for the first), kNone for one
// never reached.
std::vector<Block> dominators(const Function& function);

// ── running one ──

struct Machine {
    std::span<std::byte> memory;  // addresses 0 and up
    std::vector<Word> slots;      // the task's words; made as long as they are asked
    std::uint64_t steps{0}, most_steps{1'000'000'000};
    std::function<std::expected<std::vector<Word>, std::string>(const Import&,
                                                                std::span<const Word>, Machine&)>
        imports;
};

// What the module says is done, one operation after another: slow, and what every back end is held
// to.
std::expected<std::vector<Word>, Problem> run(const Module& program, std::uint32_t function,
                                              std::span<const Word> arguments, Machine& machine);

}  // namespace okbc::ir
