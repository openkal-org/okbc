// What each function of an image keeps of the processor's convention, and what becomes of one that
// keeps less. A compiler's outliner moves runs of instructions into functions of their own, which
// keep no convention: they set registers their caller goes on with, leave it the flags, read the
// registers a call keeps. Assembly written by hand does as it likes. A call is translated as one
// only where what is called takes nothing but its arguments, leaves the registers a call keeps as
// it found them, and leaves nothing that the caller reads after it. Where not, and the function is
// one run of instructions to its end, it is put in where it is called; another is handed the
// registers it touches, and gives them back, through the memory; where that cannot be either, the
// place is refused. Of a function with branches, what is found on some way only is none of these:
// it is counted, and the function is taken to keep the convention.
//
// A function is judged by what it does itself, by the runs put in it, and by what those it calls
// are proved to take and to change, where it has not saved that.
module okbc.aarch64;

import std;
import okbc.image;
import okbc.ir;
import okbc.parallel;
import :lifter;

namespace okbc::aarch64 {

namespace {

using ir::Op;

// The registers as bits of `Registers`: x0 … x30, sp and the flags, then v0 … v31.
constexpr unsigned kStack = 31, kFlagsAt = 32, kVectorAt = 33, kRegisters = 65;

constexpr Registers only(unsigned at) {
    return at < kVectorAt ? Registers{std::uint64_t{1} << at, 0}
                          : Registers{0, std::uint32_t{1} << (at - kVectorAt)};
}
constexpr Registers general(unsigned first, unsigned last) {
    Registers out;
    for (unsigned r = first; r <= last; ++r)
        out |= only(r);
    return out;
}
constexpr Registers vectors(unsigned first, unsigned last) {
    Registers out;
    for (unsigned r = first; r <= last; ++r)
        out |= only(kVectorAt + r);
    return out;
}
// What carries into a call: x0 … x8, x18 (the platform's), sp, the link register, and v0 … v7.
constexpr Registers kArguments = general(0, 8) | only(18) | only(30) | only(kStack) | vectors(0, 7);
// What a call keeps: x19 … x29, sp, the lower halves of v8 … v15.
constexpr Registers kPreserved = general(19, 29) | only(kStack) | vectors(8, 15);
// What a call gives back in its registers, and the link register.
constexpr Registers kResults = general(0, 1) | only(30) | only(18) | vectors(0, 3);
// The registers that may pass an argument.
constexpr Registers kPassing = general(0, 8) | vectors(0, 7);
// What a call may leave anything in.
constexpr Registers kClobbered =
    general(0, 17) | only(30) | only(kFlagsAt) | vectors(0, 7) | vectors(16, 31);
// What a call of a thread-local variable's descriptor changes.
constexpr Registers kDescribed = only(0) | only(30) | only(kFlagsAt);

template <class Call>
void each_of(Registers of, const Call& call) {
    for (auto bits = of.general; bits; bits &= bits - 1)
        call(static_cast<unsigned>(std::countr_zero(bits)));
    for (auto bits = of.vector; bits; bits &= bits - 1)
        call(kVectorAt + static_cast<unsigned>(std::countr_zero(bits)));
}

// `one` plus `other`, or less it. The numbers an image computes with may be any, and go round the
// end as the processor's do.
constexpr std::int64_t sum(std::int64_t one, std::int64_t other, bool less = false) {
    const auto a = static_cast<std::uint64_t>(one), b = static_cast<std::uint64_t>(other);
    return static_cast<std::int64_t>(less ? a - b : a + b);
}

// ── one instruction ──

// What an instruction does to the registers and the stack, read off the okir it is read into.
struct Step {
    enum Kind : std::uint8_t { copy, constant, sum, difference, load, other };
    struct Write {
        std::uint8_t to{0};
        Kind kind{other};
        std::uint8_t from{0}, with{0};  // of `copy`, `sum` and `difference`
        std::int64_t number{0};         // added; the constant; which access
        Registers flows;                // the registers whose values go into it
    };
    struct Access {
        std::uint8_t base{255};  // the register the address is, plus `offset`; 255: none
        std::int64_t offset{0};
        std::uint8_t bytes{0};
        std::int16_t stored{-1};  // of a store, the register stored as it is (a vector: its lower
                                  // part); -1: none
        Registers flows;          // of one that is not, the registers whose values go into it
        bool stores{false};
    };
    std::vector<Write> writes;
    std::vector<Access> accesses;
    Registers sinks;  // values that reach addresses, or memory other than a register stored whole
    Registers reads;  // every register read
    Registers whole;  // every register written
};

Step step_of(std::uint32_t word) {
    Step out;
    if (word == kSystemCall) {  // x0 … x5 and x8 go to the system, and x0 comes back
        Registers asked;
        asked.general = 0x13f;
        out.sinks = out.reads = asked;
        out.whole = only(0);
        out.writes.push_back({0, Step::other, 0, 0, 0, asked});
        return out;
    }
    const auto made = lift_one(word, 0);
    if (!made)
        return out;  // the translation traps here
    const auto& function = made->functions[0];
    struct Expression {
        Step::Kind kind{Step::other};
        std::uint8_t from{0}, with{0};
        std::int64_t number{0};
        Registers flows;
    };
    std::vector<Expression> of(function.values.size());
    std::vector<Expression> variables(function.locals.size());
    const auto& first = function.blocks.front();
    for (std::uint32_t i = 0; i < first.parameter_count; ++i)
        of[first.parameter + i] = {Step::copy, static_cast<std::uint8_t>(i), 0, 0, only(i)};
    // An instruction of more than one block (a loop of a compare-and-swap): what it sets, from
    // anything it gets; its values are not followed.
    const auto one_block = function.blocks.size() == 1;
    const auto initial = [&](const ir::Instruction& it) {
        const auto value = function.operands_of(it)[0];
        return value >= first.parameter && value < first.parameter + first.parameter_count;
    };
    Registers got, set_by_it;
    const auto register_of = [](std::int64_t variable) -> std::optional<unsigned> {
        if (variable == kNzcv)
            return kFlagsAt;
        if (variable >= 0 && variable <= kStack)
            return static_cast<unsigned>(variable);
        if (variable >= kVector && variable < kVector + 32)
            return kVectorAt + static_cast<unsigned>(variable - kVector);
        return std::nullopt;  // what the flags are of, held apart
    };
    for (const auto& block : function.blocks)
        for (const auto& it : function.instructions_of(block)) {
            const auto operands = function.operands_of(it);
            const auto expression = [&](std::size_t k) -> const Expression& {
                return of[operands[k]];
            };
            const auto flows_of_all = [&] {
                Registers all;
                for (const auto each : operands)
                    all |= of[each].flows;
                return all;
            };
            Expression result;
            result.flows = flows_of_all();
            if (it.op != Op::get && it.op != Op::set)
                got |= result.flows;
            const auto is = [&](std::size_t k, Step::Kind kind) {
                return expression(k).kind == kind;
            };
            switch (it.op) {
                case Op::constant:
                    result = {Step::constant, 0, 0, it.immediate, {}};
                    break;
                case Op::get:
                    result = variables[static_cast<std::size_t>(it.immediate)];
                    break;
                case Op::set:
                    variables[static_cast<std::size_t>(it.immediate)] = expression(0);
                    if (const auto at = register_of(it.immediate); at && !initial(it))
                        set_by_it |= only(*at), got |= expression(0).flows;
                    continue;
                case Op::add:
                case Op::sub:
                    {
                        const bool adds = it.op == Op::add;
                        if (is(0, Step::copy) && is(1, Step::constant))
                            result = {Step::copy, expression(0).from, 0,
                                      sum(expression(0).number, expression(1).number, !adds),
                                      result.flows};
                        else if (is(0, Step::constant) && is(1, Step::constant))
                            result = {Step::constant,
                                      0,
                                      0,
                                      sum(expression(0).number, expression(1).number, !adds),
                                      {}};
                        else if (is(0, Step::copy) && is(1, Step::copy) && !expression(0).number &&
                                 !expression(1).number)
                            result = {adds ? Step::sum : Step::difference, expression(0).from,
                                      expression(1).from, 0, result.flows};
                        break;
                    }
                case Op::bit_or:
                    if (is(0, Step::constant) && expression(0).number == 0)
                        result = expression(1);
                    else if (is(1, Step::constant) && expression(1).number == 0)
                        result = expression(0);
                    break;
                case Op::bitcast:
                    result = expression(0);
                    break;
                case Op::lane:
                    if (is(0, Step::copy) && expression(0).from >= kVectorAt && it.immediate == 0)
                        result = expression(0);
                    break;
                case Op::load:
                case Op::load_s:
                    {
                        Step::Access access;
                        if (is(0, Step::copy))
                            access.base = expression(0).from,
                            access.offset = sum(expression(0).number, it.immediate);
                        access.bytes = it.extra;
                        out.sinks |= expression(0).flows, out.reads |= expression(0).flows;
                        result = {Step::load,
                                  0,
                                  0,
                                  static_cast<std::int64_t>(out.accesses.size()),
                                  {}};
                        out.accesses.push_back(access);
                        break;
                    }
                case Op::store:
                    {
                        Step::Access access;
                        access.stores = true;
                        if (is(0, Step::copy))
                            access.base = expression(0).from,
                            access.offset = sum(expression(0).number, it.immediate);
                        access.bytes = it.extra;
                        const auto& value = expression(1);
                        if (value.kind == Step::copy && value.number == 0)
                            access.stored = value.from;
                        else
                            access.flows = value.flows;
                        out.sinks |= expression(0).flows;
                        out.reads |= expression(0).flows | value.flows;
                        out.accesses.push_back(access);
                        continue;
                    }
                default:
                    // What gives nothing hands its operands to memory or the system.
                    if (!it.result_count)
                        out.sinks |= result.flows, out.reads |= result.flows;
                    break;
            }
            for (std::uint32_t k = 0; k < it.result_count; ++k)
                of[it.result + k] = k ? Expression{Step::other, 0, 0, 0, result.flows} : result;
        }
    if (!one_block) {
        for (const auto& block : function.blocks) {
            if (block.on != ir::kNone)
                got |= of[block.on].flows;
            for (const auto& edge : function.edges_of(block))
                for (const auto value : function.arguments_of(edge))
                    got |= of[value].flows;
        }
        out.sinks |= got;
        out.reads |= got;
        each_of(set_by_it, [&](unsigned at) {
            out.whole |= only(at);
            out.writes.push_back({static_cast<std::uint8_t>(at), Step::other, 0, 0, 0, got});
        });
        return out;
    }
    const auto given = function.operands_of(function.blocks.back());
    for (std::size_t i = 0; i < given.size() && i < kRegisters; ++i) {
        const auto& value = of[given[i]];
        const auto at = static_cast<unsigned>(i);
        if (value.kind == Step::copy && value.from == at && value.number == 0)
            continue;  // left as it was
        out.reads |= value.flows;
        out.whole |= only(at);
        out.writes.push_back({static_cast<std::uint8_t>(at), value.kind, value.from, value.with,
                              value.number, value.flows});
    }
    return out;
}

// ── a function ──

// What a register holds, as far as the frame is concerned.
struct Held {
    enum Kind : std::uint8_t { entry, constant, loaded, other };
    Kind kind{other};
    std::uint8_t of{0};  // of `entry`: whose value at the entry, plus `number`
    std::int64_t number{0};
    bool operator==(const Held&) const = default;
};
struct Slot {
    std::int64_t offset{0};  // from the stack pointer at the entry
    std::uint8_t bytes{8};
    std::int16_t of{-1};   // the register whose value at the entry it holds as it was
    std::int64_t past{0};  // with this added to it: a place of the frame, kept by a run put in
    Registers holds;       // whose values at the entry it may hold
    bool operator==(const Slot&) const = default;
};
struct State {
    bool reached{false};
    std::array<Held, 32> value{};               // x0 … x30, sp
    std::array<Registers, kRegisters> holds{};  // whose values at the entry each may hold
    Registers changed;                          // vectors and flags that may hold something else
    Registers made;                             // that may hold a value made since the last call
    Registers unwritten;                        // of those that pass arguments, the ones that may
                                                // still hold what they were entered with
    std::vector<Slot> slots;                    // of the frame, by offset
    // The registers a call keeps that hold what lay in the frame that was there at the entry: a
    // part of a function takes back what the part before it saved. In order.
    std::vector<FromFrame> above;

