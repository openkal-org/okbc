// Where the jumps through the registers of a function go. The function is read along every way it
// goes, the ways back and those of its switches among them, until nothing is added: what a
// register or a word of the frame holds at a place is what it holds on every way there, and an
// index is bounded where every way bounds it. Nothing is taken from the order the instructions
// stand in, and nothing is guessed: what is not so found is said.
module okbc.aarch64;

import std;
import okbc.image;
import okbc.ir;
import :lifter;

namespace okbc::aarch64 {

namespace {

bool calls(std::uint32_t word) {
    return ((word & 0xfc000000) == 0x94000000 && word != kCallsNext) ||
           (word & 0xfffffc1f) == 0xd63f0000 || (word & 0xfefff800) == 0xd63f0800;
}

// Whether the call or branch at `at` may come back from where it goes: all do but the calls that
// end a program and the functions that only lead to them.
bool comes_back(const Context& context, std::uint32_t word, std::uint64_t at) {
    const auto flow = flow_of(word, at);
    if (flow.kind != Flow::call && flow.kind != Flow::jump && flow.kind != Flow::conditional)
        return true;  // through a register: not known
    const auto target = target_of(context, flow.target);
    if (context.ends.contains(target.callee))
        return false;
    return target.imported || target.callee >= context.returns.size() ||
           context.returns[target.callee];
}

// The values of one register that are followed one by one; past it, it is not said which.
constexpr std::size_t kMostNumbers = 64;
// Cases of a switch: more is no switch.
constexpr std::uint64_t kMostCases = 65536;

// How many values an index takes, counted from 0, as one number, so that the lesser of two bounds
// is the lesser number: twice the count, and 1 more where it is only what the value can hold (a
// mask's), of which a switch may use less. 0: nothing is said.
constexpr std::uint32_t exactly(std::uint64_t count) {
    return count <= kMostCases ? static_cast<std::uint32_t>(2 * count) : 0;
}
constexpr std::uint32_t at_most(std::uint64_t count) {
    return count <= kMostCases ? static_cast<std::uint32_t>(2 * count + 1) : 0;
}
// What holds of a value that is one of two.
constexpr std::uint32_t either(std::uint32_t one, std::uint32_t other) {
    return one && other ? std::max(one, other) | ((one | other) & 1) : 0;
}
// In a set of tables: one of them is not known.
constexpr std::uint64_t kNotKnown = ~std::uint64_t{0};
// Runs put in within runs.
constexpr int kDeepest = 8;
// Readings of each block before a function is given up: what is held can only be told apart so
// many times, and this is far past it.
constexpr std::size_t kMostReadings = 256;
// Where the ways meet, apart from the address of the instruction there.
constexpr std::uint64_t kMet = std::uint64_t{1} << 63;
// In the queue of what is to be read: what the jumps that go anywhere go with has changed. It is
// taken after the blocks, so that their changes go on to the places together.
constexpr std::uint64_t kAnywhere = ~std::uint64_t{0};

constexpr unsigned kRegisterSp = 31;  // the holder that is the stack pointer
// A word of the frame as a holder of its own, by where it lies from the stack pointer at the entry.
constexpr std::uint64_t slot_holder(std::int64_t at) {
    return (std::uint64_t{1} << 40) + static_cast<std::uint64_t>(at);
}
// A number of the image plus another: round the end, as the processor adds.
constexpr std::int64_t plus(std::int64_t one, std::uint64_t other) {
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(one) + other);
}

// What a register or a word of the frame holds.
struct Held {
    enum Kind : std::uint8_t {
        unknown,   // a value that has a name, and a number added to it
        numbers,   // one of these numbers
        frame,     // the stack pointer at the entry, plus a number
        entry,     // read from a table at an index
        target,    // a base with such an entry added
        computed,  // an address worked out from a base, with no table
        mixed,     // of the two before on one way, and not on another
    };
    Kind kind{unknown};
    std::uint8_t size{0}, shift{0};  // of `entry` and `target`: bytes of an entry, its shift
    bool by_sign{false};
    bool address{false};    // of `numbers`: made as addresses are (ADR, ADRP)
    std::uint32_t name{0};  // of `unknown`
    // Of `numbers`: they; of `entry` and `target`: where the table may lie; of `unknown`: the
    // addresses it holds on some of the ways here, where the others say nothing of it.
    std::uint32_t set{0};
    std::uint32_t bases{0};  // of `target`: what the entry is added to
    std::uint32_t count{0};  // of `entry` and `target`: the bound of the index (`exactly`)
    std::int64_t added{0};   // of `unknown`: to the value named; of `frame`: to the stack pointer
    bool operator==(const Held&) const = default;
};

struct Slot {
    std::int64_t at{0};
    std::uint8_t bytes{8};
    Held held;
    bool operator==(const Slot&) const = default;
};

// On every way here, the value named, plus `added`, is within the bound `count` (`exactly`).
struct Fact {
    std::uint32_t name{0};
    std::int64_t added{0};
    std::uint32_t count{0};
    bool operator==(const Fact&) const = default;
};
constexpr auto kByValue = [](const Fact& fact) { return std::pair{fact.name, fact.added}; };

// What the flags are of: a value compared with a number, or, where `carried`, the sum a number was
// added to make.
struct Compared {
    std::uint32_t name{0};
    std::int64_t added{0};
    std::uint64_t with{0};
    bool carried{false};
    bool operator==(const Compared&) const = default;
};

struct State {
    std::array<Held, 31> x{};  // x0 … x30
    Held sp;
    std::vector<Slot> slots;  // by where they lie
    std::vector<Fact> facts;  // by value
    std::optional<Compared> compared;
    // The frame's address has been elsewhere than in sp and as the base of a load or a store: a
    // call, or a store whose place is not known, may change what the frame holds.
    bool out{false};
    bool operator==(const State&) const = default;
};

// Which value a name is: made by the instruction at `root`, met where the ways do at `root`, what
// `holder` still had when `root` made its value anew, or the value `of` under a mask.
struct Name {
    enum Kind : std::uint8_t { made, met, left, masked };
    Kind kind{made};
    std::uint64_t root{0};
    std::uint64_t holder{0};
    std::uint32_t of{0};
    std::int64_t added{0};
    std::uint64_t mask{0};
    auto operator<=>(const Name&) const = default;
};

class Reading {
public:
    Reading(const Context& context, const image::Function& function, std::uint64_t end)
        : context_{context}, function_{function}, begin_{function.address}, end_{end} {
        set_of({});  // 0: none
    }

