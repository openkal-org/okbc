// A function takes what it reads and gives what some caller uses, seen over the whole module. Any
// function may be called through an address (an image may hold its functions as offsets from a
// table), so a narrowed one is called so through a function of the uniform signature that calls it,
// and it keeps a result unless it hands back what it took. Narrowing is done where the calls get
// shorter by more than that function costs, and in every function that calls itself, directly or
// through others: there each parameter less is a shallower frame at every level.
//
// Each function is looked at once, by itself, and says what of its callees' and its own parameters
// and results follows from what (its summary); the whole module is decided from those alone, and
// then each function is rewritten by itself.
module okbc.pass;

import std;
import okbc.ir;
import :body;

namespace okbc::pass {

namespace {

using ir::Op;
using ir::Type;
using ir::Value;

// A parameter or a result of a function, as one number: what an implication is of.
constexpr std::uint32_t kPlaces = 12;  // ten parameters at most, two results
constexpr std::int64_t kFramePointer = 12,
                       kLink = 13;  // the words of a task that a call hands the frame on in
constexpr std::uint32_t taken_at(std::uint32_t function, std::uint32_t parameter) {
    return function * kPlaces + parameter;
}
constexpr std::uint32_t given_at(std::uint32_t function, std::uint32_t result) {
    return function * kPlaces + 10 + result;
}
constexpr std::uint32_t kAlways = 0xffffffff;

// Sets of what can make a value needed, one bit each, the first standing for "needed whatever
// happens".
class Reasons {
public:
    Reasons(std::size_t values, std::size_t reasons)
        : words_{(reasons + 63) / 64}, bits_(values * words_, 0) {}