    static State entry() {
        State out;
        out.reached = true;
        out.unwritten = kPassing;
        for (unsigned r = 0; r < 32; ++r)
            out.value[r] = {Held::entry, static_cast<std::uint8_t>(r), 0};
        for (unsigned r = 0; r < kRegisters; ++r)
            out.holds[r] = only(r);
        return out;
    }
    // Whether it changed.
    bool meet(const State& other) {
        if (!other.reached)
            return false;
        if (!reached) {
            *this = other;
            return true;
        }
        bool changed_any = false;
        for (unsigned r = 0; r < 32; ++r)
            if (!(value[r] == other.value[r])) {
                const Held joined{value[r].kind == Held::loaded &&
                                          other.value[r].kind == Held::loaded
                                      ? Held::loaded
                                      : Held::other,
                                  0, 0};
                if (!(value[r] == joined))
                    value[r] = joined, changed_any = true;
            }
        for (unsigned r = 0; r < kRegisters; ++r)
            if (const auto joined = holds[r] | other.holds[r]; !(joined == holds[r]))
                holds[r] = joined, changed_any = true;
        if (const auto joined = changed | other.changed; !(joined == changed))
            changed = joined, changed_any = true;
        if (const auto joined = made | other.made; !(joined == made))
            made = joined, changed_any = true;
        if (const auto joined = unwritten | other.unwritten; !(joined == unwritten))
            unwritten = joined, changed_any = true;
        if (above != other.above && std::erase_if(above, [&](const auto& each) {
                return !std::ranges::contains(other.above, each);
            }))
            changed_any = true;
        if (slots == other.slots)
            return changed_any;
        // Those in both, joined: both are by offset.
        std::vector<Slot> both;
        auto there = other.slots.begin();
        for (const auto& slot : slots) {
            while (there != other.slots.end() && there->offset < slot.offset)
                ++there;
            if (there == other.slots.end())
                break;
            if (there->offset != slot.offset)
                continue;
            auto joined = slot;
            joined.holds |= there->holds;
            if (joined.of != there->of || joined.past != there->past)
                joined.of = -1, joined.past = 0;
            joined.bytes = std::max(joined.bytes, there->bytes);
            both.push_back(joined);
        }
        if (both != slots)
            slots = std::move(both), changed_any = true;
        return changed_any;
    }
};

// What a run over a function finds.
struct Found {
    Registers sinks;  // whose values at the entry reach memory, an address, a condition, a result
    Registers changes;
    Registers gives;
    Registers wants;  // that pass arguments, and that its own instructions read before writing them
    // Calls of functions that are not put in, each with the registers that pass arguments still
    // unwritten at it: what that function reads of them, this one reads.
    std::vector<std::pair<std::uint32_t, Registers>> passed;
    Registers saved;  // whose values at the entry it keeps in its own frame
    Registers first;  // of `sinks`, those of its first block, which every way goes through
    std::optional<Straight::Last> last;  // of a single run, how its last instruction goes
    bool returns{false};
    std::optional<std::int64_t> moves{0};  // as of `Effects`, where a way out told it (`moved`)
    bool moved{false};
    bool is_run{false};  // of a single run
    std::vector<FromFrame> restores;
    std::vector<std::pair<std::int64_t, std::int64_t>> overwritten;  // of that frame, by the frame
                                                                     // pointer: from, to
};

struct Node {
    std::uint64_t begin{0}, end{0};
    std::vector<std::uint32_t> after;
};
struct Graph {
    struct Site {
        std::uint64_t begin{0}, end{0};
        std::uint32_t pad{0};  // the node
    };
    std::vector<Node> nodes;
    std::unordered_map<std::uint64_t, std::uint32_t> at;  // by where each begins
    std::vector<Site> sites;                              // where a call may pass an exception on
};

// A call that a function ends with does not come back: nothing is after it to come back to. So it
// is with a system call there, which ends the thread or the program.
bool is_call(std::uint32_t word, const Flow& flow) {
    return flow.kind == Flow::call || flow.kind == Flow::call_register || word == kSystemCall;
}

// Instructions of a run that can be put in: more are not the work of an outliner.
constexpr std::uint64_t kMostPutIn = 256;
constexpr int kDeepest = 8;  // of runs put in within runs
// Blocks of a function whose walk's buffers are kept.
constexpr std::size_t kMostKept = 512;

// Which of x0 … x30 a step writes and reads, as `Context::used` says it.
std::uint64_t general_of(const Step& step) {
    constexpr auto all = (std::uint64_t{1} << kStack) - 1;
    return (step.whole.general & all) | (step.reads.general & all) << 32;
}

class Analysis {
public:
    Analysis(const Context& context, std::span<const image::Function> functions,
             std::span<const std::uint64_t> limits, Pool& pool,
             std::unordered_map<std::uint32_t, std::uint64_t>& used,
             std::vector<std::uint32_t>& clobbered,
             const std::function<void(std::uint32_t, std::uint32_t)>& found)
        : context_{context},
          functions_{functions},
          limits_{limits},
          pool_{pool},
          used_{used},
          clobbered_{clobbered},
          found_{found},
          buffers_(pool.size()) {}