    Jumps run() {
        State first;
        for (unsigned r = 0; r < 31; ++r)
            first.x[r] = fresh(begin_, r);
        first.sp = {.kind = Held::frame};
        std::vector<std::uint64_t> starts{begin_};
        for (auto at = begin_; at + 4 <= end_; at += 4) {
            const auto word = context_.word_at(at);
            const auto flow = flow_of(word, at);
            if ((flow.kind == Flow::jump || flow.kind == Flow::conditional) && inside(flow.target))
                starts.push_back(flow.target);
            if (word == 0xd503249f || word == 0xd50324df)  // BTI j, BTI jc
                marked_ = true, landings_.insert(at);
            framed_ |= moves_sp(word);
        }
        for (const auto& site : function_.sites)
            if (inside(site.pad))
                starts.push_back(site.pad);
        // What the image's data points at within the function may be come to.
        for (auto found = std::ranges::upper_bound(context_.pointed, begin_);
             found != context_.pointed.end() && *found < end_; ++found)
            if (!(*found & 3))
                landings_.insert(*found);
        starts.append_range(landings_);
        leaders_.insert(starts.begin(), starts.end());

        in_.emplace(begin_, std::move(first));
        queue_.insert(begin_);
        const auto most = leaders_.size() * kMostReadings + 4096;
        for (std::size_t readings = 0; !queue_.empty(); ++readings) {
            if (readings > most)
                return given_up();
            const auto leader = *queue_.begin();
            queue_.erase(queue_.begin());
            if (leader != kAnywhere)
                read(leader);
            else
                for (const auto at : std::vector(landings_.begin(), landings_.end()))
                    go(at, *any_);
        }

        Jumps out;
        for (auto& [at, jump] : jumps_) {
            if (jump.unknown)
                jump.to.anywhere = !landings_.empty();
            out.at.emplace(at, std::move(jump.to));
        }
        out.landings.assign(landings_.begin(), landings_.end());
        return out;
    }
private:
    struct Jump {
        JumpTo to;
        bool unknown{false};  // a call, unless there are places it may come to
    };

    bool inside(std::uint64_t at) const {
        return at >= begin_ && at < end_ && !(at & 3);
    }

    Jumps given_up() const {
        Jumps out;
        for (auto at = begin_; at + 4 <= end_; at += 4)
            if (flow_of(context_.word_at(at), at).kind == Flow::jump_register) {
                JumpTo to;
                if (marked_)
                    to.anywhere = true;
                else
                    to.why = "T-5: a jump in a function too large to be followed";
                out.at.emplace(at, std::move(to));
            }
        for (const auto at : landings_)
            out.landings.push_back(at);
        return out;
    }

    // ── sets and names ──

    std::uint32_t set_of(std::vector<std::uint64_t> values) {
        std::ranges::sort(values);
        values.erase(std::ranges::unique(values).begin(), values.end());
        const auto [found, made] =
            set_ids_.try_emplace(std::move(values), static_cast<std::uint32_t>(sets_.size()));
        if (made)
            sets_.push_back(found->first);
        return found->second;
    }
    std::uint32_t united(std::uint32_t one, std::uint32_t other) {
        auto values = sets_[one];
        values.append_range(sets_[other]);
        return set_of(std::move(values));
    }
    Held number(std::uint64_t value, bool address = false) {
        return {.kind = Held::numbers, .address = address, .set = set_of({value})};
    }
    std::optional<std::uint64_t> single(const Held& held) const {
        if (held.kind == Held::numbers && sets_[held.set].size() == 1)
            return sets_[held.set].front();
        return std::nullopt;
    }

    std::uint32_t name(const Name& of) {
        const auto [found, made] =
            name_ids_.try_emplace(of, static_cast<std::uint32_t>(names_.size()));
        if (made)
            names_.push_back(of), roots_.insert(of.root);
        return found->second;
    }
    Held fresh(std::uint64_t at, std::uint64_t holder) {
        return {.kind = Held::unknown,
                .name = name({.kind = Name::made, .root = at, .holder = holder})};
    }

    // ── facts ──

    std::uint32_t count_of(const State& state, const Held& held) const {
        if (held.kind == Held::numbers) {
            const auto greatest = sets_[held.set].back();
            return greatest < kMostCases ? exactly(greatest + 1) : 0;
        }
        if (held.kind != Held::unknown)
            return 0;
        const auto key = std::pair{held.name, held.added};
        const auto found = std::ranges::lower_bound(state.facts, key, {}, kByValue);
        return found != state.facts.end() && kByValue(*found) == key ? found->count : 0;
    }
    static void know(std::vector<Fact>& facts, std::uint32_t of, std::int64_t added,
                     std::uint32_t count) {
        if (!count)
            return;
        const auto key = std::pair{of, added};
        const auto found = std::ranges::lower_bound(facts, key, {}, kByValue);
        if (found != facts.end() && kByValue(*found) == key)
            found->count = std::min(found->count, count);
        else
            facts.insert(found, {of, added, count});
    }
    static void forget(std::vector<Fact>& facts, std::uint32_t of, std::int64_t added) {
        const auto key = std::pair{of, added};
        const auto found = std::ranges::lower_bound(facts, key, {}, kByValue);
        if (found != facts.end() && kByValue(*found) == key)
            facts.erase(found);
    }

    // Every holder whose value `gone` says is made anew takes a name of its own for what it has,
    // and keeps what is known of it.
    template <class Gone>
    void rename(State& state, std::uint64_t root, const Gone& gone) {
        std::vector<Fact> moved;
        const auto visit = [&](std::uint64_t holder, Held& held) {
            if (held.kind != Held::unknown || !gone(holder, names_[held.name]))
                return;
            const auto as = name({.kind = Name::left, .root = root, .holder = holder});
            const auto count = count_of(state, held);
            if (count)
                moved.push_back({as, held.added, count});
            held.name = as;
        };
        for (unsigned r = 0; r < 31; ++r)
            visit(r, state.x[r]);
        visit(kRegisterSp, state.sp);
        for (auto& slot : state.slots)
            visit(slot_holder(slot.at), slot.held);
        for (const auto& fact : moved) {
            forget(state.facts, fact.name, fact.added);
            know(state.facts, fact.name, fact.added, fact.count);
        }
    }

    // Before the instruction at `at` is read: what it made the time before is that no longer.
    void anew(State& state, std::uint64_t at) {
        if (!roots_.contains(at))
            return;
        rename(state, at, [&](std::uint64_t, const Name& named) { return named.root == at; });
        std::erase_if(state.facts, [&](const Fact& fact) {
            const auto& named = names_[fact.name];
            return named.root == at && named.kind != Name::left;
        });
        if (state.compared && names_[state.compared->name].root == at)
            state.compared.reset();
    }

