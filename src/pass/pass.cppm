// What makes okir do the same with less. Each takes a function and leaves one that does what it
// did; `optimise` runs them over a module, and the verifier after each.
export module okbc.pass;

import std;
import okbc.ir;

export namespace okbc::pass {

// Every loop entered at one place only, on the form with variables: a loop entered at several is
// given a block that sends each way in on to where it was going.
void reduce(ir::Function& function);

// The variables of a function made values: each block takes as parameters what is read in it or
// after it before it is written, as wide as it is read. A variable read before it is written
// anywhere is 0.
void values(ir::Function& function);

// Values worked out ahead where they can be, parameters that only ever get one value taken out,
// what nothing uses dropped (a load too: what a program that stays within its memory does is the
// same), blocks that only follow one another made one.
void simplify(ir::Function& function, const ir::Module& program);

// Parameters that get one value and what nothing uses, out; nothing else.
void tidy(ir::Function& function);

// The loops in which the program does not hear that it is asked for something (`Op::hear`): those
// of a few instructions, in which the question costs as much as the work. One with another loop or
// a call in it hears, and so does one that looks at one place of the memory at every turn, as what
// goes on until it is told does. Whether one was found.
bool settle_loops(ir::Function& function);

// Writes of a task's vector words with what they hold already, out.
void skip_held(ir::Function& function);

// Over the whole module: each of its first `narrowable` functions takes what it reads and gives
// what some caller uses, where that saves more than it costs. A narrowed one stays callable through
// an address, by a function of the module's signature 0 that calls it. It is done in steps, each
// but the deciding one function at a time, so that no more than one function need be held: each
// says what follows from what of its callees' and its own parameters and results, the module is
// decided from that, and each is rewritten.
struct Summary {
    // (what a place follows from, the place): a place is a parameter or a result of a function;
    // some always hold.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> follows;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> calls;  // (callee, how often)
    std::uint8_t passed{0};  // the results handed back as taken, a bit each
    std::uint8_t frame{0};   // the frame's words it reads: the pointer 1, the link 2
};
Summary summarize(const ir::Function& function, std::uint32_t at, std::uint32_t narrowable);

// What each of the first `narrowable` functions keeps, a bit for each parameter and result of its
// signature, and which of them keep less than the whole.
struct Narrowed {
    std::vector<std::uint16_t> takes;
    std::vector<std::uint8_t> gives;
    std::vector<std::uint32_t> narrowed;
    std::vector<std::uint8_t> frame;  // of every function, the frame's words it reads
};
Narrowed decide(std::span<const Summary> summaries, const ir::Module& declared,
                std::uint32_t narrowable);
ir::Signature signature_of(const ir::Module& declared, const Narrowed& narrowed, std::uint32_t at);
// One function rewritten: its calls as their callees now take them and with only the frame's words
// those read, its own signature as it is now. `before` is how many functions the module has before
// the functions that stand for the narrowed ones are added after them, which is where the imports
// are numbered from.
void apply(ir::Function& function, std::uint32_t at, const Narrowed& narrowed,
           std::uint32_t before);
// The function of signature `uniform` that calls the narrowed function `target`, number `at`.
ir::Function through(const ir::Function& target, std::uint32_t at, const ir::Signature& uniform,
                     const Narrowed& narrowed);
// All of it at once over a module.
void narrow(ir::Module& program, std::uint32_t narrowable);

// What a function goes through before the module is narrowed (loops given one way in, variables
// made values, the dead weight out) and after it, each step verified against the module's
// declarations.
std::expected<void, ir::Problem> prepare(ir::Function& function, const ir::Module& program,
                                         bool narrowing);
std::expected<void, ir::Problem> finish(ir::Function& function, const ir::Module& program);

// All of them over every function of a module, verified after each.
std::expected<void, ir::Problem> optimise(ir::Module& program, std::uint32_t narrowable = 0);

}  // namespace okbc::pass