    Convention run() {
        const auto count = static_cast<std::uint32_t>(functions_.size());
        out_.effects.resize(count);
        out_.straight.resize(count);
        out_.untold.resize(count);
        read_words();
        find_clobbered();
        graphs_.resize(count);
        pool_.spread(count, [&](unsigned, std::uint32_t f) { graphs_[f] = graph_of(f); });
        pool_.spread(count, [&](unsigned, std::uint32_t f) {
            if (!context_.saving.contains(f))
                out_.straight[f] = straight_of(f);
        });
        summarise();
        find_handed();
        std::vector<Decided> decided(count);
        pool_.spread(count, [&](unsigned, std::uint32_t f) { decided[f] = decide(f); });
        for (auto& each : decided) {
            out_.put_in.insert(each.put_in.begin(), each.put_in.end());
            for (auto& [at, why] : each.refused)
                out_.refused.try_emplace(at, std::move(why));
        }
        // `setjmp` is a part of one that hands its own return address on to it: the instructions
        // behind the call go by registers that it keeps, which no call hands on.
        for (const auto& rest : context_.behind) {
            const auto at = rest.begin - 4;
            const auto saves = target_of(context_, flow_of(context_.word_at(at), at).target).callee;
            if ((out_.straight[saves] = straight_of(saves)))
                out_.put_in.insert(at);
            else
                out_.refused.try_emplace(at, "T-7: what saves its registers has branches, and the "
                                             "function goes on by them after it");
        }
        return std::move(out_);
    }
private:
    // The buffers of a walk, kept from one to the next so that nothing is allocated anew.
    struct Buffers {
        std::vector<State> arrivals;
        State running;
    };
    struct Decided {
        std::vector<std::uint64_t> put_in;
        std::vector<std::pair<std::uint64_t, std::string>> refused;
    };

    // What every instruction word of the image does, read once, ahead of the runs over it.
    void read_words() {
        std::unordered_set<std::uint32_t> seen;
        for (std::size_t f = 0; f < functions_.size(); ++f)
            for (auto at = functions_[f].address; at + 4 <= limits_[f]; at += 4)
                seen.insert(context_.word_at(at));
        const std::vector<std::uint32_t> words(seen.begin(), seen.end());
        seen = {};
        std::vector<Step> read(words.size());
        pool_.spread(static_cast<std::uint32_t>(words.size()),
                     [&](unsigned, std::uint32_t i) { read[i] = step_of(words[i]); });
        steps_.reserve(words.size());
        used_.reserve(words.size());
        for (std::size_t i = 0; i < words.size(); ++i) {
            used_.emplace(words[i], general_of(read[i]));
            steps_.emplace(words[i], std::move(read[i]));
        }
    }

    // What `Context::clobbered` says: of each function, what its own instructions write and what
    // the functions it goes to do. A call through a register, or of an import, may write all.
    void find_clobbered() {
        constexpr std::uint32_t all = 0x4007ffff;  // x0 … x18 and x30
        const auto count = static_cast<std::uint32_t>(functions_.size());
        clobbered_.assign(count, 0);
        std::vector<std::vector<std::uint32_t>> callers(count);
        // Whether the jump at `at` is the one of a switch, which goes on within its function: its
        // address is an entry of a table added to a base.
        const auto of_switch = [&](std::uint64_t at, std::uint64_t begin) {
            const auto reg = field(context_.word_at(at), 9, 5);
            if (at < begin + 8)
                return false;
            const auto added = context_.word_at(at - 4);
            if (((added & 0xff200000) != 0x8b000000 && (added & 0xffe00000) != 0x8b200000) ||
                field(added, 4, 0) != reg)
                return false;
            for (auto before = at - 8; before >= begin && before + 16 >= at; before -= 4)
                if ((context_.word_at(before) & 0x3b200c00) == 0x38200800)
                    return true;
            return false;
        };
        for (std::uint32_t f = 0; f < count; ++f) {
            const auto begin = functions_[f].address, end = limits_[f];
            auto& own = clobbered_[f];
            const auto goes = [&](std::uint64_t address) {
                const auto target = target_of(context_, address);
                if (target.imported || target.callee >= count)
                    own = all;
                else if (target.callee != f)
                    callers[target.callee].push_back(f);
            };
            bool on = true;
            for (auto at = begin; at + 4 <= end; at += 4) {
                const auto word = context_.word_at(at);
                const auto flow = flow_of(word, at);
                on = flow.kind == Flow::next || flow.kind == Flow::call ||
                     flow.kind == Flow::call_register || flow.kind == Flow::conditional;
                switch (flow.kind) {
                    case Flow::next:
                        if (const auto found = used_.find(word); found != used_.end())
                            own |= static_cast<std::uint32_t>(found->second) & all;
                        break;
                    case Flow::call:
                        own |= std::uint32_t{1} << 30;
                        goes(flow.target);
                        break;
                    case Flow::call_register:
                        own = calls_descriptor(context_, at) ? own | 0x40000001 : all;
                        break;
                    case Flow::jump:
                    case Flow::conditional:
                        if (flow.target < begin || flow.target >= end)
                            goes(flow.target);
                        break;
                    case Flow::jump_register:
                        if (!of_switch(at, begin))
                            own = all;
                        break;
                    case Flow::leave:
                    case Flow::stop:
                        break;
                }
            }
            if (on && context_.function_at.contains(end))
                goes(end);
        }
        std::vector<std::uint32_t> work(count);
        std::iota(work.begin(), work.end(), 0u);
        std::vector<bool> waiting(count, true);
        while (!work.empty()) {
            const auto f = work.back();
            work.pop_back();
            waiting[f] = false;
            for (const auto caller : callers[f]) {
                const auto joined = clobbered_[caller] | clobbered_[f];
                if (joined == clobbered_[caller])
                    continue;
                clobbered_[caller] = joined;
                if (!waiting[caller])
                    waiting[caller] = true, work.push_back(caller);
            }
        }
    }

    // What `word` does: as read ahead, or, of a word no function holds, as read now into `spare`.
    const Step& step(std::uint32_t word, Step& spare) const {
        const auto found = steps_.find(word);
        return found == steps_.end() ? spare = step_of(word) : found->second;
    }

    std::uint32_t function_at(std::uint64_t address) const {
        const auto found = context_.function_at.find(address);
        return found == context_.function_at.end() ? ir::kNone : found->second;
    }

    Graph graph_of(std::uint32_t f) const {
        Graph out;
        Lifter lifter{context_, functions_[f], limits_[f], 0};
        const auto blocks = lifter.graph();
        for (const auto& each : blocks) {
            out.at[each.begin] = static_cast<std::uint32_t>(out.nodes.size());
            out.nodes.push_back({each.begin, each.end, {}});
        }
        for (std::size_t i = 0; i < blocks.size(); ++i)
            for (const auto after : blocks[i].after)
                if (const auto found = out.at.find(after); found != out.at.end())
                    out.nodes[i].after.push_back(found->second);
        for (const auto& site : functions_[f].sites)
            if (const auto found = out.at.find(site.pad); found != out.at.end())
                out.sites.push_back({site.begin, site.end, found->second});
        std::ranges::sort(out.sites, {}, &Graph::Site::begin);
        return out;
    }

    // Whether function `f` is one run of instructions from its beginning to its end.
    std::optional<Straight> straight_of(std::uint32_t f) const {
        const auto begin = functions_[f].address, end = limits_[f];
        if (!functions_[f].pads.empty())
            return std::nullopt;
        const auto& graph = graphs_[f];
        for (auto at = begin; at < end && at < begin + 4 * kMostPutIn; at += 4) {
            const auto flow = flow_of(context_.word_at(at), at);
            switch (flow.kind) {
                case Flow::next:
                case Flow::call_register:
                    continue;
                case Flow::call:
                    // A call that is come back into cannot be put in.
                    if (const auto target = target_of(context_, flow.target);
                        !target.imported && context_.saving.contains(target.callee))
                        return std::nullopt;
                    continue;
                case Flow::conditional:
                    return std::nullopt;
                case Flow::jump:
                    if (flow.target >= begin && flow.target < end)
                        return std::nullopt;
                    return Straight{begin, at + 4};
                case Flow::jump_register:
                    for (const auto& node : graph.nodes)
                        if (at >= node.begin && at < node.end && !node.after.empty())
                            return std::nullopt;  // a switch
                    return Straight{begin, at + 4};
                case Flow::leave:
                case Flow::stop:
                    return Straight{begin, at + 4};
            }
        }
        if (end <= begin + 4 * kMostPutIn && end > begin)
            return Straight{begin, end};  // on into what follows, or a call that does not return
        return std::nullopt;
    }