    // ── where ways meet ──

    Held meet(const State& one, const Held& held, const State& other, const Held& another,
              std::uint64_t at, std::uint64_t holder, std::vector<Fact>& facts) {
        if (held == another)
            return held;
        const auto worked = [](const Held& each) {
            return each.kind == Held::target || each.kind == Held::computed;
        };
        if (held.kind == Held::mixed || another.kind == Held::mixed)
            return {.kind = Held::mixed};
        if (held.kind == Held::numbers && another.kind == Held::numbers) {
            const auto both = united(held.set, another.set);
            if (sets_[both].size() <= kMostNumbers)
                return {.kind = Held::numbers,
                        .address = held.address && another.address,
                        .set = both};
        }
        const bool alike = held.size == another.size && held.by_sign == another.by_sign;
        if (worked(held) || worked(another)) {
            if (held.kind == Held::computed && another.kind == Held::computed)
                return held;
            if (held.kind == Held::target && another.kind == Held::target && alike &&
                held.shift == another.shift) {
                auto out = held;
                out.set = united(held.set, another.set);
                out.bases = united(held.bases, another.bases);
                out.count = either(held.count, another.count);
                return out;
            }
            return {.kind = Held::mixed};
        }
        if (held.kind == Held::entry && another.kind == Held::entry && alike) {
            auto out = held;
            out.set = united(held.set, another.set);
            out.count = either(held.count, another.count);
            return out;
        }
        const auto as = name({.kind = Name::met, .root = at | kMet, .holder = holder});
        const auto count = either(count_of(one, held), count_of(other, another));
        forget(facts, as, 0);
        know(facts, as, 0, count);
        // A table's address that one way has and another does not say: a switch goes by it, and one
        // that comes with another address to a place that is not among the table's ends there.
        const auto addresses = [](const Held& each) {
            return each.kind == Held::unknown || (each.kind == Held::numbers && each.address)
                       ? each.set
                       : 0;
        };
        const auto some = united(addresses(held), addresses(another));
        return {.kind = Held::unknown,
                .name = as,
                .set = sets_[some].size() <= kMostNumbers ? some : 0};
    }

    // What `into` holds, with what comes by another way. Whether it changed.
    bool join(State& into, bool reached, State from, std::uint64_t at) {
        // A name of the meeting here that another holder still has from a time before is that
        // holder's own.
        rename(from, at | kMet, [&](std::uint64_t holder, const Name& named) {
            return named.kind == Name::met && named.root == (at | kMet) && named.holder != holder;
        });
        if (!reached) {
            into = std::move(from);
            return true;
        }
        State out;
        for (const auto& fact : into.facts) {
            const auto found = std::ranges::lower_bound(from.facts, kByValue(fact), {}, kByValue);
            if (found != from.facts.end() && kByValue(*found) == kByValue(fact))
                out.facts.push_back({fact.name, fact.added, either(fact.count, found->count)});
        }
        for (unsigned r = 0; r < 31; ++r)
            out.x[r] = meet(into, into.x[r], from, from.x[r], at, r, out.facts);
        out.sp = meet(into, into.sp, from, from.sp, at, kRegisterSp, out.facts);
        for (const auto& slot : into.slots) {
            const auto found = std::ranges::lower_bound(from.slots, slot.at, {}, &Slot::at);
            if (found != from.slots.end() && found->at == slot.at && found->bytes == slot.bytes)
                out.slots.push_back({slot.at, slot.bytes,
                                     meet(into, slot.held, from, found->held, at,
                                          slot_holder(slot.at), out.facts)});
        }
        if (into.compared == from.compared)
            out.compared = into.compared;
        // Where the ways do not agree on where in the frame a register points, it is not followed
        // on.
        out.out = into.out || from.out;
        const auto lost = [](const Held& one, const Held& other, const Held& both) {
            return (one.kind == Held::frame || other.kind == Held::frame) &&
                   both.kind != Held::frame;
        };
        for (unsigned r = 0; r < 31; ++r)
            out.out |= lost(into.x[r], from.x[r], out.x[r]);
        if (out == into)
            return false;
        into = std::move(out);
        return true;
    }

    // A way goes on to `to` with what `state` holds.
    void go(std::uint64_t to, State state) {
        if (!inside(to))
            return;
        if (leaders_.insert(to).second) {
            // What was read through it is read again up to it.
            if (auto before = in_.lower_bound(to); before != in_.begin())
                queue_.insert(std::prev(before)->first);
        }
        const auto [found, made] = in_.try_emplace(to);
        if (join(found->second, !made, std::move(state), to))
            queue_.insert(to);
    }

    // A place a jump that goes anywhere may come to.
    void landing(std::uint64_t at) {
        if (!inside(at) || at == begin_ || !landings_.insert(at).second)
            return;
        if (any_)
            go(at, *any_);
    }

    // A jump whose register names no table goes on to every such place.
    void go_anywhere(const State& state) {
        // One that takes the frame down leaves the function.
        if (framed_ && state.sp.kind == Held::frame && state.sp.added == 0)
            return;
        const bool reached = any_.has_value();
        if (!reached)
            any_.emplace();
        if (join(*any_, reached, state, end_))
            queue_.insert(kAnywhere);
    }

    // ── a block ──

    void read(std::uint64_t leader) {
        State state = in_.at(leader);
        for (auto at = leader; at + 4 <= end_; at += 4) {
            if (at != leader && leaders_.contains(at))
                return go(at, std::move(state));
            const auto word = context_.word_at(at);
            const auto flow = flow_of(word, at);
            switch (flow.kind) {
                case Flow::next:
                    step(state, word, at);
                    break;
                case Flow::leave:
                case Flow::stop:
                    return;
                case Flow::jump_register:
                    return through(std::move(state), word, at);
                case Flow::jump:
                    if (inside(flow.target))
                        return go(flow.target, std::move(state));
                    return;  // to another function, which returns for this one
                case Flow::conditional:
                    {
                        const bool bounds = (word & 0xff000010) == 0x54000000;
                        auto taken = state;
                        if (bounds)
                            bounded(taken, word & 0xf, true);
                        go(flow.target, std::move(taken));
                        if (bounds)
                            bounded(state, word & 0xf, false);
                        break;
                    }
                case Flow::call:
                case Flow::call_register:
                    if (!call(state, word, at, flow, 0))
                        return;
                    break;
            }
        }
    }