    // Adds the reasons of `from` to those of `into`. Says whether anything was added.
    bool add(Value into, Value from) {
        auto* const to = bits_.data() + into * words_;
        if (to[0] & 1)
            return false;
        const auto* const of = bits_.data() + from * words_;
        if (of[0] & 1)
            return only_always(into);
        bool changed = false;
        for (std::size_t w = 0; w < words_; ++w)
            if (of[w] & ~to[w])
                to[w] |= of[w], changed = true;
        return changed;
    }
    bool add_one(Value into, std::size_t reason) {
        auto* const to = bits_.data() + into * words_;
        if (to[0] & 1)
            return false;
        if (reason == 0)
            return only_always(into);
        const auto bit = std::uint64_t{1} << (reason % 64);
        if (to[reason / 64] & bit)
            return false;
        to[reason / 64] |= bit;
        return true;
    }
    template <class F>
    void each(Value value, F found) const {
        const auto* const of = bits_.data() + value * words_;
        for (std::size_t w = 0; w < words_; ++w)
            for (auto rest = of[w]; rest; rest &= rest - 1)
                found(w * 64 + static_cast<std::size_t>(std::countr_zero(rest)));
    }
private:
    bool only_always(Value value) {
        std::fill_n(bits_.data() + value * words_, words_, 0);
        bits_[value * words_] = 1;
        return true;
    }
    std::size_t words_;
    std::vector<std::uint64_t> bits_;
};

// The functions on a cycle of direct calls: the strongly connected parts of the call graph that
// have an edge, found without recursion (an image's call chains are longer than a stack).
std::vector<bool> find_recursive(std::span<const Summary> summaries, std::uint32_t narrowable) {
    std::vector<bool> on_cycle(narrowable, false), open(narrowable, false);
    std::vector<std::uint32_t> number(narrowable, ir::kNone), lowest(narrowable, 0), opened;
    std::vector<std::pair<std::uint32_t, std::size_t>>
        path;  // a function and the next of its calls to follow
    std::uint32_t next = 0;
    const auto enter = [&](std::uint32_t f) {
        number[f] = lowest[f] = next++;
        opened.push_back(f), open[f] = true;
        path.push_back({f, 0});
    };
    for (std::uint32_t root = 0; root < narrowable; ++root) {
        if (number[root] != ir::kNone)
            continue;
        enter(root);
        while (!path.empty()) {
            const auto f = path.back().first;
            if (const auto at = path.back().second++; at < summaries[f].calls.size()) {
                const auto g = summaries[f].calls[at].first;
                if (g == f)
                    on_cycle[f] = true;
                if (number[g] == ir::kNone)
                    enter(g);
                else if (open[g])
                    lowest[f] = std::min(lowest[f], number[g]);
                continue;
            }
            path.pop_back();
            if (!path.empty())
                lowest[path.back().first] = std::min(lowest[path.back().first], lowest[f]);
            if (lowest[f] != number[f])
                continue;
            const bool alone = opened.back() == f;
            for (std::uint32_t g = ir::kNone; g != f;) {
                g = opened.back();
                opened.pop_back(), open[g] = false;
                if (!alone)
                    on_cycle[g] = true;
            }
        }
    }
    return on_cycle;
}

void substitute(Body& body, const std::vector<std::pair<Value, Value>>& aliases) {
    std::vector<Value> to(body.types.size(), ir::kNone);
    for (const auto& [from, instead] : aliases)
        to[from] = instead;
    const auto change = [&](Value& value) {
        if (value != ir::kNone && to[value] != ir::kNone)
            value = to[value];
    };
    for (auto& part : body.parts) {
        for (auto& node : part.code)
            for (auto& operand : node.operands)
                change(operand);
        change(part.exit.on);
        for (auto& value : part.exit.results)
            change(value);
        for (auto& edge : part.exit.edges)
            for (auto& value : edge.arguments)
                change(value);
    }
}

}  // namespace

Summary summarize(const ir::Function& function, std::uint32_t at, std::uint32_t narrowable) {
    const auto body = take_apart(function);
    const bool narrows = at < narrowable;
    Summary out;

    // The reasons: always; each of its own results; each parameter of a function it calls.
    std::vector<std::uint32_t> reasons{kAlways};
    if (narrows)
        for (std::uint32_t r = 0; r < function.signature.gives.size(); ++r)
            reasons.push_back(given_at(at, r));
    std::unordered_map<std::uint32_t, std::size_t> reason_of;
    const auto reason = [&](std::uint32_t place) {
        const auto [found, made] = reason_of.try_emplace(place, reasons.size());
        if (made)
            reasons.push_back(place);
        return found->second;
    };
    std::unordered_map<std::uint32_t, std::uint32_t> calls;
    for (const auto& part : body.parts)
        for (const auto& node : part.code)
            if (node.it.op == Op::call && node.it.callee < narrowable) {
                ++calls[node.it.callee];
                for (std::uint32_t j = 0; j < node.operands.size(); ++j)
                    reason(taken_at(node.it.callee, j));
            }
    out.calls.assign(calls.begin(), calls.end());
    std::sort(out.calls.data(), out.calls.data() + out.calls.size());

    // Where each value comes from: an operation, or what the edges into its block give.
    std::vector<const Node*> made(body.types.size(), nullptr);
    std::vector<std::vector<Value>> given(
        body.types.size());  // of a parameter: what the edges give it
    for (const auto& part : body.parts) {
        for (const auto& node : part.code)
            for (std::uint32_t r = 0; r < node.it.result_count; ++r)
                made[node.it.result + r] = &node;
        for (const auto& edge : part.exit.edges) {
            const auto& parameters = body.parts[edge.to].parameters;
            for (std::size_t i = 0; i < parameters.size(); ++i)
                given[parameters[i]].push_back(edge.arguments[i]);
        }
    }
    for (const auto& part : body.parts)
        for (const auto& node : part.code)
            if (node.it.op == Op::slot_get &&
                (node.it.immediate == kFramePointer || node.it.immediate == kLink))
                out.frame |= node.it.immediate == kFramePointer ? 1 : 2;

    // What is needed only where its result is.
    const auto by_result = [](Op op) {
        return ir::is_pure(op) || op == Op::load || op == Op::load_s || op == Op::slot_get;
    };

    Reasons why{body.types.size(), reasons.size()};
    std::vector<Value> work;
    std::vector<bool> queued(body.types.size(), false);
    const auto again = [&](Value value) {
        if (!queued[value])
            queued[value] = true, work.push_back(value);
    };
    const auto because = [&](Value value, std::size_t which) {
        if (why.add_one(value, which))
            again(value);
    };
    for (const auto& part : body.parts) {
        if (part.exit.on != ir::kNone)
            because(part.exit.on, 0);
        for (std::size_t r = 0; r < part.exit.results.size(); ++r)
            because(part.exit.results[r], narrows ? 1 + r : 0);
        for (const auto& node : part.code) {
            if (node.it.op == Op::call && node.it.callee < narrowable) {
                for (std::uint32_t j = 0; j < node.operands.size(); ++j)
                    because(node.operands[j], reason_of.at(taken_at(node.it.callee, j)));
            } else if (!by_result(node.it.op)) {
                for (const auto operand : node.operands)
                    because(operand, 0);
            }
        }
    }
    // Back from each value to what it is made of.
    while (!work.empty()) {
        const auto value = work.back();
        work.pop_back();
        queued[value] = false;
        const auto back = [&](Value from) {
            if (why.add(from, value))
                again(from);
        };
        if (const auto* const node = made[value]) {
            if (by_result(node->it.op))
                for (const auto operand : node->operands)
                    back(operand);
        } else {
            for (const auto from : given[value])
                back(from);
        }
    }

    const auto follows = [&](Value value, std::uint32_t place) {
        why.each(value, [&](std::size_t which) { out.follows.push_back({reasons[which], place}); });
    };
    if (narrows && !body.parts.empty()) {
        const auto& parameters = body.parts[0].parameters;
        for (std::uint32_t i = 0; i < parameters.size(); ++i)
            follows(parameters[i], taken_at(at, i));
    }
    for (const auto& part : body.parts)
        for (const auto& node : part.code)
            if (node.it.op == Op::call && node.it.callee < narrowable)
                for (std::uint32_t r = 0; r < node.it.result_count; ++r)
                    follows(node.it.result + r, given_at(node.it.callee, r));

    // The results it hands back as it took them: the parameter of the same number, on every way
    // out.
    if (narrows) {
        const auto& parameters = body.parts[0].parameters;
        for (std::uint32_t r = 0; r < function.signature.gives.size(); ++r)
            out.passed |= 1u << r;
        for (const auto& part : body.parts) {
            if (part.exit.end != ir::End::give)
                continue;
            for (std::uint32_t r = 0; r < function.signature.gives.size(); ++r)
                if (r >= parameters.size() || part.exit.results[r] != parameters[r])
                    out.passed &= static_cast<std::uint8_t>(~(1u << r));
        }
    }
    return out;
}

Narrowed decide(std::span<const Summary> summaries, const ir::Module& declared,
                std::uint32_t narrowable) {
    Narrowed out;
    out.takes.assign(narrowable, 0), out.gives.assign(narrowable, 0);
    for (const auto& summary : summaries)
        out.frame.push_back(summary.frame);

    // The implications, by what they follow from.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> follows;
    std::vector<std::uint32_t> first;  // of those of each place
    for (const auto& summary : summaries)
        follows.insert(follows.end(), summary.follows.begin(), summary.follows.end());
    std::sort(follows.data(), follows.data() + follows.size());
    first.assign(std::size_t{narrowable} * kPlaces + 1, 0);
    for (const auto& [from, to] : follows)
        if (from != kAlways)
            ++first[from + 1];
    for (std::size_t i = 1; i < first.size(); ++i)
        first[i] += first[i - 1];

    std::vector<std::uint32_t> work;
    const auto set = [&](std::uint32_t place) {
        const auto function = place / kPlaces, which = place % kPlaces;
        if (function >= narrowable)
            return;
        if (which < 10) {
            if (out.takes[function] & (1u << which))
                return;
            out.takes[function] |= static_cast<std::uint16_t>(1u << which);
        } else {
            if (out.gives[function] & (1u << (which - 10)))
                return;
            out.gives[function] |= static_cast<std::uint8_t>(1u << (which - 10));
        }
        work.push_back(place);
    };
    const auto settle = [&] {
        while (!work.empty()) {
            const auto from = work.back();
            work.pop_back();
            for (auto i = first[from]; i < first[from + 1]; ++i)
                set(follows[i].second);  // those that always hold sort last
        }
    };
    // A call through an address is answered by every result: one not passed through must be given.
    for (std::uint32_t f = 0; f < narrowable; ++f)
        for (std::uint32_t r = 0; r < declared.functions[f].signature.gives.size(); ++r)
            if (!(summaries[f].passed >> r & 1))
                set(given_at(f, r));
    for (const auto& [from, to] : follows)
        if (from == kAlways)
            set(to);
    settle();

    // Where the calls save less than the thunk that keeps the function callable costs, it keeps
    // what it has.
    const auto recursive = find_recursive(summaries, narrowable);
    std::vector<std::uint32_t> calls(narrowable, 0);
    for (const auto& summary : summaries)
        for (const auto& [callee, count] : summary.calls)
            calls[callee] += count;
    for (std::uint32_t f = 0; f < narrowable; ++f) {
        const auto& signature = declared.functions[f].signature;
        const auto takes = static_cast<std::uint32_t>(signature.takes.size()),
                   gives = static_cast<std::uint32_t>(signature.gives.size());
        const auto kept = static_cast<std::uint32_t>(std::popcount(out.takes[f]));
        const auto dropped =
            takes - kept + gives - static_cast<std::uint32_t>(std::popcount(out.gives[f]));
        if (dropped && !recursive[f] && calls[f] * 2 * dropped <= 12 + 2 * kept) {
            for (std::uint32_t i = 0; i < takes; ++i)
                set(taken_at(f, i));
            for (std::uint32_t r = 0; r < gives; ++r)
                set(given_at(f, r));
        }
    }
    settle();

    for (std::uint32_t f = 0; f < narrowable; ++f) {
        const auto& signature = declared.functions[f].signature;
        if (static_cast<std::size_t>(std::popcount(out.takes[f])) != signature.takes.size() ||
            static_cast<std::size_t>(std::popcount(out.gives[f])) != signature.gives.size())
            out.narrowed.push_back(f);
    }
    return out;
}

ir::Signature signature_of(const ir::Module& declared, const Narrowed& narrowed, std::uint32_t at) {
    const auto& before = declared.functions[at].signature;
    ir::Signature out;
    for (std::uint32_t i = 0; i < before.takes.size(); ++i)
        if (narrowed.takes[at] >> i & 1)
            out.takes.push_back(before.takes[i]);
    for (std::uint32_t r = 0; r < before.gives.size(); ++r)
        if (narrowed.gives[at] >> r & 1)
            out.gives.push_back(before.gives[r]);
    return out;
}

void apply(ir::Function& function, std::uint32_t at, const Narrowed& narrowed,
           std::uint32_t before) {
    const auto narrowable = static_cast<std::uint32_t>(narrowed.takes.size());
    const auto added = static_cast<std::uint32_t>(narrowed.narrowed.size());
    auto body = take_apart(function);
    std::vector<std::pair<Value, Value>> aliases;
    for (auto& part : body.parts) {
        std::vector<Node> code;
        code.reserve(part.code.size());
        for (auto& node : part.code) {
            // The frame's words are written before a call for the function called: not where it
            // does not read them.
            if (node.it.op == Op::call && node.it.callee < before) {
                const auto reads = narrowed.frame[node.it.callee];
                for (auto i = code.size(); i-- > 0;) {
                    const auto op = code[i].it.op;
                    if (op == Op::call || op == Op::call_indirect)
                        break;
                    if (op == Op::slot_set &&
                        ((code[i].it.immediate == kFramePointer && !(reads & 1)) ||
                         (code[i].it.immediate == kLink && !(reads & 2))))
                        code.erase(code.begin() + static_cast<std::ptrdiff_t>(i));
                }
            }
            if (node.it.op == Op::call && node.it.callee >= before)
                node.it.callee += added;  // an import, past the thunks
            if (node.it.op != Op::call || node.it.callee >= narrowable) {
                code.push_back(std::move(node));
                continue;
            }
            const auto g = node.it.callee;
            std::vector<Value> operands;
            for (std::uint32_t j = 0; j < node.operands.size(); ++j)
                if (narrowed.takes[g] >> j & 1)
                    operands.push_back(node.operands[j]);
            node.operands = std::move(operands);
            // A result no longer given is 0 where something that is itself unused still names it.
            std::vector<std::pair<Value, Type>> dropped;
            std::vector<Value> given;
            for (std::uint32_t r = 0; r < node.it.result_count; ++r) {
                const auto value = node.it.result + r;
                if (narrowed.gives[g] >> r & 1)
                    given.push_back(value);
                else
                    dropped.push_back({value, body.types[value]});
            }
            // The results that stay must follow one another: new values where they would not.
            if (!given.empty()) {
                const auto first = static_cast<Value>(body.types.size());
                for (const auto value : given)
                    body.types.push_back(body.types[value]);
                for (std::size_t i = 0; i < given.size(); ++i)
                    aliases.push_back({given[i], first + static_cast<Value>(i)});
                node.it.result = first;
            } else {
                node.it.result = ir::kNone;
            }
            node.it.result_count = static_cast<std::uint8_t>(given.size());
            code.push_back(std::move(node));
            for (const auto& [value, type] : dropped) {
                Node zero;
                zero.it = {.op = Op::constant, .type = type, .result_count = 1, .result = value};
                code.push_back(std::move(zero));
            }
        }
        part.code = std::move(code);
    }
    if (!aliases.empty())
        substitute(body, aliases);
    if (at < narrowable) {
        auto& signature = body.head.signature;
        const auto takes = narrowed.takes[at];
        const auto gives = narrowed.gives[at];
        const auto kept = [](auto& list, std::uint32_t mask) {
            std::size_t into = 0;
            for (std::size_t i = 0; i < list.size(); ++i)
                if (mask >> i & 1)
                    list[into++] = list[i];
            list.resize(into);
        };
        // The parameters no longer taken are 0, for what is unused and still names them.
        std::vector<Node> zeros;
        const auto& parameters = body.parts[0].parameters;
        for (std::size_t i = 0; i < parameters.size(); ++i)
            if (!(takes >> i & 1)) {
                Node zero;
                zero.it = {.op = Op::constant,
                           .type = body.types[parameters[i]],
                           .result_count = 1,
                           .result = parameters[i]};
                zeros.push_back(std::move(zero));
            }
        kept(signature.takes, takes), kept(signature.gives, gives),
            kept(body.parts[0].parameters, takes);
        body.parts[0].code.insert(body.parts[0].code.begin(),
                                  std::make_move_iterator(zeros.begin()),
                                  std::make_move_iterator(zeros.end()));
        for (auto& part : body.parts)
            if (part.exit.end == ir::End::give)
                kept(part.exit.results, gives);
    }
    function = put_together(body);
}

ir::Function through(const ir::Function& target, std::uint32_t at, const ir::Signature& uniform,
                     const Narrowed& narrowed) {
    ir::Builder build{"through." + target.name, uniform, target.address};
    std::vector<Value> arguments;
    for (std::uint32_t i = 0; i < uniform.takes.size(); ++i)
        if (narrowed.takes[at] >> i & 1)
            arguments.push_back(build.parameter(0, i));
    const auto first = build.call(at, target.signature, arguments);
    std::vector<Value> results;
    std::uint32_t given = 0;
    for (std::uint32_t r = 0; r < uniform.gives.size(); ++r)
        results.push_back(narrowed.gives[at] >> r & 1 ? first + given++ : build.parameter(0, r));
    build.give(results);
    return std::move(build).finish();
}

void narrow(ir::Module& program, std::uint32_t narrowable) {
    std::vector<Summary> summaries;
    summaries.reserve(program.functions.size());
    for (std::uint32_t f = 0; f < program.functions.size(); ++f)
        summaries.push_back(summarize(program.functions[f], f, narrowable));
    const auto narrowed = decide(summaries, program, narrowable);
    const auto before = static_cast<std::uint32_t>(program.functions.size());
    for (std::uint32_t f = 0; f < before; ++f)
        apply(program.functions[f], f, narrowed, before);
    std::vector<std::uint32_t> stands(before, ir::kNone);
    for (const auto f : narrowed.narrowed) {
        stands[f] = static_cast<std::uint32_t>(program.functions.size());
        program.functions.push_back(
            through(program.functions[f], f, program.signatures.front(), narrowed));
    }
    for (auto& [address, function] : program.callable)
        if (function < before && stands[function] != ir::kNone)
            function = stands[function];
}

}  // namespace okbc::pass