    // ── one instruction on a state ──

    void apply(State& state, const Step& step, Found& found) const {
        const auto taken = [&](Registers of) {
            each_of(of, [&](unsigned r) { found.sinks |= state.holds[r]; });
        };
        taken(step.sinks);
        found.wants |= step.reads & state.unwritten;
        state.unwritten = state.unwritten.without(step.whole);
        const auto frame = [&](const Step::Access& access) -> std::optional<std::int64_t> {
            if (access.base >= 32)
                return std::nullopt;
            const auto& base = state.value[access.base];
            if (base.kind != Held::entry || base.of != kStack)
                return std::nullopt;
            return sum(base.number, access.offset);
        };
        // What the writes make, from what the registers held before the instruction.
        std::vector<FromFrame> above;
        // What the frame pointer of the entry reaches is the frame of who came here.
        const auto by_frame = [&](const Step::Access& access) -> std::optional<std::int64_t> {
            if (access.base >= 32)
                return std::nullopt;
            const auto& base = state.value[access.base];
            if (base.kind != Held::entry || base.of != 29)
                return std::nullopt;
            return sum(base.number, access.offset);
        };
        std::array<std::pair<Held, Registers>, 8> few;
        std::vector<std::pair<Held, Registers>> many;
        auto* made = few.data();
        if (step.writes.size() > few.size())
            many.resize(step.writes.size()), made = many.data();
        for (std::size_t i = 0; i < step.writes.size(); ++i) {
            const auto& write = step.writes[i];
            Held held;
            Registers holds;
            each_of(write.flows, [&](unsigned r) { holds |= state.holds[r]; });
            const auto of = [&](unsigned r) { return r < 32 ? state.value[r] : Held{}; };
            const auto moved = [](Held from, std::int64_t by, bool less = false) {
                if (from.kind == Held::entry || from.kind == Held::constant)
                    from.number = sum(from.number, by, less);
                else if (by)
                    from = {};
                return from;
            };
            switch (write.kind) {
                case Step::copy:
                    held = moved(of(write.from), write.number);
                    break;
                case Step::constant:
                    held = {Held::constant, 0, write.number};
                    break;
                case Step::sum:
                case Step::difference:
                    {
                        const auto one = of(write.from), other = of(write.with);
                        const bool adds = write.kind == Step::sum;
                        if (other.kind == Held::constant)
                            held = moved(one, other.number, !adds);
                        else if (adds && one.kind == Held::constant)
                            held = moved(other, one.number);
                        break;
                    }
                case Step::load:
                    {
                        const auto& access = step.accesses[static_cast<std::size_t>(write.number)];
                        holds = {};
                        const auto offset = frame(access);
                        const bool kept = access.bytes == 8 && (only(write.to) & kPreserved).any();
                        if (!offset) {
                            held = {Held::loaded, 0, 0};
                            if (const auto at = by_frame(access); at && kept)
                                above.push_back({write.to, 29, *at});
                            break;
                        }
                        const auto slot = std::ranges::find(state.slots, *offset, &Slot::offset);
                        if (slot == state.slots.end()) {
                            if (*offset >= 0 && kept)
                                above.push_back({write.to, kStack, *offset});
                            break;
                        }
                        holds = slot->holds;
                        if (slot->of >= 0 && (access.bytes == 8 || slot->of >= int{kVectorAt}))
                            held = {Held::entry, static_cast<std::uint8_t>(slot->of), slot->past};
                        break;
                    }
                case Step::other:
                    break;
            }
            made[i] = {held, holds};
        }
        for (const auto& access : step.accesses) {
            if (!access.stores)
                continue;
            const auto offset = frame(access);
            if (const auto at = by_frame(access))
                found.overwritten.push_back({*at, sum(*at, access.bytes)});
            const auto stored = access.stored;
            Slot slot;
            if (offset) {
                const auto low = *offset, high = sum(low, access.bytes);
                std::erase_if(state.slots, [&](const Slot& each) {
                    return each.offset < high && low < sum(each.offset, each.bytes);
                });
                slot.offset = low, slot.bytes = access.bytes;
            }
            // Stored into the function's own frame, a value is kept, not made something of.
            const bool own = offset && sum(*offset, access.bytes) <= 0;
            if (stored >= 0) {
                const auto r = static_cast<unsigned>(stored);
                slot.holds = state.holds[r];
                if (r < 32 && state.value[r].kind == Held::entry)
                    slot.of = state.value[r].of, slot.past = state.value[r].number;
                else if (r >= kVectorAt && !(state.changed & only(r)).any())
                    slot.of = static_cast<std::int16_t>(r);
                if (!own)
                    taken(only(r));
                else if (slot.of >= 0 && !slot.past)
                    found.saved |= only(static_cast<unsigned>(slot.of));
            } else {
                each_of(access.flows, [&](unsigned r) { slot.holds |= state.holds[r]; });
                if (!own)
                    taken(access.flows);
            }
            // Kept: what may be taken back as it was, and what may hold a value that matters.
            if (offset &&
                (access.bytes == 8 || access.bytes == 16 || slot.holds.without(kArguments).any()))
                state.slots.insert(std::ranges::lower_bound(state.slots, slot.offset, {},
                                                            &Slot::offset),
                                   slot);
        }
        for (std::size_t i = 0; i < step.writes.size(); ++i) {
            const auto to = step.writes[i].to;
            const auto& [held, holds] = made[i];
            state.holds[to] = holds;
            state.made |= only(to);
            if (!state.above.empty())
                std::erase_if(state.above, [&](const FromFrame& each) { return each.to == to; });
            if (to < 32) {
                state.value[to] = held;
            } else if (to >= kVectorAt && held.kind == Held::entry && held.of == to) {
                state.changed = state.changed.without(only(to));  // taken back as it was
                state.holds[to] = only(to);
            } else {
                state.changed |= only(to);
            }
        }
        for (const auto& each : above)
            put_above(state, each);
    }

    static void put_above(State& state, const FromFrame& made) {
        std::erase_if(state.above, [&](const FromFrame& each) { return each.to == made.to; });
        state.above.insert(std::ranges::lower_bound(state.above, made), made);
    }

    // ── calls, ways out ──

    void sink_arguments(State& state, Found& found) const {
        each_of(general(0, 8) | vectors(0, 7),
                [&](unsigned r) { found.sinks |= state.holds[r].without(only(r)); });
    }

    void clobber(State& state, Registers of) const {
        each_of(of, [&](unsigned r) {
            if (r < 32)
                state.value[r] = {};
            else
                state.changed |= only(r);
            state.holds[r] = {};
        });
        if (!state.above.empty())
            std::erase_if(state.above,
                          [&](const FromFrame& each) { return (only(each.to) & of).any(); });
        state.made = state.made.without(of);
        const auto& sp = state.value[kStack];
        if (sp.kind == Held::entry && sp.of == kStack)  // what lies below is the callee's
            std::erase_if(state.slots, [&](const Slot& each) { return each.offset < sp.number; });
    }

    // A call of what is not known, which may read any argument.
    void call_unknown(State& state, Found& found) const {
        sink_arguments(state, found);
        found.wants |= state.unwritten;
        state.unwritten = {};
        clobber(state, kClobbered);
    }