    // Whether the run put in at `at` is one, and its function.
    std::optional<std::uint32_t> put_in(std::uint64_t at, const Flow& flow, int depth) const {
        const auto* convention = context_.convention;
        if (!convention || depth >= kDeepest || !convention->put_in.contains(at))
            return std::nullopt;
        const auto target = target_of(context_, flow.target);
        if (target.imported || target.callee >= convention->straight.size() ||
            !convention->straight[target.callee])
            return std::nullopt;
        return target.callee;
    }

    // A run of one function read where it is put in. Whether what follows the call of it is come
    // to.
    bool run_put_in(State& state, std::uint32_t function, int depth) {
        const auto& straight = *context_.convention->straight[function];
        for (auto at = straight.begin; at < straight.end; at += 4) {
            const auto word = context_.word_at(at);
            const auto flow = flow_of(word, at);
            switch (flow.kind) {
                case Flow::next:
                    step(state, word, at);
                    break;
                case Flow::call:
                case Flow::call_register:
                    if (!call(state, word, at, flow, depth))
                        return false;
                    break;
                case Flow::jump:
                    if (const auto next = put_in(at, flow, depth))
                        return run_put_in(state, *next, depth + 1);
                    clobber(state, at);
                    return comes_back(context_, word, at);
                case Flow::leave:
                case Flow::jump_register:
                    return straight.last != Straight::leaves;
                case Flow::conditional:
                case Flow::stop:
                    return false;
            }
        }
        return true;
    }

    // Whether what `held` says is the address of a table in the image: numbers made as addresses,
    // of what is loaded and no function's. No program names them. Constants may lie in a segment
    // that is executed, so it is the functions that say what is code.
    bool of_a_table(const Held& held) const {
        return held.kind == Held::numbers && held.address &&
               std::ranges::all_of(sets_[held.set], [&](std::uint64_t value) {
                   const auto& functions = context_.image.functions;
                   const auto after =
                       std::ranges::upper_bound(functions, value, {}, &image::Function::address);
                   return value < context_.image.memory.size() &&
                          (after == functions.begin() ||
                           value - std::prev(after)->address >= std::prev(after)->size);
               });
    }
    // Something may have changed any word of the frame: what stays of it is what nothing but the
    // function's own code knows of.
    void forget_frame(State& state) const {
        std::erase_if(state.slots, [&](const Slot& slot) { return !of_a_table(slot.held); });
    }

    // A call, which may write `registers` (bits of x0 … x30) of those it need not keep.
    void clobber(State& state, std::uint64_t at, std::uint32_t registers = ~std::uint32_t{0}) {
        anew(state, at);
        for (unsigned r = 0; r <= 8; ++r)
            state.out |= state.x[r].kind == Held::frame;
        if (state.out)
            forget_frame(state);
        for (unsigned r = 0; r <= 30; ++r)
            if ((r <= 18 || r == 30) && (registers >> r & 1))
                state.x[r] = fresh(at, r);
        state.compared.reset();
    }

    // What a call of `flow` may write: of a function of the image what it and what it goes to
    // write, and the registers that carry its results.
    std::uint32_t written_by(const Flow& flow) const {
        if (flow.kind != Flow::call || !context_.clobbered)
            return ~std::uint32_t{0};
        const auto target = target_of(context_, flow.target);
        if (target.imported || target.callee >= context_.clobbered->size())
            return ~std::uint32_t{0};
        return (*context_.clobbered)[target.callee] | 0x40000003;
    }

    bool call(State& state, std::uint32_t word, std::uint64_t at, const Flow& flow, int depth) {
        if (flow.kind == Flow::call)
            if (const auto function = put_in(at, flow, depth))
                return run_put_in(state, *function, depth + 1);
        // A descriptor's function changes x0 and x30 alone, and writes nothing of the frame.
        if (flow.kind == Flow::call_register && calls_descriptor(context_, at)) {
            anew(state, at);
            state.x[0] = fresh(at, 0), state.x[30] = fresh(at, 30);
            state.compared.reset();
        } else {
            clobber(state, at, written_by(flow));
        }
        // One that keeps no convention may have changed any register it touches, but of those a
        // call keeps only the ones it was found to change, and its caller's frame.
        if (flow.kind == Flow::call && context_.convention) {
            const auto& handed = context_.convention->handed;
            if (const auto found = handed.find(target_of(context_, flow.target).callee);
                found != handed.end()) {
                forget_frame(state);
                const auto& effects = context_.convention->effects[found->first];
                auto changed = effects.changes.general;
                for (const auto& each : effects.restores)
                    if (each.to < 31)
                        changed |= std::uint64_t{1} << each.to;
                constexpr std::uint64_t kKept = 0x3ff80000;  // x19 … x29
                for (unsigned r = 0; r < 31; ++r)
                    if ((found->second.those.general & ~kKept | changed) >> r & 1)
                        state.x[r] = fresh(at, r);
                state.sp = moved(state.sp, static_cast<std::uint64_t>(found->second.moves), at,
                                 kRegisterSp);
            }
        }
        // A call that saves the registers is come back from again, after whatever was stored since.
        if (flow.kind == Flow::call)
            if (const auto target = target_of(context_, flow.target);
                !target.imported && context_.saving.contains(target.callee))
                forget_frame(state);
        for (const auto& site : function_.sites)
            if (at >= site.begin && at < site.end)
                go(site.pad, state);
        return flow.kind != Flow::call || comes_back(context_, word, at);
    }

    // The flags of a compare bound what was compared on the way of the branch where they say so.
    void bounded(State& state, unsigned condition, bool taken) const {
        if (!state.compared)
            return;
        const auto& of = *state.compared;
        std::uint64_t count = 0;
        if (of.carried) {  // HS: carried, so what was made is below what was added
            if ((condition == 2 && taken) || (condition == 3 && !taken))
                count = of.with;
        } else if ((condition == 8 && !taken) || (condition == 9 && taken)) {  // HI, LS
            count = of.with < kMostCases ? of.with + 1 : 0;
        } else if ((condition == 2 && !taken) || (condition == 3 && taken)) {  // HS, LO
            count = of.with;
        }
        know(state.facts, of.name, of.added, exactly(count));
    }

    // ── a jump through a register ──

    void through(State state, std::uint32_t word, std::uint64_t at) {
        const auto reg = field(word, 9, 5);
        const Held held = reg == 31 ? number(0) : state.x[reg];
        Jump jump;
        auto& to = jump.to;
        std::vector<std::uint64_t> places;
        switch (held.kind) {
            case Held::numbers:
                {
                    std::vector<std::uint64_t> within, without;
                    for (const auto value : sets_[held.set])
                        (inside(value) ? within : without).push_back(value);
                    if (without.empty())
                        places = std::move(within);
                    else if (!within.empty()) {
                        to.anywhere = true;
                        for (const auto each : within)
                            landing(each);
                    }  // else: a call of what is at those
                    break;
                }
            case Held::target:
                cases_of(held, places, to.why);
                break;
            case Held::computed:
                to.why = "T-5: a jump to an address worked out from a base, with no table";
                break;
            case Held::mixed:
                to.why = "T-5: a jump to an address that a switch makes on one way alone";
                break;
            default:
                jump.unknown = true;
                break;
        }
        if (!to.why.empty() && marked_)
            to.why = {}, to.anywhere = true;  // every place it can come to is marked
        to.places = places;
        const bool anywhere = to.anywhere || jump.unknown;
        jumps_[at] = std::move(jump);
        for (const auto place : places)
            go(place, state);
        if (anywhere)
            go_anywhere(state);
    }

    // The places of a switch: what its table says for each value its index takes. Where the ways
    // here have different tables, what each of them says: the address a way computes is among
    // those, and a place that no way computes is only never come to.
    void cases_of(const Held& held, std::vector<std::uint64_t>& places, std::string_view& why) {
        const auto& tables = sets_[held.set];
        const auto& bases = sets_[held.bases];
        if (std::ranges::contains(tables, kNotKnown)) {
            why = "T-5: a switch whose table is not found";
        } else if (bases.size() != 1) {
            why = "T-5: a switch whose places are counted from one of several";
        } else {
            // Where no comparison says how many cases there are, for the compiler knew what values
            // there can be, the table says it: it ends where something else begins that the code
            // has the address of, or before the first entry that leads out of the function. An
            // entry too many is a place more that is never come to.
            const auto& memory = context_.image.memory;
            const bool is_exact = held.count && !(held.count & 1);
            const std::uint64_t most = held.count ? held.count / 2 : kMostCases;
            for (const auto table : tables) {
                auto count = most;
                if (!is_exact) {
                    const auto next = std::ranges::upper_bound(context_.referred, table);
                    const auto end = next == context_.referred.end() ? memory.size() : *next;
                    count = table < end ? std::min(count, (end - table) / held.size) : 0;
                }
                bool within =
                    count && table <= memory.size() && count * held.size <= memory.size() - table;
                for (std::uint64_t i = 0; within && i < count; ++i) {
                    std::uint64_t value = 0;
                    std::memcpy(&value, memory.data() + table + i * held.size, held.size);
                    if (held.by_sign)
                        value = static_cast<std::uint64_t>(sign_extend(value, held.size * 8));
                    const auto place = bases.front() + (value << held.shift);
                    within = inside(place);
                    if (!within && !is_exact && i) {
                        within = true;
                        break;
                    }
                    places.push_back(place);
                }
                if (!within) {
                    why = is_exact ? "T-5: a switch that goes outside its function"
                                   : "T-5: a switch whose bound is not found";
                    places.clear();
                    return;
                }
            }
            std::ranges::sort(places);
            places.erase(std::ranges::unique(places).begin(), places.end());
        }
    }

    // ── one instruction ──

    // An address an instruction makes within the function may be jumped to, but where it is
    // only the base a switch's entry is then added to: in the register itself, or in another that
    // is then branched to, which leaves both as scratch.
    void made_address(std::uint64_t value, std::uint64_t at, unsigned reg) {
        if (!inside(value))
            return;
        for (auto next = at + 4; next < end_ && next <= at + 8; next += 4) {
            const auto word = context_.word_at(next);
            const bool adds =
                (word & 0xff200000) == 0x8b000000 || (word & 0xffe00000) == 0x8b200000;
            if (adds && field(word, 9, 5) == reg && field(word, 20, 16) != reg &&
                (field(word, 4, 0) == reg ||
                 context_.word_at(next + 4) == (0xd61f0000 | field(word, 4, 0) << 5)))
                return;
            const bool loads = (word & 0x3b200c00) == 0x38200800;
            if (!loads || field(word, 4, 0) == reg || field(word, 9, 5) == reg ||
                field(word, 20, 16) == reg)
                break;
        }
        landing(value);
    }

    // Which of x0 … x30 `word` writes (bits 0 to 30) and reads (bits 32 to 62).
    std::uint64_t used(std::uint32_t word) {
        if (context_.used)
            if (const auto found = context_.used->find(word); found != context_.used->end())
                return found->second;
        const auto [found, made] = used_.try_emplace(word);
        if (made)
            found->second = general_used(word);
        return found->second;
    }

    // Every word of the frame that a store of `bytes` at `at` touches.
    static void overwrite(State& state, std::int64_t at, unsigned bytes) {
        const auto past = plus(at, bytes);
        std::erase_if(state.slots, [&](const Slot& slot) {
            return slot.at < past && at < plus(slot.at, slot.bytes);
        });
    }

    Held moved(const Held& held, std::uint64_t by, std::uint64_t at, std::uint64_t holder) {
        auto out = held;
        if (!by)
            return out;
        switch (held.kind) {
            case Held::numbers:
                {
                    auto values = sets_[held.set];
                    for (auto& value : values)
                        value += by;
                    out.set = set_of(std::move(values));
                    return out;
                }
            case Held::unknown:
                out.set = 0;
                [[fallthrough]];
            case Held::frame:
                out.added = plus(held.added, by);
                return out;
            case Held::entry:
                return fresh(at, holder);
            default:
                return {.kind = Held::computed};
        }
    }

    // A load or a store of `bytes` at `offset` from the register `base`.
    void access(State& state, unsigned base, std::int64_t offset, unsigned bytes, bool loads,
                bool vector, unsigned reg, std::uint64_t at) {
        const auto from = base == 31 ? state.sp : state.x[base];
        if (!loads && !vector && reg != 31 && state.x[reg].kind == Held::frame)
            state.out = true;
        if (from.kind != Held::frame) {
            if (loads && !vector && reg != 31)
                state.x[reg] = fresh(at, reg);
            else if (!loads && state.out)
                forget_frame(state);  // where it stores is not known
            return;
        }
        const auto where = plus(from.added, static_cast<std::uint64_t>(offset));
        if (!loads) {
            const auto stored = reg == 31 ? number(0) : state.x[reg];
            overwrite(state, where, bytes);
            if (!vector && (bytes == 4 || bytes == 8))
                state.slots.insert(std::ranges::lower_bound(state.slots, where, {}, &Slot::at),
                                   {where, static_cast<std::uint8_t>(bytes), stored});
            return;
        }
        if (vector || reg == 31)
            return;
        const auto found = std::ranges::lower_bound(state.slots, where, {}, &Slot::at);
        const bool there = found != state.slots.end() && found->at == where;
        if (there && found->bytes >= bytes) {
            state.x[reg] = found->held;
            return;
        }
        state.x[reg] = fresh(at, reg);
        // What is read again, with nothing written between, is the same value.
        if (!there && (bytes == 4 || bytes == 8))
            state.slots.insert(found, {where, static_cast<std::uint8_t>(bytes), state.x[reg]});
    }