    // A call of function `g`; false where it does not come back.
    bool call(State& state, Found& found, const Target& target, int depth) const {
        if (target.imported || target.callee == ir::kNone || target.callee >= functions_.size()) {
            call_unknown(state, found);
            return true;
        }
        const auto g = target.callee;
        if (out_.straight[g] && depth < kDeepest)
            return run_straight(state, found, g, depth + 1);
        // What one that keeps no convention makes something of, and what it changes, its caller
        // does as well.
        const auto& own = out_.effects[g];
        sink_arguments(state, found);
        each_of(own.takes, [&](unsigned r) { found.sinks |= state.holds[r]; });
        if (state.unwritten.any())
            found.passed.push_back({g, state.unwritten});
        state.unwritten = state.unwritten.without(own.changes & kClobbered);
        const auto stack = state.value[kStack];
        const bool framed = stack.kind == Held::entry && stack.of == kStack;
        // What a part of this function held apart takes back from its frame, or from that of who
        // came here.
        std::vector<std::uint8_t> back;
        std::vector<FromFrame> above;
        Registers restored;
        for (const auto& each : own.restores) {
            restored |= only(each.to);
            const auto& base = state.value[each.base];
            if (base.kind != Held::entry || (base.of != kStack && base.of != 29))
                continue;
            const auto at = sum(base.number, each.offset);
            const auto slot = std::ranges::find(state.slots, at, &Slot::offset);
            if (base.of == 29)
                above.push_back({each.to, 29, at});
            else if (slot != state.slots.end() && slot->of == each.to && !slot->past)
                back.push_back(each.to);
            else if (slot == state.slots.end() && at >= 0)
                above.push_back({each.to, kStack, at});
        }
        clobber(state, kClobbered | ((own.changes | restored) & kPreserved).without(only(kStack)));
        for (const auto r : back) {
            state.holds[r] = only(r);
            if (r < 32)
                state.value[r] = {Held::entry, r, 0};
            else
                state.changed = state.changed.without(only(r));
        }
        for (const auto& each : above)
            put_above(state, each);
        if (!own.moves)
            state.value[kStack] = {};
        else if (framed)
            state.value[kStack].number = sum(stack.number, *own.moves);
        return own.returns;
    }

    // Function `g` run in place, as it would be put in; false where it does not come back.
    bool run_straight(State& state, Found& found, std::uint32_t g, int depth) const {
        const auto& straight = *out_.straight[g];
        state.value[30] = {};
        state.holds[30] = {};
        for (auto at = straight.begin; at < straight.end; at += 4) {
            const auto word = context_.word_at(at);
            const auto flow = flow_of(word, at);
            switch (flow.kind) {
                case Flow::next:
                    {
                        Step spare;
                        apply(state, step(word, spare), found);
                        break;
                    }
                case Flow::call:
                    if (!call(state, found, target_of(context_, flow.target), depth))
                        return false;
                    break;
                case Flow::call_register:
                    if (calls_descriptor(context_, at))
                        clobber(state, kDescribed);
                    else
                        call_unknown(state, found);
                    break;
                case Flow::jump:
                    return call(state, found, target_of(context_, flow.target), depth);
                case Flow::jump_register:
                    if (straight.last == Straight::leaves)
                        return false;
                    if (straight.last == Straight::on)
                        call_unknown(state, found);
                    return true;
                case Flow::leave:
                    return straight.last != Straight::leaves;
                case Flow::stop:
                case Flow::conditional:
                    return false;
            }
        }
        const auto next = function_at(straight.end);
        const auto last = context_.word_at(straight.end - 4);
        if (next == ir::kNone || is_call(last, flow_of(last, straight.end - 4)))
            return false;
        return call(state, found, {next, false}, depth);
    }

    // The instruction that is done before the one at `at`, but for stores, which write no register:
    // a run that is called there ends with it, before it goes back.
    std::uint32_t compared_before(std::uint64_t at) const {
        constexpr unsigned kMostStores = 2;
        auto word = context_.word_at(at - 4);
        Step spare;
        for (unsigned i = 0; i < kMostStores && flow_of(word, at - 4).kind == Flow::next; ++i) {
            const auto& done = step(word, spare);
            if (done.whole.any() || done.accesses.empty())
                break;
            at -= 4, word = context_.word_at(at - 4);
        }
        const auto flow = flow_of(word, at - 4);
        if (flow.kind != Flow::call)
            return word;
        const auto target = target_of(context_, flow.target);
        if (target.imported || target.callee >= functions_.size() || !out_.straight[target.callee])
            return word;
        const auto& run = *out_.straight[target.callee];
        return run.end - run.begin >= 8 ? context_.word_at(run.end - 8) : word;
    }

    // A loop that probes the stack goes on until the stack pointer meets a register: after
    // `cmp sp, xN`, the way of `b.eq`, or past `b.ne`, has the one where the other is.
    static void met(std::uint32_t compare, std::uint32_t branch, State& taken, State& past) {
        if ((compare & 0xffe0ffff) != 0xeb2063ff || (branch & 0xff00001e) != 0x54000000)
            return;
        const auto other = field(compare, 20, 16);
        if (other < 31 && past.value[other].kind == Held::entry)
            ((branch & 1) ? past : taken).value[kStack] = past.value[other];
    }

    void gives(const State& state, Found& found) const {
        each_of(kResults.without(only(30) | only(18)),
                [&](unsigned r) { found.sinks |= state.holds[r].without(only(r)); });
        Registers here = state.changed;
        for (unsigned r = 0; r < 32; ++r)
            if (!(state.value[r] == Held{Held::entry, static_cast<std::uint8_t>(r), 0}))
                here |= only(r);
        // What is taken back from the frame of who came here is no change, where it is on every way
        // out.
        auto restores = state.above;
        if (found.returns)
            std::erase_if(restores, [&](const auto& each) {
                return !std::ranges::contains(found.restores, each);
            });
        Registers taken_back;
        for (const auto& each : restores)
            taken_back |= only(each.to);
        for (const auto& each : found.restores)
            found.changes |= only(each.to).without(taken_back);
        found.restores = std::move(restores);
        found.changes |= here.without(taken_back);
        const auto& stack = state.value[kStack];
        const auto moves = stack.kind == Held::entry && stack.of == kStack
                               ? std::optional{stack.number}
                               : std::nullopt;
        // A way out with the frame still there, or with a stack pointer that is not known, may be
        // one that is never taken: a compiler writes nothing behind a call that does not come
        // back, and what lies there is some other way's. Of a single run it is the way.
        if (found.is_run || moves.value_or(-1) >= 0) {
            if (!found.moved)
                found.moves = moves;
            else if (found.moves != moves)
                found.moves.reset();
            found.moved = true;
        }
        found.returns = true;
        // A register saved and taken back was written, and holds nothing made here.
        found.gives |= state.made & here;
    }

    // A branch to another function. It returns for this one only with its frame taken down: with
    // the frame still there it goes to what is not reached (the end a switch's bound leads to), or
    // to a part of this function held apart.
    void tail(State state, Found& found, std::uint64_t address, int depth) const {
        if (!call(state, found, target_of(context_, address), depth))
            return;
        const auto& stack = state.value[kStack];
        if (stack.kind != Held::entry || stack.of != kStack || stack.number >= 0)
            gives(state, found);
    }

    // Function `f` run over every way through it. Of one of a single run, how its last instruction
    // goes is noted.
    Found walk(std::uint32_t f, Buffers& buffers) const {
        Found found;
        found.is_run = out_.straight[f].has_value();
        const auto goes = [&](Straight::Last last) { found.last = last; };
        const auto& graph = graphs_[f];
        const auto begin = functions_[f].address, end = limits_[f];
        if (graph.nodes.empty())
            return found;
        // What arrives at each block, and the one being run: kept from walk to walk, so that
        // their slots are not allocated again. A large function's are its own, and given back: a
        // thread does not keep room for the largest it has seen.
        std::vector<State> large;
        auto& in = graph.nodes.size() > kMostKept ? large : buffers.arrivals;
        auto& state = buffers.running;
        if (in.size() < graph.nodes.size())
            in.resize(graph.nodes.size());
        for (std::size_t n = 0; n < graph.nodes.size(); ++n)
            in[n].reached = false;
        std::vector<bool> waiting(graph.nodes.size(), false);
        std::vector<std::uint32_t> work;
        const auto arrive = [&](std::uint32_t node, const State& state) {
            if (in[node].meet(state) && !waiting[node])
                waiting[node] = true, work.push_back(node);
        };
        const auto entry = graph.at.find(begin);
        if (entry == graph.at.end())
            return found;
        arrive(entry->second, State::entry());
        bool entering = true;
        while (!work.empty()) {
            const auto n = work.back();
            work.pop_back();
            waiting[n] = false;
            const auto& node = graph.nodes[n];
            state = in[n];
            bool goes_on = true;
            const auto to = [&](std::uint64_t address, const State& as) {
                if (address >= begin && address < end)
                    if (const auto at = graph.at.find(address); at != graph.at.end()) {
                        arrive(at->second, as);
                        return true;
                    }
                return false;
            };
            // A landing pad is come to from a call of its sites, with the registers a call keeps
            // and the stack pointer as they were at it.
            // The sites of a table do not overlap and are in the order they begin.
            const auto called = [&](std::uint64_t at) {
                const auto after =
                    std::ranges::upper_bound(graph.sites, at, {}, &Graph::Site::begin);
                if (after == graph.sites.begin() || at >= std::prev(after)->end)
                    return;
                auto landed = state;
                clobber(landed, kClobbered);
                arrive(std::prev(after)->pad, landed);
            };
            for (auto at = node.begin; at < node.end && goes_on; at += 4) {
                const auto word = context_.word_at(at);
                const auto flow = flow_of(word, at);
                const bool last = at + 4 >= node.end;
                switch (flow.kind) {
                    case Flow::next:
                        {
                            Step spare;
                            apply(state, step(word, spare), found);
                            break;
                        }
                    case Flow::call:
                        called(at);
                        goes_on = call(state, found, target_of(context_, flow.target), 0);
                        break;
                    case Flow::call_register:
                        called(at);
                        found.sinks |= state.holds[flow.reg];
                        found.wants |= only(flow.reg) & state.unwritten;
                        if (calls_descriptor(context_, at))
                            clobber(state, kDescribed);
                        else
                            call_unknown(state, found);
                        break;
                    case Flow::conditional:
                        {
                            const auto tested =
                                (word & 0xff000000) == 0x54000000 ? kFlagsAt : field(word, 4, 0);
                            found.sinks |= state.holds[tested];
                            found.wants |= only(tested) & state.unwritten;
                            auto taken = state;
                            if (at > node.begin)
                                met(compared_before(at), word, taken, state);
                            if (!to(flow.target, taken))
                                tail(taken, found, flow.target, 0);
                            break;
                        }
                    case Flow::jump:
                        if (!to(flow.target, state))
                            tail(state, found, flow.target, 0);
                        goes_on = false;
                        break;
                    case Flow::leave:
                        {
                            const auto reg = field(word, 9, 5);
                            const bool away = state.value[reg].kind == Held::loaded;
                            goes(away ? Straight::leaves : Straight::returns);
                            if (!away)
                                gives(state, found);
                            goes_on = false;
                            break;
                        }
                    case Flow::jump_register:
                        {
                            goes_on = false;
                            found.wants |= only(flow.reg) & state.unwritten;
                            // With its frame taken down again, a function jumps only away: not
                            // to a place of its own, as a switch does.
                            const Held stack{Held::entry, kStack, 0};
                            const bool down =
                                state.value[kStack] == stack && (state.made & only(kStack)).any();
                            if (!node.after.empty() && !down) {  // a switch
                                found.sinks |= state.holds[flow.reg];
                                for (const auto next : node.after)
                                    arrive(next, state);
                                break;
                            }
                            const Held returned{Held::entry, 30, 0};
                            if (state.value[flow.reg] == returned) {
                                goes(Straight::returns);
                                gives(state, found);
                                break;
                            }
                            found.sinks |= state.holds[flow.reg];
                            if (state.value[30].kind == Held::loaded) {
                                goes(Straight::leaves);
                                break;  // to another activation
                            }
                            goes(Straight::on);
                            call_unknown(state, found);
                            state.value[30] = returned;
                            gives(state, found);
                            break;
                        }
                    case Flow::stop:
                        goes_on = false;
                        break;
                }
                if (last && goes_on) {
                    if (!node.after.empty()) {
                        for (const auto next : node.after)
                            arrive(next, state);
                    } else if (!to(node.end, state) && !is_call(word, flow) &&
                               function_at(node.end) != ir::kNone) {
                        tail(state, found, node.end, 0);
                    }
                }
            }
            if (entering)
                found.first = found.sinks, entering = false;
        }
        std::erase_if(found.restores, [&](const FromFrame& each) {
            const bool is_gone =
                each.base == 29 && std::ranges::any_of(found.overwritten, [&](const auto& range) {
                    return each.offset < range.second && range.first < sum(each.offset, 8);
                });
            if (is_gone)
                found.changes |= only(each.to);
            return is_gone;
        });
        return found;
    }

    // What a run over `f` found, joined to what was known of it. Whether its callers are to be run
    // again: they go by what it changes and whether it returns, and those of a run put in by all of
    // it.
    bool take(std::uint32_t f, Found& found,
              std::vector<std::pair<std::uint32_t, Registers>>& passed) {
        auto& effects = out_.effects[f];
        Effects next;
        if (context_.saving.contains(f)) {
            next = {{}, kClobbered, {}, kPassing, true};
        } else {
            if (out_.straight[f] && found.last)
                out_.straight[f]->last = *found.last;
            // Of a single run all of this is so: it has one way through it. A function with
            // branches is what a compiler writes or what is written by hand, and what is found on
            // one of its ways only may be on a way that is never taken. What it is proved to read
            // is what it reads before the first of its branches; what it is proved to change is
            // what it does not save. The rest cannot be told from here: it is counted, and the
            // function is taken to keep the convention in it.
            auto takes = found.sinks.without(kArguments);
            auto changes = found.changes;
            if (!out_.straight[f]) {
                const auto own = (found.saved & kPreserved) | only(kStack);
                const auto proved = found.first.without(kArguments);
                out_.untold[f] = takes.without(proved).any() || (changes & own).any();
                takes = proved, changes = changes.without(own);
            }
            next = {takes, changes, found.gives, found.wants, found.returns, found.moves, {}};
            next.restores = std::move(found.restores);
            passed = std::move(found.passed);
        }
        if (effects.returns) {
            if (next.moves != effects.moves)
                next.moves.reset();
            for (const auto& each : effects.restores)
                if (!std::ranges::contains(next.restores, each))
                    next.changes |= only(each.to);
            std::erase_if(next.restores, [&](const auto& each) {
                const bool is_new = !std::ranges::contains(effects.restores, each);
                if (is_new)
                    next.changes |= only(each.to);
                return is_new;
            });
        }
        next.takes |= effects.takes;
        next.changes |= effects.changes, next.returns |= effects.returns;
        next.gives |= effects.gives, next.wants |= effects.wants;
        if (next == effects)
            return false;
        const bool seen_by_callers =
            !(next.changes == effects.changes) || !(next.takes == effects.takes) ||
            next.moves != effects.moves || next.restores != effects.restores ||
            next.returns != effects.returns || out_.straight[f];
        effects = next;
        return seen_by_callers;
    }

    // What every function does, those of others counted until nothing is added.
    void summarise() {
        const auto count = static_cast<std::uint32_t>(functions_.size());
        std::vector<std::vector<std::uint32_t>> callers(count);
        std::vector<std::vector<std::uint32_t>> calls(count);
        for (std::uint32_t f = 0; f < count; ++f)
            for (auto at = functions_[f].address; at + 4 <= limits_[f]; at += 4) {
                const auto flow = flow_of(context_.word_at(at), at);
                if (flow.kind != Flow::call && flow.kind != Flow::jump &&
                    flow.kind != Flow::conditional)
                    continue;
                const auto target = target_of(context_, flow.target);
                if (!target.imported && target.callee < count && target.callee != f)
                    callers[target.callee].push_back(f), calls[f].push_back(target.callee);
            }
        // Those called first.
        std::vector<std::uint32_t> order;
        order.reserve(count);
        std::vector<bool> seen(count, false);
        std::vector<std::pair<std::uint32_t, std::size_t>> stack;
        for (std::uint32_t root = 0; root < count; ++root) {
            if (seen[root])
                continue;
            seen[root] = true, stack.push_back({root, 0});
            while (!stack.empty()) {
                auto& [f, next] = stack.back();
                if (next < calls[f].size()) {
                    const auto g = calls[f][next++];
                    if (!seen[g])
                        seen[g] = true, stack.push_back({g, 0});
                    continue;
                }
                order.push_back(f);
                stack.pop_back();
            }
        }
        // A function's level is above that of what it calls, a call back into its callers apart.
        // Those of one level are run at once, on what was found before the level began, so what
        // is found does not depend on how many threads ran them.
        std::vector<std::uint32_t> level(count, 0), place(count, 0);
        for (std::uint32_t i = 0; i < count; ++i)
            place[order[i]] = i;
        std::uint32_t levels = 0;
        for (const auto f : order) {
            for (const auto g : calls[f])
                if (place[g] < place[f])
                    level[f] = std::max(level[f], level[g] + 1);
            levels = std::max(levels, level[f] + 1);
        }
        std::vector<std::vector<std::uint32_t>> turns(levels);
        std::vector<bool> waiting(count, true);
        for (const auto f : order)
            turns[level[f]].push_back(f);
        std::vector<std::vector<std::pair<std::uint32_t, Registers>>> passed(count);
        std::uint32_t ran = 0;  // of them, each once before any is run again
        for (bool again = true; again;) {
            again = false;
            for (std::uint32_t at = 0; at < levels; ++at) {
                auto turn = std::exchange(turns[at], {});
                std::ranges::sort(turn);
                std::vector<Found> found(turn.size());
                pool_.spread(static_cast<std::uint32_t>(turn.size()),
                             [&](unsigned worker, std::uint32_t i) {
                                 if (!context_.saving.contains(turn[i]))
                                     found[i] = walk(turn[i], buffers_[worker]);
                             });
                for (const auto f : turn)
                    waiting[f] = false;
                for (std::size_t i = 0; i < turn.size(); ++i) {
                    const auto f = turn[i];
                    if (!take(f, found[i], passed[f]))
                        continue;
                    for (const auto caller : callers[f])
                        if (!waiting[caller]) {
                            waiting[caller] = true;
                            turns[level[caller]].push_back(caller);
                            again = again || level[caller] <= at;
                        }
                }
                ran += static_cast<std::uint32_t>(turn.size());
                if (found_ && ran <= count)
                    found_(ran, count);
            }
        }
        pass_on(passed, order);
    }