    void write_back(State& state, unsigned base, std::int64_t by, std::uint64_t at) {
        auto& held = base == 31 ? state.sp : state.x[base];
        held = moved(held, static_cast<std::uint64_t>(by), at, base);
    }

    void step(State& state, std::uint32_t word, std::uint64_t at) {
        anew(state, at);
        const auto rd = field(word, 4, 0), rn = field(word, 9, 5), rm = field(word, 20, 16);
        const bool wide = bit(word, 31);
        const auto of = [&](unsigned r) { return r == 31 ? number(0) : state.x[r]; };
        const auto of_sp = [&](unsigned r) { return r == 31 ? state.sp : state.x[r]; };
        const auto put = [&](unsigned r, const Held& value) {
            if (r != 31)
                state.x[r] = value;
        };
        const auto put_sp = [&](unsigned r, const Held& value) {
            (r == 31 ? state.sp : state.x[r]) = value;
        };
        // What is compared is a value of its own, though it was read as an entry may be (a switch
        // upon a byte), or is one of some numbers: the bound a branch then puts on it holds on the
        // way it takes, and a way on which no number of them passes is one the program does not
        // take. What the numbers said of it stays as its bound.
        const auto named = [&](unsigned r) {
            const auto held = of(r);
            if (held.kind == Held::numbers && !held.address) {
                const auto count = count_of(state, held);
                const auto as = fresh(at, r);
                put(r, as);
                forget(state.facts, as.name, 0);
                know(state.facts, as.name, 0, count);
            } else if (held.kind != Held::unknown && held.kind != Held::numbers &&
                       held.kind != Held::frame) {
                put(r, fresh(at, r));
            }
            return of(r);
        };

        // The frame's address, used otherwise than to reach the frame.
        const auto uses = [&](const Held& held) { state.out |= held.kind == Held::frame; };
        if ((word & 0x1f000000) == 0x10000000) {  // ADR, ADRP
            const auto offset = sign_extend(field(word, 23, 5) << 2 | field(word, 30, 29), 21);
            const auto value =
                wide ? (at & ~std::uint64_t{0xfff}) + static_cast<std::uint64_t>(offset * 4096)
                     : at + static_cast<std::uint64_t>(offset);
            put(rd, number(value, true));
            if (!wide)
                made_address(value, at, rd);
            return;
        }
        const auto moved_in = std::uint64_t{field(word, 20, 5)} << (16 * field(word, 22, 21));
        const auto kept = wide ? ~std::uint64_t{0} : std::uint64_t{0xffffffff};
        if ((word & 0x7f800000) == 0x52800000)  // MOVZ
            return put(rd, number(moved_in));
        if ((word & 0x7f800000) == 0x12800000)  // MOVN
            return put(rd, number(~moved_in & kept));
        if ((word & 0x7f800000) == 0x72800000) {  // MOVK
            const auto before = single(of(rd));
            const auto mask = std::uint64_t{0xffff} << (16 * field(word, 22, 21));
            return put(rd, before ? number(((*before & ~mask) | moved_in) & kept) : fresh(at, rd));
        }
        if ((word & 0x7fe0fc00) == 0x6b000000 && rd == 31) {  // CMP of two registers
            uses(of(rn)), uses(of(rm));
            const auto with = single(of(rm));
            const auto held = with ? named(rn) : of(rn);
            state.compared.reset();
            if (with && held.kind == Held::unknown)
                state.compared = {held.name, held.added, *with, false};
            return;
        }
        if ((word & 0x1f800000) == 0x11000000) {  // ADD, SUB (immediate), with or without flags
            const auto by = std::uint64_t{field(word, 21, 10)} << (bit(word, 22) ? 12 : 0);
            const bool flags = bit(word, 29), takes = bit(word, 30);
            if (flags && takes && rn != 31)
                named(rn);
            const auto from = of_sp(rn);
            const auto made = moved(from, takes ? 0 - by : by, at, rd);
            if (flags) {
                uses(from);
                state.compared.reset();
                if (takes && from.kind == Held::unknown)
                    state.compared = {from.name, from.added, by, false};
                else if (!takes && rd != 31 && made.kind == Held::unknown)
                    state.compared = {made.name, made.added, by, true};
                return put(rd, made);
            }
            put_sp(rd, made);
            if (rd != 31 && !takes && made.kind == Held::numbers)
                for (const auto value : std::vector(sets_[made.set]))
                    made_address(value, at, rd);
            return;
        }
        if ((word & 0x1f800000) == 0x12000000) {  // AND, ORR, EOR, ANDS (immediate)
            const auto operation = field(word, 30, 29);
            const auto mask =
                bit_mask(field(word, 22, 22), field(word, 21, 16), field(word, 15, 10), wide);
            const auto from = of(rn);
            uses(from);
            auto made = fresh(at, rd);
            if ((operation == 0 || operation == 3) && mask) {
                if (from.kind == Held::unknown) {
                    // The same mask of the same value is the same value: a bound found for one
                    // holds for the other.
                    made.name = name({.kind = Name::masked,
                                      .root = names_[from.name].root,
                                      .of = from.name,
                                      .added = from.added,
                                      .mask = *mask});
                } else if (from.kind == Held::numbers) {
                    auto values = sets_[from.set];
                    for (auto& value : values)
                        value &= *mask;
                    made = {.kind = Held::numbers, .set = set_of(std::move(values))};
                }
                if (made.kind == Held::unknown && (*mask & (*mask + 1)) == 0 && *mask < kMostCases)
                    know(state.facts, made.name, made.added, at_most(*mask + 1));
            }
            if (operation == 3) {
                state.compared.reset();
                return put(rd, made);
            }
            return put_sp(rd, made);
        }
        if ((word & 0x7fe0ffe0) == 0x2a0003e0)  // MOV (register)
            return put(rd, of(rm));
        if (((word & 0xffc00000) == 0xd3400000 || (word & 0xffc00000) == 0x53000000 ||
             (word & 0xffc00000) == 0x93400000) &&
            field(word, 21, 16) == 0)  // UXTB, UXTH, UXTW, SXTW: the same value, where the
            return put(rd, of(rn));    // compiler has bounded it
        // SUB (extended register) from the stack pointer: a frame that is larger than one
        // instruction's number.
        if ((word & 0xffe06000) == 0xcb206000)
            if (const auto by = single(of(rm)); by && of_sp(rn).kind == Held::frame)
                return put_sp(rd, moved(of_sp(rn), 0 - (*by << field(word, 12, 10)), at, rd));
        const bool add_extended = (word & 0xffe00000) == 0x8b200000,
                   add_shifted = (word & 0xff200000) == 0x8b000000 && field(word, 23, 22) == 0;
        if (add_extended || add_shifted) {
            const auto shift = add_extended ? field(word, 12, 10) : field(word, 15, 10);
            const auto option = field(word, 15, 13);
            auto one = add_extended ? of_sp(rn) : of(rn), other = of(rm);
            if (add_shifted && shift == 0 && one.kind == Held::entry && other.kind == Held::numbers)
                std::swap(one, other);
            const auto within = [&](const Held& held) {
                return held.kind == Held::numbers &&
                       std::ranges::any_of(sets_[held.set],
                                           [&](std::uint64_t value) { return inside(value); });
            };
            auto made = fresh(at, rd);
            if (one.kind == Held::numbers && other.kind == Held::entry) {
                made = other;
                made.kind = Held::target;
                made.bases = one.set;
                made.shift = static_cast<std::uint8_t>(shift);
                if (add_extended && (option & 4) && (8u << (option & 3)) <= made.size * 8u)
                    made.by_sign = true;
            } else if (one.kind == Held::frame && single(other)) {
                made = moved(one, *single(other) << shift, at, rd);
            } else if (within(one) || within(other) || one.kind == Held::numbers ||
                       one.kind == Held::target || one.kind == Held::computed) {
                made = {.kind = Held::computed};  // an address worked out from a base
            }
            if (made.kind != Held::frame)
                uses(one), uses(other);
            return add_extended ? put_sp(rd, made) : put(rd, made);
        }
        if ((word & 0x3b200c00) == 0x38200800 && !bit(word, 26)) {  // LDR, STR (register offset)
            const auto size = 1u << field(word, 31, 30), opc = field(word, 23, 22);
            if (size == 8 && opc == 2)
                return;  // a prefetch
            const auto base = of_sp(rn), index = of(rm);
            uses(index);
            // At a place of the frame an index that is one number says, the access is as one at an
            // offset written in the instruction.
            if (base.kind == Held::frame) {
                if (const auto number_of = single(index)) {
                    const auto offset = static_cast<std::int64_t>(
                        *number_of << (bit(word, 12) ? field(word, 31, 30) : 0));
                    return access(state, rn, offset, size, opc != 0, false, rd, at);
                }
            }
            if (opc == 0) {  // a store whose place is not known
                if (rd != 31)
                    uses(state.x[rd]);
                if (base.kind == Held::frame || state.out)
                    forget_frame(state);
                return;
            }
            // An index that was read from a table itself is some number that its bytes hold.
            const bool indexed = index.kind == Held::unknown || index.kind == Held::numbers ||
                                 index.kind == Held::entry;
            const auto count = index.kind != Held::entry         ? count_of(state, index)
                               : index.by_sign || index.size > 2 ? 0
                                                                 : at_most(1u << index.size * 8);
            Held made{.kind = Held::entry,
                      .size = static_cast<std::uint8_t>(size),
                      .by_sign = opc >= 2,
                      .count = count};
            if (base.kind == Held::numbers && indexed)
                made.set = base.set;
            else if (rn != 31 && base.kind != Held::frame && indexed && index.kind != Held::numbers)
                made.set = base.kind == Held::unknown && base.set ? base.set : set_of({kNotKnown});
            else
                made = fresh(at, rd);
            return put(rd, made);
        }
        if ((word & 0x3b000000) == 0x39000000 || (word & 0x3b200000) == 0x38000000) {
            // LDR, STR (immediate, unscaled, and with the register moved)
            const bool vector = bit(word, 26), offset_scaled = bit(word, 24);
            const auto size = field(word, 31, 30), opc = field(word, 23, 22);
            const unsigned scale = vector && (opc & 2) ? 4 : size;
            const bool loads = vector ? (opc & 1) != 0 : opc != 0;
            if (!vector && size == 3 && opc == 2)
                return;  // PRFM
            const auto mode = offset_scaled ? 0u : field(word, 11, 10);
            const std::int64_t immediate =
                offset_scaled ? static_cast<std::int64_t>(field(word, 21, 10)) << scale
                              : sign_extend(field(word, 20, 12), 9);
            access(state, rn, mode == 1 ? 0 : immediate, 1u << scale, loads, vector, rd, at);
            if (mode & 1)
                write_back(state, rn, immediate, at);
            return;
        }
        if ((word & 0x3a000000) == 0x28000000) {  // LDP, STP
            const bool vector = bit(word, 26), loads = bit(word, 22);
            const auto opc = field(word, 31, 30), mode = field(word, 24, 23);
            const unsigned scale = vector ? 2 + opc : opc == 2 ? 3 : 2;
            const std::int64_t immediate = sign_extend(field(word, 21, 15), 7) * (1 << scale);
            const std::int64_t offset = mode == 1 ? 0 : immediate;
            const unsigned bytes = 1u << scale, second = field(word, 14, 10);
            // The base as it was: a pair may load the register it is addressed by.
            const auto before = of_sp(rn);
            access(state, rn, offset, bytes, loads, vector, rd, at);
            const auto after = of_sp(rn);
            put_sp(rn, before);
            access(state, rn, offset + bytes, bytes, loads, vector, second, at);
            if (rn != 31 && loads && !vector && (rd == rn || second == rn))
                put_sp(rn, rd == rn ? after : of(rn));
            else
                put_sp(rn, before);
            if (mode & 1)
                write_back(state, rn, immediate, at);
            return;
        }
        const auto use = used(word);
        const auto read = static_cast<std::uint32_t>(use >> 32);
        for (unsigned r = 0; r < 31; ++r)
            if (read >> r & 1)
                uses(state.x[r]);
        // Another store (of several registers, under a lock, of a block of zeroes): where it is of
        // the frame, or may be, nothing of the frame is known after.
        const bool stores =
            ((word & 0x0a000000) == 0x08000000 && (word & 0x3b000000) != 0x18000000) ||
            (word & 0xffffffe0) == 0xd50b7420;  // DC ZVA
        if (stores && (of_sp(rn).kind == Held::frame || state.out))
            forget_frame(state);
        // The stack pointer moved by what is not a number: where it then is, is not said.
        if ((word & 0x1fe00000) == 0x0b200000 && !bit(word, 29) && rd == 31) {
            uses(state.sp);
            state.sp = fresh(at, kRegisterSp);
        }
        const auto registers = static_cast<std::uint32_t>(use);
        for (unsigned r = 0; r < 31; ++r)
            if (registers >> r & 1)
                state.x[r] = fresh(at, r);
        if (flags_left(word))
            state.compared.reset();
    }