    // What each function reads of its arguments: what it reads itself, and of what it passes on
    // untouched, what those it calls read. A union over the calls, to its fixed point.
    void pass_on(std::span<const std::vector<std::pair<std::uint32_t, Registers>>> passed,
                 std::span<const std::uint32_t> order) {
        const auto count = static_cast<std::uint32_t>(functions_.size());
        std::vector<std::vector<std::uint32_t>> callers(count);
        for (std::uint32_t f = 0; f < count; ++f)
            for (const auto& [g, of] : passed[f])
                callers[g].push_back(f);
        std::deque<std::uint32_t> work(order.begin(), order.end());
        std::vector<bool> waiting(count, true);
        while (!work.empty()) {
            const auto f = work.front();
            work.pop_front();
            waiting[f] = false;
            auto wanted = out_.effects[f].wants;
            for (const auto& [g, of] : passed[f])
                wanted |= out_.effects[g].wants & of;
            if (wanted == out_.effects[f].wants)
                continue;
            out_.effects[f].wants = wanted;
            for (const auto caller : callers[f])
                if (!waiting[caller])
                    waiting[caller] = true, work.push_back(caller);
        }
    }

    // ── what a caller reads after a call ──

    // What a way from a call on still looks for: the registers of `left` it has not written.
    struct Search {
        Registers left;
        bool found{false};
        void reads(Registers of) {
            found |= (of & left).any();
        }
        void writes(Registers of) {
            left = left.without(of);
        }
    };

    // A call, as it takes from the registers and leaves them.
    void passes(Search& search, const Target& target, int depth) const {
        if (target.imported || target.callee == ir::kNone || target.callee >= functions_.size()) {
            search.reads(kPassing | only(kStack));
            search.writes(kClobbered);
            return;
        }
        const auto g = target.callee;
        // Of a run, what its instructions read and write is the caller's own.
        if (out_.straight[g] && depth < kDeepest) {
            const auto& straight = *out_.straight[g];
            for (auto at = straight.begin; at < straight.end; at += 4)
                passes(search, at, depth + 1);
            return;
        }
        search.reads(out_.effects[g].wants | out_.effects[g].takes | only(kStack));
        if (!out_.effects[g].returns)
            search.left = {};
        // What it is known to change holds nothing of before the call.
        search.writes((out_.effects[g].changes & kClobbered) | only(30));
    }

    // One instruction. A branch of a run is a call that is the last thing the run does.
    void passes(Search& search, std::uint64_t at, int depth) const {
        const auto word = context_.word_at(at);
        const auto flow = flow_of(word, at);
        switch (flow.kind) {
            case Flow::next:
                {
                    Step spare;
                    const auto& it = step(word, spare);
                    search.reads(it.reads);
                    search.writes(it.whole);
                    break;
                }
            case Flow::call:
                passes(search, target_of(context_, flow.target), depth);
                break;
            case Flow::call_register:
                if (calls_descriptor(context_, at)) {
                    search.reads(only(flow.reg) | only(0));
                    search.writes(kDescribed);
                    break;
                }
                search.reads(only(flow.reg) | kPassing | only(kStack));
                search.writes(kClobbered);
                break;
            case Flow::conditional:
                search.reads(
                    only((word & 0xff000000) == 0x54000000 ? kFlagsAt : field(word, 4, 0)));
                break;
            case Flow::jump:
                if (depth)  // a run's tail call
                    passes(search, target_of(context_, flow.target), depth);
                break;
            case Flow::jump_register:
                search.reads(only(flow.reg));
                break;
            case Flow::leave:
            case Flow::stop:
                break;
        }
    }

    // Whether a register of `left` is read after the instruction at `after` of function `f`, on
    // some way, before it is written.
    bool read_after(std::uint32_t f, std::uint64_t after, Registers left) const {
        const auto& graph = graphs_[f];
        const auto inside = [&](std::uint64_t address) {
            return address >= functions_[f].address && address < limits_[f] &&
                   graph.at.contains(address);
        };
        // What is read where the function is left: by who called it.
        const Registers given = kPreserved | general(0, 1) | vectors(0, 3);
        struct Way {
            std::uint32_t node;
            std::uint64_t from;
            Registers left;
        };
        std::vector<Way> ways;
        for (std::uint32_t n = 0; n < graph.nodes.size(); ++n)
            if (after >= graph.nodes[n].begin && after < graph.nodes[n].end)
                ways.push_back({n, after + 4, left});
        std::unordered_map<std::uint32_t, Registers> looked;  // of each node, from its beginning
        while (!ways.empty()) {
            const auto way = ways.back();
            ways.pop_back();
            const auto& node = graph.nodes[way.node];
            Search search{way.left};
            for (auto at = way.from; at < node.end && search.left.any(); at += 4)
                passes(search, at, 0);
            const auto last = node.end - 4;
            const auto flow = flow_of(context_.word_at(last), last);
            const auto leaves = [&](std::uint64_t address) {
                search.reads(given);
                passes(search, target_of(context_, address), 0);
            };
            switch (flow.kind) {
                case Flow::jump:
                    if (!inside(flow.target))
                        leaves(flow.target);
                    break;
                case Flow::conditional:
                    if (!inside(flow.target)) {
                        const auto kept = search.left;
                        leaves(flow.target);
                        search.left = kept;
                    }
                    break;
                case Flow::leave:
                    search.reads(given);
                    break;
                case Flow::jump_register:
                    if (node.after.empty())
                        search.reads(given | kPassing);
                    break;
                case Flow::stop:
                    break;
                default:
                    if (node.after.empty() && !inside(node.end))
                        search.reads(given);
                    break;
            }
            if (search.found)
                return true;
            if (!search.left.any())
                continue;
            for (const auto next : node.after) {
                auto& seen = looked[next];
                if (!search.left.without(seen).any())
                    continue;
                seen |= search.left;
                ways.push_back({next, graph.nodes[next].begin, search.left});
            }
        }
        return false;
    }

    // ── what is handed ──

    // The registers that the instructions between two addresses touch, those of the runs they may
    // have put in among them; and the functions they call or go to otherwise.
    struct Goes {
        std::uint32_t to{0};
        bool on{false};  // and does not come back: it returns to who called the function
    };
    void touched(std::uint64_t begin, std::uint64_t end, int depth, Registers& out,
                 std::vector<Goes>& others) const {
        for (auto at = begin; at < end; at += 4) {
            const auto word = context_.word_at(at);
            const auto flow = flow_of(word, at);
            Step spare;
            const auto& it = step(word, spare);
            out |= it.reads | it.whole;
            if (flow.kind == Flow::conditional)
                out |= only((word & 0xff000000) == 0x54000000 ? kFlagsAt : field(word, 4, 0));
            if (flow.kind == Flow::call_register || flow.kind == Flow::jump_register)
                out |= only(flow.reg);
            if (flow.kind != Flow::call && flow.kind != Flow::jump &&
                flow.kind != Flow::conditional)
                continue;
            const auto target = target_of(context_, flow.target);
            if (!target.imported && target.callee < functions_.size())
                goes({target.callee, flow.kind != Flow::call}, depth, out, others);
        }
        if (const auto next = function_at(end); next != ir::kNone)
            goes({next, true}, depth, out, others);
    }
    void goes(Goes to, int depth, Registers& out, std::vector<Goes>& others) const {
        others.push_back(to);
        if (const auto& straight = out_.straight[to.to]; straight && depth < kDeepest)
            touched(straight->begin, straight->end, depth + 1, out, others);
    }

    // The function that function `f` goes on into past its own end.
    std::uint32_t run_on_into(std::uint32_t f) const {
        for (const auto& node : graphs_[f].nodes) {
            const auto last = node.end - 4;
            const auto word = context_.word_at(last);
            const auto flow = flow_of(word, last);
            if (node.end == limits_[f] && node.after.empty() && word != kSystemCall &&
                (flow.kind == Flow::next || flow.kind == Flow::conditional))
                return function_at(node.end);
        }
        return ir::kNone;
    }

    // Whether function `f` goes on to one beneath which a copy of the program may begin and that is
    // not handed what `f` was.
    template <class Handed>
    bool goes_on_to_other(std::uint32_t f, const Handed& is_handed) const {
        const auto begin = functions_[f].address, end = limits_[f];
        const auto other = [&](const Target& target) {
            return !target.imported && target.callee < functions_.size() &&
                   context_.leads[target.callee] && !is_handed(target.callee);
        };
        for (const auto& node : graphs_[f].nodes) {
            const auto last = node.end - 4;
            const auto flow = flow_of(context_.word_at(last), last);
            if (flow.kind == Flow::jump_register && node.after.empty())
                return true;
            if ((flow.kind == Flow::jump || flow.kind == Flow::conditional) &&
                !(flow.target >= begin && flow.target < end) &&
                other(target_of(context_, flow.target)))
                return true;
        }
        const auto next = run_on_into(f);
        return next != ir::kNone && other({next, false});
    }

    // A function that keeps no convention is handed every register it touches, and gives them
    // back, where it is no run to be put in or another goes on into it. What it goes on to gives
    // them back in its place, and so is handed them all. So is a run that takes x16 or x17: code
    // that a program writes goes there by its address, as to the entry of libffi's callbacks.
    void find_handed() {
        const auto count = static_cast<std::uint32_t>(functions_.size());
        std::vector<std::uint32_t> those;
        std::vector<bool> gone_into(count, false);
        for (std::uint32_t f = 0; f < count; ++f)
            if (const auto g = run_on_into(f); g != ir::kNone)
                gone_into[g] = true;
        for (std::uint32_t f = 0; f < count; ++f)
            if ((!out_.straight[f] || gone_into[f] || context_.written ||
                 (out_.effects[f].takes & (only(16) | only(17))).any()) &&
                out_.unconventional(f) && out_.effects[f].moves && !context_.saving.contains(f) &&
                functions_[f].pads.empty())
                those.push_back(f);
        // An activation that went on to another function is not made anew in a copy of the program:
        // who it went on to returns for it, and so has to give back what it was handed.
        if (context_.copies) {
            const auto is_handed = [&](std::uint32_t g) { return std::ranges::contains(those, g); };
            while (std::erase_if(those, [&](std::uint32_t f) {
                return context_.leads[f] && goes_on_to_other(f, is_handed);
            })) {}
        }
        std::vector<std::vector<Goes>> others(those.size());
        for (std::size_t i = 0; i < those.size(); ++i) {
            Registers out;
            touched(functions_[those[i]].address, limits_[those[i]], 0, out, others[i]);
            out_.handed.emplace(those[i], Handed{out.without(only(kStack)),
                                                 out_.effects[those[i]].moves.value_or(0)});
        }
        for (bool again = true; again;) {
            again = false;
            for (std::size_t i = 0; i < those.size(); ++i) {
                auto& own = out_.handed.at(those[i]).those;
                auto all = own;
                for (const auto& each : others[i])
                    if (const auto found = out_.handed.find(each.to); found != out_.handed.end())
                        all |= found->second.those;
                if (!(all == own))
                    own = all, again = true;
                for (const auto& each : others[i]) {
                    const auto found = out_.handed.find(each.to);
                    if (!each.on || found == out_.handed.end())
                        continue;
                    if (auto& its = found->second.those; !((its | own) == its))
                        its |= own, again = true;
                }
            }
        }
    }

    // ── where one is put in ──

    bool reaches(std::uint32_t from, std::uint32_t to, int depth) const {
        if (from == to || depth > kDeepest)
            return true;
        const auto& straight = *out_.straight[from];
        for (auto at = straight.begin; at < straight.end; at += 4) {
            const auto flow = flow_of(context_.word_at(at), at);
            if (flow.kind != Flow::call && flow.kind != Flow::jump)
                continue;
            const auto target = target_of(context_, flow.target);
            if (!target.imported && target.callee < functions_.size() &&
                out_.straight[target.callee] && out_.unconventional(target.callee) &&
                reaches(target.callee, to, depth + 1))
                return true;
        }
        return false;
    }

    void settle(std::uint32_t f, std::uint64_t at, std::uint32_t g, Decided& out) const {
        if (out_.straight[g] && g != f && !reaches(g, f, 0))
            out.put_in.push_back(at);
        else if (!out_.handed.contains(g))
            out.refused.emplace_back(at, std::format("T-7: {} does not keep the processor's "
                                                     "convention, and cannot be "
                                                     "put in here",
                                                     functions_[g].name.empty()
                                                         ? std::format("the function at {:#x}",
                                                                       functions_[g].address)
                                                         : functions_[g].name));
    }

    Decided decide(std::uint32_t f) const {
        Decided out;
        if (context_.saving.contains(f))
            return out;
        const auto& graph = graphs_[f];
        const auto begin = functions_[f].address, end = limits_[f];
        for (const auto& node : graph.nodes)
            for (auto at = node.begin; at < node.end; at += 4) {
                const auto word = context_.word_at(at);
                const auto flow = flow_of(word, at);
                const bool away = (flow.kind == Flow::jump || flow.kind == Flow::conditional) &&
                                  !(flow.target >= begin && flow.target < end);
                if (flow.kind != Flow::call && !away)
                    continue;
                const auto target = target_of(context_, flow.target);
                if (target.imported || target.callee >= functions_.size() ||
                    context_.saving.contains(target.callee))
                    continue;
                const auto g = target.callee;
                if (out_.unconventional(g)) {
                    settle(f, at, g, out);
                    continue;
                }
                if (away)
                    continue;
                // Only a run is written to leave a value for its caller to go on with.
                const auto left = out_.effects[g].gives.without(kResults);
                if (!out_.straight[g] || !left.any() || !out_.effects[g].returns)
                    continue;
                if (read_after(f, at, left))
                    settle(f, at, g, out);
            }
        if (const auto g = run_on_into(f); g != ir::kNone && !context_.saving.contains(g) &&
                                           out_.unconventional(g) && !out_.handed.contains(g))
            out.refused.emplace_back(end - 4, "T-7: it runs on into a function that does not "
                                              "keep the processor's convention");
        return out;
    }

    const Context& context_;
    std::span<const image::Function> functions_;
    std::span<const std::uint64_t> limits_;
    Pool& pool_;
    std::vector<Buffers> buffers_;  // of each worker
    std::vector<Graph> graphs_;
    std::unordered_map<std::uint32_t, Step> steps_;  // of each instruction word
    std::unordered_map<std::uint32_t, std::uint64_t>& used_;
    std::vector<std::uint32_t>& clobbered_;
    const std::function<void(std::uint32_t, std::uint32_t)>& found_;
    Convention out_;
};

}  // namespace

std::uint64_t general_used(std::uint32_t word) {
    return general_of(step_of(word));
}

Uses uses_of(std::uint32_t word) {
    const auto step = step_of(word);
    return {step.reads, step.whole};
}

bool Convention::unconventional(std::uint32_t function) const {
    const auto& each = effects[function];
    return each.takes.any() || (each.changes & kPreserved).any() || each.moves.value_or(0) != 0 ||
           !each.restores.empty();
}

bool Convention::sets_scratch(std::uint32_t function) const {
    return effects[function].gives.without(kResults).any();
}

Convention convention_of(const Context& context, std::span<const image::Function> functions,
                         std::span<const std::uint64_t> limits, Pool& pool,
                         std::unordered_map<std::uint32_t, std::uint64_t>& used,
                         std::vector<std::uint32_t>& clobbered,
                         const std::function<void(std::uint32_t, std::uint32_t)>& found) {
    return Analysis{context, functions, limits, pool, used, clobbered, found}.run();
}

}  // namespace okbc::aarch64