    const Context& context_;
    const image::Function& function_;
    std::uint64_t begin_, end_;
    bool marked_{false};  // its indirect targets are marked (BTI)
    bool framed_{false};  // it moves the stack pointer
    std::map<std::vector<std::uint64_t>, std::uint32_t> set_ids_;
    std::vector<std::vector<std::uint64_t>> sets_;
    std::map<Name, std::uint32_t> name_ids_;
    std::vector<Name> names_;
    std::unordered_set<std::uint64_t> roots_;  // of the names there are
    std::set<std::uint64_t> leaders_, queue_, landings_;
    std::map<std::uint64_t, State> in_;  // of each block come to, what holds where it begins
    std::optional<State> any_;           // what the jumps that go anywhere go with
    std::map<std::uint64_t, Jump> jumps_;
    std::unordered_map<std::uint32_t, std::uint64_t> used_;
};

}  // namespace

Jumps read_jumps(const Context& context, const image::Function& function, std::uint64_t end) {
    return Reading{context, function, end}.run();
}

// A function of another image is known by its name alone: these are the ones that do not return by
// what C, POSIX and the C++ ABI say of them, as the compiler took them not to. Of the C++
// libraries' own, those that throw.
bool never_returns(std::string_view name) {
    constexpr std::array<std::string_view, 26> kNames{"kal_exit",
                                                      "kal_abort",
                                                      "oki_exit",
                                                      "abort",
                                                      "exit",
                                                      "_exit",
                                                      "_Exit",
                                                      "quick_exit",
                                                      "pthread_exit",
                                                      "thrd_exit",
                                                      "longjmp",
                                                      "_longjmp",
                                                      "siglongjmp",
                                                      "__assert_fail",
                                                      "__stack_chk_fail",
                                                      "__cxa_throw",
                                                      "__cxa_rethrow",
                                                      "__cxa_bad_cast",
                                                      "__cxa_bad_typeid",
                                                      "__cxa_pure_virtual",
                                                      "__cxa_deleted_virtual",
                                                      "__cxa_call_terminate",
                                                      "__cxa_call_unexpected",
                                                      "__cxa_throw_bad_array_new_length",
                                                      "_Unwind_Resume",
                                                      "_ZSt9terminatev"};
    return std::ranges::contains(kNames, name) ||
           ((name.starts_with("_ZSt") || name.starts_with("_ZNSt")) && name.contains("__throw_"));
}

std::unordered_set<std::uint32_t> ending_imports(const Context& context) {
    std::unordered_set<std::uint32_t> out;
    for (std::size_t i = 0; i < context.callee_of_import.size(); ++i)
        if (context.callee_of_import[i] != ir::kNone &&
            never_returns(context.image.imports[i].name))
            out.insert(context.callee_of_import[i]);
    return out;
}

std::vector<bool> may_return(const Context& context, std::span<const image::Function> functions,
                             std::span<const std::uint64_t> limits) {
    const auto count = static_cast<std::uint32_t>(functions.size());
    // Built up from none: a function comes back once some way through it is found to. The words
    // the image's data points by are needed too: a call through a stub of the procedure linkage
    // table is a call of what its word holds.
    Context found = context;
    found.returns.assign(count, false);
    std::vector<std::vector<std::uint32_t>> callers(count);
    for (std::uint32_t f = 0; f < count; ++f)
        for (auto at = functions[f].address; at + 4 <= limits[f]; at += 4) {
            const auto flow = flow_of(context.word_at(at), at);
            if ((flow.kind != Flow::call && flow.kind != Flow::jump &&
                 flow.kind != Flow::conditional) ||
                (flow.target >= functions[f].address && flow.target < limits[f]))
                continue;
            if (const auto target = target_of(context, flow.target);
                !target.imported && target.callee < count && target.callee != f)
                callers[target.callee].push_back(f);
        }
    std::vector<bool> seen;
    std::vector<std::uint64_t> work;
    const auto comes = [&](std::uint32_t f) {
        const auto begin = functions[f].address, end = limits[f];
        seen.assign((end - begin) / 4, false);
        work.assign(1, begin);
        while (!work.empty()) {
            const auto at = work.back();
            work.pop_back();
            if (at < begin || at + 4 > end) {  // run on into what follows
                const auto next = found.function_at.find(at);
                if (next != found.function_at.end() && found.returns[next->second])
                    return true;
                continue;
            }
            if (seen[(at - begin) / 4])
                continue;
            seen[(at - begin) / 4] = true;
            const auto word = context.word_at(at);
            const auto flow = flow_of(word, at);
            switch (flow.kind) {
                case Flow::leave:
                case Flow::jump_register:
                    return true;
                case Flow::stop:
                    break;
                case Flow::next:
                    if (word != kSystemCall || at + 8 <= end)
                        work.push_back(at + 4);
                    break;
                case Flow::call:
                case Flow::call_register:
                    // An exception it passes on may be caught here.
                    for (const auto& site : functions[f].sites)
                        if (at >= site.begin && at < site.end)
                            work.push_back(site.pad);
                    if (!calls(word) || comes_back(found, word, at))
                        work.push_back(at + 4);
                    break;
                case Flow::jump:
                case Flow::conditional:
                    if (flow.target >= begin && flow.target < end)
                        work.push_back(flow.target);
                    else if (comes_back(found, word, at))
                        return true;
                    if (flow.kind == Flow::conditional)
                        work.push_back(at + 4);
                    break;
            }
        }
        return false;
    };
    std::deque<std::uint32_t> waiting_list;
    std::vector<bool> waiting(count, true);
    for (std::uint32_t f = 0; f < count; ++f)
        waiting_list.push_back(f);
    while (!waiting_list.empty()) {
        const auto f = waiting_list.front();
        waiting_list.pop_front();
        waiting[f] = false;
        if (found.returns[f] || !(context.saving.contains(f) || comes(f)))
            continue;
        found.returns[f] = true;
        for (const auto caller : callers[f])
            if (!waiting[caller])
                waiting[caller] = true, waiting_list.push_back(caller);
    }
    return std::move(found.returns);
}

}  // namespace okbc::aarch64
