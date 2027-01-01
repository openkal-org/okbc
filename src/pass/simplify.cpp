// The same with less: values worked out ahead, copies followed, parameters that only get one value
// taken out, blocks joined, and what nothing uses dropped.
module okbc.pass;

import std;
import okbc.ir;
import :body;

namespace okbc::pass {

namespace {

using ir::Op;
using ir::Type;
using ir::Value;
using ir::Word;

bool has_effect(Op op) {
    switch (op) {
        case Op::store:
        case Op::atomic_load:
        case Op::atomic_store:
        case Op::atomic_add:
        case Op::atomic_and:
        case Op::atomic_or:
        case Op::atomic_xor:
        case Op::atomic_swap:
        case Op::atomic_cas:
        case Op::fence:
        case Op::memory_copy:
        case Op::memory_fill:
        case Op::slot_set:
        case Op::call:
        case Op::call_indirect:
        case Op::set:
        case Op::protect:
        case Op::leave_to:
        case Op::hold:
        case Op::unwind:
        case Op::hear:
            return true;
        default:
            return false;
    }
}

bool commutes(Op op) {
    switch (op) {
        case Op::add:
        case Op::mul:
        case Op::mul_high_s:
        case Op::mul_high_u:
        case Op::bit_and:
        case Op::bit_or:
        case Op::bit_xor:
        case Op::eq:
        case Op::ne:
        case Op::carry_add:
        case Op::overflow_add:
            return true;
        default:
            return false;
    }
}

// What each block parameter gets along the edges that reach it: the lists of all of them in one
// array.
class Incoming {
public:
    Incoming(const Body& body, const std::vector<ir::Block>& order)
        : first_(body.types.size() + 1, 0) {
        const auto each = [&](auto act) {
            for (const auto b : order)
                for (const auto& edge : body.parts[b].exit.edges) {
                    const auto& to = body.parts[edge.to];
                    for (std::size_t i = 0; i < to.parameters.size(); ++i)
                        act(to.parameters[i], edge.arguments[i]);
                }
        };
        each([&](Value parameter, Value) { ++first_[parameter + 1]; });
        for (std::size_t i = 1; i < first_.size(); ++i)
            first_[i] += first_[i - 1];
        values_.resize(first_.back());
        std::vector<std::uint32_t> at(first_.begin(), first_.end() - 1);
        each([&](Value parameter, Value argument) { values_[at[parameter]++] = argument; });
    }
    std::span<const Value> of(Value parameter) const {
        return {values_.data() + first_[parameter], first_[parameter + 1] - first_[parameter]};
    }
private:
    std::vector<std::uint32_t> first_;
    std::vector<Value> values_;
};

class Simplifier {
public:
    explicit Simplifier(Body& body) : body_{body} {}

    bool round() {
        changed_ = false;
        fold();
        parameters();
        join();
        drop();
        return changed_;
    }
    // Only what takes no values apart: parameters that get one value, and what nothing uses.
    void tidy() {
        parameters();
        drop();
    }
private:
    Value resolve(Value value) {
        while (value < replaced_.size() && replaced_[value] != ir::kNone)
            value = replaced_[value];
        return value;
    }
    void replace(Value from, Value to) {
        if (replaced_.size() < body_.types.size())
            replaced_.resize(body_.types.size(), ir::kNone);
        replaced_[from] = to;
        changed_ = true;
    }
    void apply(Part& part) {
        for (auto& node : part.code)
            for (auto& operand : node.operands)
                operand = resolve(operand);
        if (part.exit.on != ir::kNone)
            part.exit.on = resolve(part.exit.on);
        for (auto& value : part.exit.results)
            value = resolve(value);
        for (auto& edge : part.exit.edges)
            for (auto& value : edge.arguments)
                value = resolve(value);
    }

    // ── working values out ahead ──

    const Word* constant_of(Value value) const {
        return value < known_.size() && known_[value] ? &*known_[value] : nullptr;
    }
    bool is(Value value, std::uint64_t bits) const {
        const auto* found = constant_of(value);
        return found && found->low == bits && found->high == 0;
    }
    bool all_ones(Value value) const {
        const auto* found = constant_of(value);
        if (!found)
            return false;
        const auto type = body_.types[value];
        if (type == Type::v128)
            return found->low == ~0ull && found->high == ~0ull;
        return found->low == (ir::width_of(type) == 64 ? ~0ull : 0xffff'ffffull);
    }
    const Node* made_by(Value value) const {
        return value < made_.size() ? made_[value] : nullptr;
    }

    // Turns `node` into the constant `word`.
    void becomes_constant(Node& node, Word word) {
        node.operands.clear();
        if (node.it.type == Type::v128) {
            std::array<std::uint8_t, 16> bytes{};
            std::memcpy(bytes.data(), &word.low, 8), std::memcpy(bytes.data() + 8, &word.high, 8);
            body_.head.wide.push_back(bytes);
            node.it.op = Op::vector;
            node.it.immediate = static_cast<std::int64_t>(body_.head.wide.size() - 1);
        } else {
            node.it.op = Op::constant;
            node.it.immediate = static_cast<std::int64_t>(
                ir::width_of(node.it.type) == 32 ? static_cast<std::int32_t>(word.low) : word.low);
        }
        node.it.extra = 0;
        changed_ = true;
    }

    // What `node` is the same as, or nothing.
    std::optional<Value> identity(Node& node) {
        const auto& ops = node.operands;
        switch (node.it.op) {
            case Op::add:
                if (is(ops[1], 0))
                    return ops[0];
                if (is(ops[0], 0))
                    return ops[1];
                break;
            case Op::sub:
            case Op::shl:
            case Op::shr_s:
            case Op::shr_u:
            case Op::rotr:
                if (is(ops[1], 0))
                    return ops[0];
                break;
            case Op::bit_or:
                if (is(ops[1], 0) || ops[0] == ops[1])
                    return ops[0];
                if (is(ops[0], 0))
                    return ops[1];
                break;
            case Op::bit_xor:
                if (is(ops[1], 0))
                    return ops[0];
                if (is(ops[0], 0))
                    return ops[1];
                break;
            case Op::bit_and:
                if (all_ones(ops[1]) || ops[0] == ops[1])
                    return ops[0];
                if (all_ones(ops[0]))
                    return ops[1];
                break;
            case Op::mul:
                if (is(ops[1], 1))
                    return ops[0];
                if (is(ops[0], 1))
                    return ops[1];
                break;
            case Op::select:
                if (ops[1] == ops[2])
                    return ops[1];
                if (const auto* on = constant_of(ops[0]))
                    return on->low ? ops[1] : ops[2];
                break;
            case Op::trunc:
                if (const auto* from = made_by(ops[0]);
                    from && (from->it.op == Op::extend_u || from->it.op == Op::extend_s) &&
                    from->it.immediate == 32 && body_.types[from->operands[0]] == Type::i32)
                    return from->operands[0];
                break;
            case Op::extend_u:
                {
                    const auto* from = made_by(ops[0]);
                    if (!from)
                        break;
                    // Widening what was narrowed back to where it came from, when nothing above was
                    // set anyway.
                    if (node.it.type == body_.types[ops[0]] && from->it.op == Op::extend_u &&
                        from->it.immediate <= node.it.immediate)
                        return ops[0];
                    break;
                }
            case Op::ne:
                if (is(ops[1], 0)) {
                    const auto* from = made_by(ops[0]);
                    if (from && is_comparison(from->it.op))
                        return ops[0];
                }
                break;
            case Op::clz:
                if (const auto* from = made_by(ops[0]); from && from->it.op == Op::bit_reverse) {
                    node.it.op = Op::ctz;
                    node.operands = {from->operands[0]};
                    changed_ = true;
                }
                break;
            case Op::vector_and:
                if (all_ones(ops[1]))
                    return ops[0];
                if (all_ones(ops[0]))
                    return ops[1];
                if (const auto* mask = constant_of(ops[1])) {
                    if (zero_above(ops[0]) <= bytes_of_mask(*mask) && is_low_mask(*mask))
                        return ops[0];
                }
                break;
            case Op::vector_or:
            case Op::vector_xor:
                if (is(ops[1], 0))
                    return ops[0];
                if (is(ops[0], 0))
                    return ops[1];
                break;
            default:
                break;
        }
        return std::nullopt;
    }

    static bool is_comparison(Op op) {
        switch (op) {
            case Op::eq:
            case Op::ne:
            case Op::lt_s:
            case Op::lt_u:
            case Op::le_s:
            case Op::le_u:
            case Op::carry_add:
            case Op::overflow_add:
            case Op::overflow_sub:
            case Op::f_eq:
            case Op::f_lt:
            case Op::f_le:
                return true;
            default:
                return false;
        }
    }
    // Whether the mask is all ones in its lowest bytes and 0 above, and how many of those there
    // are.
    static bool is_low_mask(const Word& word) {
        const int count = bytes_of_mask(word);
        std::array<std::uint8_t, 16> bytes{};
        std::memcpy(bytes.data(), &word.low, 8), std::memcpy(bytes.data() + 8, &word.high, 8);
        for (int i = 0; i < 16; ++i)
            if (bytes[static_cast<std::size_t>(i)] != (i < count ? 0xff : 0))
                return false;
        return true;
    }
    static int bytes_of_mask(const Word& word) {
        if (word.high)
            return 8 + (64 - std::countl_zero(word.high) + 7) / 8;
        return (64 - std::countl_zero(word.low) + 7) / 8;
    }
    // The count of bytes from which a vector value is known to be 0.
    int zero_above(Value value, int depth = 0) const {
        const auto* from = made_by(value);
        if (!from || depth > 3)
            return 16;
        switch (from->it.op) {
            case Op::load:
                return from->it.extra;
            case Op::vector:
                {
                    const auto* word = constant_of(value);
                    return word ? bytes_of_mask(*word) : 16;
                }
            case Op::vector_and:
                return std::min(zero_above(from->operands[0], depth + 1),
                                zero_above(from->operands[1], depth + 1));
            case Op::vector_or:
            case Op::vector_xor:
                return std::max(zero_above(from->operands[0], depth + 1),
                                zero_above(from->operands[1], depth + 1));
            default:
                return 16;
        }
    }

    bool rewrite(Node& node) {
        auto& ops = node.operands;
        // A constant goes second, so that the rest looks in one place.
        if (ops.size() == 2 && commutes(node.it.op) && constant_of(ops[0]) && !constant_of(ops[1]))
            std::swap(ops[0], ops[1]);
        // (x + c) + d is x + (c + d), and x - c is x + (-c): the offsets of loads and stores come
        // together.
        if ((node.it.op == Op::add || node.it.op == Op::sub) && constant_of(ops[1])) {
            const auto width = ir::width_of(node.it.type);
            std::uint64_t by = constant_of(ops[1])->low;
            if (node.it.op == Op::sub)
                by = 0 - by;
            Value from = ops[0];
            if (const auto* inner = made_by(from); inner && inner->it.op == Op::place) {
                node.it.op = Op::place;
                node.it.immediate =
                    static_cast<std::int64_t>(static_cast<std::uint64_t>(inner->it.immediate) + by);
                node.operands.clear();
                changed_ = true;
                return true;
            }
            if (const auto* inner = made_by(from);
                inner && inner->it.op == Op::add && constant_of(inner->operands[1])) {
                from = inner->operands[0];
                by += constant_of(inner->operands[1])->low;
                if (width == 32)
                    by &= 0xffff'ffff;
                auto made = body_.make(Op::constant, node.it.type, {},
                                       static_cast<std::int64_t>(
                                           width == 32 ? static_cast<std::int32_t>(by) : by),
                                       0, node.it.address);
                pending_.push_back(made);
                node.it.op = Op::add;
                node.operands = {from, made.it.result};
                changed_ = true;
                return true;
            }
            if (node.it.op == Op::sub) {
                if (width == 32)
                    by &= 0xffff'ffff;
                auto made = body_.make(Op::constant, node.it.type, {},
                                       static_cast<std::int64_t>(
                                           width == 32 ? static_cast<std::int32_t>(by) : by),
                                       0, node.it.address);
                pending_.push_back(made);
                node.it.op = Op::add;
                node.operands = {from, made.it.result};
                changed_ = true;
                return true;
            }
        }
        // A comparison asked the other way round: eq(cmp, 0) is the opposite comparison.
        if (node.it.op == Op::eq && is(ops[1], 0) && body_.types[ops[0]] == Type::i32) {
            if (const auto* inner = made_by(ops[0]); inner && is_comparison(inner->it.op)) {
                std::optional<Op> opposite;
                bool swapped = false;
                switch (inner->it.op) {
                    case Op::eq:
                        opposite = Op::ne;
                        break;
                    case Op::ne:
                        opposite = Op::eq;
                        break;
                    case Op::lt_s:
                        opposite = Op::le_s, swapped = true;
                        break;
                    case Op::lt_u:
                        opposite = Op::le_u, swapped = true;
                        break;
                    case Op::le_s:
                        opposite = Op::lt_s, swapped = true;
                        break;
                    case Op::le_u:
                        opposite = Op::lt_u, swapped = true;
                        break;
                    default:
                        break;
                }
                if (opposite) {
                    const auto a = inner->operands[0], b = inner->operands[1];
                    node.it.op = *opposite;
                    node.operands = swapped ? std::vector{b, a} : std::vector{a, b};
                    changed_ = true;
                    return true;
                }
            }
        }
        // An address plus a constant is the offset of the access.
        if (node.it.op == Op::load || node.it.op == Op::load_s || node.it.op == Op::store) {
            if (const auto* inner = made_by(ops[0]);
                inner && inner->it.op == Op::add && constant_of(inner->operands[1])) {
                // Either may be any number: they are added round the end, as an address is.
                const auto offset =
                    static_cast<std::int64_t>(static_cast<std::uint64_t>(node.it.immediate) +
                                              constant_of(inner->operands[1])->low);
                if (offset >= 0 && offset < 65536) {
                    ops[0] = inner->operands[0];
                    node.it.immediate = offset;
                    changed_ = true;
                }
            }
        }
        return false;
    }

    void fold() {
        known_.assign(body_.types.size(), std::nullopt);
        made_.assign(body_.types.size(), nullptr);
        for (const auto b : reached(body_)) {
            auto& part = body_.parts[b];
            std::vector<Node> code;
            // Each operation adds at most one constant before it: the nodes pointed at do not move.
            code.reserve(2 * part.code.size());
            // Constants worked out on the way stand before what uses them.
            for (auto& node : part.code) {
                for (auto& operand : node.operands)
                    operand = resolve(operand);
                if (ir::is_pure(node.it.op) && node.it.result_count == 1 &&
                    node.it.op != Op::constant && node.it.op != Op::vector) {
                    std::array<Word, 3> words;
                    std::array<Type, 3> types{};
                    const auto count = node.operands.size();
                    bool all = count > 0 && count <= words.size();
                    for (std::size_t i = 0; all && i < count; ++i) {
                        const auto* found = constant_of(node.operands[i]);
                        if (found)
                            words[i] = *found, types[i] = body_.types[node.operands[i]];
                        else
                            all = false;
                    }
                    if (all)
                        if (const auto made =
                                ir::evaluate(body_.head, node.it, std::span(words).first(count),
                                             std::span(types).first(count)))
                            becomes_constant(node, *made);
                }
                pending_.clear();
                if (ir::is_pure(node.it.op) && node.it.op != Op::constant &&
                    node.it.op != Op::vector) {
                    if (const auto same = identity(node)) {
                        replace(node.it.result, *same);
                        continue;
                    }
                }
                // What holds nothing is not stored: the place keeps what it has, which nothing may
                // rely on.
                if (node.it.op == Op::store) {
                    if (const auto* from = made_by(node.operands[1]);
                        from && from->it.op == Op::constant && from->it.extra == 1) {
                        changed_ = true;
                        continue;
                    }
                }
                rewrite(node);
                for (auto& made : pending_) {
                    note(made);
                    code.push_back(std::move(made));
                    remember(code.back());
                }
                if (ir::is_pure(node.it.op) && node.it.result_count == 1)
                    note(node);
                code.push_back(std::move(node));
                if (code.back().it.result_count == 1)
                    remember(code.back());
            }
            part.code = std::move(code);
            // The pointers into the code moved; point at them again.
            for (auto& node : part.code)
                if (node.it.result_count == 1)
                    remember(node);
            apply(part);
            // A branch or a choice on a constant goes one way.
            auto& exit = part.exit;
            if ((exit.end == ir::End::branch || exit.end == ir::End::choose) &&
                constant_of(exit.on)) {
                const auto on = constant_of(exit.on)->low;
                const auto which =
                    exit.end == ir::End::branch
                        ? (on ? 0u : 1u)
                        : static_cast<unsigned>(std::min<std::uint64_t>(on, exit.edges.size() - 1));
                exit.edges = {exit.edges[which]};
                exit.end = ir::End::jump, exit.on = ir::kNone;
                changed_ = true;
            } else if ((exit.end == ir::End::branch || exit.end == ir::End::choose) &&
                       std::ranges::all_of(exit.edges, [&](const Edge& edge) {
                           return edge.to == exit.edges[0].to &&
                                  edge.arguments == exit.edges[0].arguments;
                       })) {
                exit.edges.resize(1);
                exit.end = ir::End::jump, exit.on = ir::kNone;
                changed_ = true;
            }
        }
    }
    void note(const Node& node) {
        if (node.it.result >= known_.size())
            known_.resize(node.it.result + 1), made_.resize(node.it.result + 1);
        if (node.it.op == Op::constant) {
            const auto width = ir::width_of(node.it.type);
            auto bits = static_cast<std::uint64_t>(node.it.immediate);
            if (width == 32)
                bits &= 0xffff'ffff;
            known_[node.it.result] = Word{bits};
        } else if (node.it.op == Op::vector) {
            Word word;
            const auto& bytes = body_.head.wide[static_cast<std::size_t>(node.it.immediate)];
            std::memcpy(&word.low, bytes.data(), 8), std::memcpy(&word.high, bytes.data() + 8, 8);
            known_[node.it.result] = word;
        }
    }
    void remember(const Node& node) {
        if (node.it.result >= made_.size())
            made_.resize(node.it.result + 1), known_.resize(node.it.result + 1);
        made_[node.it.result] = &node;
    }

    // ── parameters that only ever get one value ──

    void parameters() {
        const auto order = reached(body_);
        std::vector<bool> parameter(body_.types.size(), false);
        std::unordered_map<Value, std::pair<ir::Instruction, ir::Block>> constants;
        std::unordered_set<Value> held;  // what a record gives back
        std::unordered_map<Value, ir::Block> block_of;
        for (const auto b : order) {
            apply(body_.parts[b]);
            for (const auto value : body_.parts[b].parameters)
                if (b != 0)
                    parameter[value] = true, block_of[value] = b;
            for (const auto& node : body_.parts[b].code)
                if (node.it.op == Op::constant || node.it.op == Op::vector ||
                    node.it.op == Op::place)
                    constants[node.it.result] = {node.it, b};
                else if (node.it.op == Op::held)
                    held.insert(node.it.result);
        }
        // Two constants of the same bits are one value, wherever each is written.
        const auto same = [&](Value one, Value other) {
            if (one == other)
                return true;
            const auto a = constants.find(one), b = constants.find(other);
            if (a == constants.end() || b == constants.end())
                return false;
            const auto &x = a->second.first, &y = b->second.first;
            return x.op == y.op && x.type == y.type && x.immediate == y.immediate &&
                   x.extra == y.extra;
        };
        std::vector<std::pair<Value, ir::Instruction>> anew;  // parameters that get one constant
        const Incoming incoming{body_, order};
        std::vector<std::uint32_t> group_of(body_.types.size(), ir::kNone);
        std::vector<Value> group;
        std::uint32_t groups = 0;
        // Tarjan over "parameter takes parameter": a group that together takes one value from
        // outside is that value (M. Braun et al., "Simple and Efficient Construction of Static
        // Single Assignment Form", 2013, §3.2).
        std::vector<std::uint32_t> index(body_.types.size(), ir::kNone), low(body_.types.size(), 0);
        std::vector<bool> on(body_.types.size(), false);
        std::vector<Value> stack;
        std::uint32_t clock = 0;
        for (Value root = 0; root < body_.types.size(); ++root) {
            if (!parameter[root] || index[root] != ir::kNone)
                continue;
            std::vector<std::pair<Value, std::size_t>> way{{root, 0}};
            index[root] = low[root] = clock++;
            stack.push_back(root), on[root] = true;
            while (!way.empty()) {
                const auto at = way.back().first;
                const auto next = way.back().second++;
                if (next < incoming.of(at).size()) {
                    const auto to = resolve(incoming.of(at)[next]);
                    if (!parameter[to])
                        continue;
                    if (index[to] == ir::kNone) {
                        index[to] = low[to] = clock++;
                        stack.push_back(to), on[to] = true;
                        way.push_back({to, 0});
                    } else if (on[to]) {
                        low[at] = std::min(low[at], index[to]);
                    }
                    continue;
                }
                way.pop_back();
                if (!way.empty())
                    low[way.back().first] = std::min(low[way.back().first], low[at]);
                if (low[at] != index[at])
                    continue;
                group.clear();
                for (;;) {
                    const auto top = stack.back();
                    stack.pop_back(), on[top] = false;
                    group.push_back(top);
                    group_of[top] = groups;
                    if (top == at)
                        break;
                }
                std::optional<Value> only;
                bool several = false, anew_too = false;
                for (const auto member : group)
                    for (const auto argument : incoming.of(member)) {
                        const auto value = resolve(argument);
                        if (group_of[value] == groups)
                            continue;
                        // What a record gives back is what the activation held there, which the
                        // other ways bring: it says nothing of its own.
                        if (held.contains(value)) {
                            anew_too = true;
                            continue;
                        }
                        if (only && !same(*only, value))
                            several = true;
                        only = value;
                    }
                ++groups;
                if (!only || several)
                    continue;
                if (const auto constant = constants.find(*only); constant != constants.end()) {
                    for (const auto member : group)
                        anew.push_back({member, constant->second.first});
                } else if (!anew_too) {  // where made anew, it is not there
                    for (const auto member : group)
                        replace(member, *only);
                }
            }
        }
        // A constant is written again where the parameter was taken: that it was given on every way
        // does not say that where it was written is on every way here.
        for (const auto& [member, like] : anew) {
            auto made =
                body_.make(like.op, like.type, {}, like.immediate, like.extra, like.address);
            replace(member, made.it.result);
            auto& code = body_.parts[block_of.at(member)].code;
            code.insert(code.begin(), std::move(made));
        }
        remove_replaced_parameters();
    }
    void remove_replaced_parameters() {
        const auto order = reached(body_);
        std::vector<std::vector<bool>> keep(body_.parts.size());
        for (const auto b : order) {
            for (const auto value : body_.parts[b].parameters)
                keep[b].push_back(resolve(value) == value);
        }
        for (const auto b : order)
            for (auto& edge : body_.parts[b].exit.edges) {
                std::vector<Value> arguments;
                for (std::size_t i = 0; i < edge.arguments.size(); ++i)
                    if (keep[edge.to][i])
                        arguments.push_back(edge.arguments[i]);
                edge.arguments = std::move(arguments);
            }
        for (const auto b : order) {
            std::vector<Value> parameters;
            for (std::size_t i = 0; i < body_.parts[b].parameters.size(); ++i)
                if (keep[b][i])
                    parameters.push_back(body_.parts[b].parameters[i]);
            body_.parts[b].parameters = std::move(parameters);
            apply(body_.parts[b]);
        }
    }

    // ── blocks that only follow one another, and blocks that only send on ──

    void join() {
        auto order = reached(body_);
        std::vector<std::uint32_t> arriving(body_.parts.size(), 0);
        for (const auto b : order)
            for (const auto& edge : body_.parts[b].exit.edges)
                ++arriving[edge.to];
        // A block with nothing in it but a jump: what goes to it goes where it jumps.
        std::vector<ir::Block> forward(body_.parts.size(), ir::kNone);
        for (const auto b : order) {
            const auto& part = body_.parts[b];
            if (b != 0 && part.parameters.empty() && part.code.empty() &&
                part.exit.end == ir::End::jump && part.exit.edges[0].to != b)
                forward[b] = part.exit.edges[0].to;
        }
        for (const auto b : order)
            for (auto& edge : body_.parts[b].exit.edges) {
                std::uint32_t steps = 0;
                while (forward[edge.to] != ir::kNone && steps++ < 16) {
                    const auto via = edge.to;
                    const auto& next = body_.parts[via].exit.edges[0];
                    edge.arguments = next.arguments;
                    edge.to = next.to;
                    changed_ = true;
                }
            }
        order = reached(body_);
        std::ranges::fill(arriving, 0u);
        for (const auto b : order)
            for (const auto& edge : body_.parts[b].exit.edges)
                ++arriving[edge.to];
        std::vector<bool> gone(body_.parts.size(), false);
        for (const auto b : order) {
            if (gone[b])
                continue;
            auto& part = body_.parts[b];
            while (part.exit.end == ir::End::jump) {
                const auto to = part.exit.edges[0].to;
                if (to == 0 || to == b || arriving[to] != 1)
                    break;
                auto& next = body_.parts[to];
                for (std::size_t i = 0; i < next.parameters.size(); ++i)
                    replace(next.parameters[i], resolve(part.exit.edges[0].arguments[i]));
                next.parameters.clear();
                std::ranges::move(next.code, std::back_inserter(part.code));
                next.code.clear();
                part.exit = std::move(next.exit);
                next.exit = {};
                gone[to] = true;
                changed_ = true;
            }
        }
        for (const auto b : reached(body_))
            apply(body_.parts[b]);
    }

    // ── what nothing uses ──

    void drop() {
        const auto order = reached(body_);
        std::vector<bool> used(body_.types.size(), false);
        std::vector<Node*> producer(body_.types.size(), nullptr);
        const Incoming incoming{body_, order};
        std::vector<Value> work;
        const auto use = [&](Value value) {
            if (!used[value])
                used[value] = true, work.push_back(value);
        };
        for (const auto b : order) {
            auto& part = body_.parts[b];
            for (auto& node : part.code) {
                for (std::uint32_t i = 0; i < node.it.result_count; ++i)
                    producer[node.it.result + i] = &node;
                if (has_effect(node.it.op))
                    for (const auto value : node.operands)
                        use(value);
            }
        }
        for (const auto b : order) {
            const auto& exit = body_.parts[b].exit;
            if (exit.on != ir::kNone)
                use(exit.on);
            for (const auto value : exit.results)
                use(value);
            if (b == 0)
                for (const auto value : body_.parts[0].parameters)
                    use(value);
        }
        while (!work.empty()) {
            const auto value = work.back();
            work.pop_back();
            for (const auto argument : incoming.of(value))
                use(argument);
            if (const auto* node = producer[value]; node && !has_effect(node->it.op))
                for (const auto operand : node->operands)
                    use(operand);
        }
        // First which parameters of each block go, then the arguments to them along every edge.
        std::vector<std::vector<bool>> keep(body_.parts.size());
        for (const auto b : order) {
            if (b == 0)
                continue;
            const auto& parameters = body_.parts[b].parameters;
            if (std::ranges::all_of(parameters, [&](Value value) { return used[value]; }))
                continue;
            for (const auto value : parameters)
                keep[b].push_back(used[value]);
        }
        const auto kept = [](const std::vector<Value>& all, const std::vector<bool>& which) {
            std::vector<Value> out;
            for (std::size_t i = 0; i < all.size(); ++i)
                if (which[i])
                    out.push_back(all[i]);
            return out;
        };
        for (const auto b : order) {
            for (auto& edge : body_.parts[b].exit.edges)
                if (!keep[edge.to].empty())
                    edge.arguments = kept(edge.arguments, keep[edge.to]);
        }
        for (const auto b : order)
            if (!keep[b].empty())
                body_.parts[b].parameters = kept(body_.parts[b].parameters, keep[b]),
                changed_ = true;
        for (const auto b : order) {
            auto& code = body_.parts[b].code;
            const auto before = code.size();
            std::erase_if(code, [&](const Node& node) {
                if (has_effect(node.it.op))
                    return false;
                for (std::uint32_t i = 0; i < node.it.result_count; ++i)
                    if (used[node.it.result + i])
                        return false;
                return true;
            });
            if (code.size() != before)
                changed_ = true;
        }
    }

    Body& body_;
    bool changed_{false};
    std::vector<Value> replaced_;
    std::vector<std::optional<Word>> known_;
    std::vector<const Node*> made_;
    std::vector<Node> pending_;
};

// What an operation works out: itself, its type and size, its constant, and what it works on.
struct Key {
    std::uint32_t kind{0};
    std::int64_t immediate{0};
    std::array<Value, 3> operands{};
    bool operator==(const Key&) const = default;
};
struct KeyHash {
    std::size_t operator()(const Key& key) const {
        std::uint64_t mixed =
            key.kind * 0x9E3779B97F4A7C15ull ^ static_cast<std::uint64_t>(key.immediate);
        for (const auto value : key.operands)
            mixed = (mixed ^ value) * 0x9E3779B97F4A7C15ull;
        return static_cast<std::size_t>(mixed ^ mixed >> 29);
    }
};

// Values that are worked out twice where one dominates the other are worked out once (a value
// numbering along the tree of dominators). Constants are left where they are: a back end writes
// them where they are used.
void number_values(Body& body) {
    const auto order = reached(body);
    std::vector<std::uint32_t> rank(body.parts.size(), ir::kNone);
    for (std::uint32_t i = 0; i < order.size(); ++i)
        rank[order[i]] = i;
    std::vector<std::vector<ir::Block>> before(body.parts.size());
    for (const auto b : order)
        for (const auto& edge : body.parts[b].exit.edges)
            before[edge.to].push_back(b);
    std::vector<ir::Block> over(body.parts.size(), ir::kNone);
    over[0] = 0;
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto at : order | std::views::drop(1)) {
            ir::Block found = ir::kNone;
            for (auto from : before[at]) {
                if (over[from] == ir::kNone)
                    continue;
                if (found == ir::kNone) {
                    found = from;
                    continue;
                }
                while (from != found) {
                    while (rank[from] > rank[found])
                        from = over[from];
                    while (rank[found] > rank[from])
                        found = over[found];
                }
            }
            if (over[at] != found)
                over[at] = found, changed = true;
        }
    }
    std::vector<std::vector<ir::Block>> children(body.parts.size());
    for (const auto b : order | std::views::drop(1))
        children[over[b]].push_back(b);

    std::unordered_map<Key, Value, KeyHash> table;
    std::map<std::array<std::uint8_t, 16>, std::uint32_t>
        shuffles;  // a number for each shuffle's bytes
    std::vector<Value> replaced(body.types.size(), ir::kNone);
    const auto resolve = [&](Value value) {
        while (replaced[value] != ir::kNone)
            value = replaced[value];
        return value;
    };
    std::vector<Key> added;  // of the blocks on the way, the latest last
    struct Step {
        ir::Block at;
        std::size_t next{0};
        std::size_t mark{0};  // where its keys begin in `added`
    };
    std::vector<Step> way;
    const auto enter = [&](ir::Block at) {
        const Step step{at, 0, added.size()};
        std::vector<Node> code;
        for (auto& node : body.parts[at].code) {
            for (auto& operand : node.operands)
                operand = resolve(operand);
            const bool can = ir::is_pure(node.it.op) && node.it.result_count == 1 &&
                             node.it.op != Op::constant && node.it.op != Op::vector &&
                             node.it.op != Op::place && node.operands.size() <= 3;
            if (!can) {
                code.push_back(std::move(node));
                continue;
            }
            Key key{static_cast<std::uint32_t>(node.it.op) |
                        static_cast<std::uint32_t>(node.it.type) << 8 |
                        static_cast<std::uint32_t>(node.it.extra) << 16,
                    node.it.immediate,
                    {ir::kNone, ir::kNone, ir::kNone}};
            std::ranges::copy(node.operands, key.operands.begin());
            if (commutes(node.it.op) && node.operands.size() == 2 &&
                key.operands[0] > key.operands[1])
                std::swap(key.operands[0], key.operands[1]);
            if (node.it.op == Op::shuffle)
                key.immediate =
                    shuffles
                        .try_emplace(body.head.wide[static_cast<std::size_t>(node.it.immediate)],
                                     static_cast<std::uint32_t>(shuffles.size()))
                        .first->second;
            const auto [found, made] = table.try_emplace(key, node.it.result);
            if (made) {
                added.push_back(key);
                code.push_back(std::move(node));
            } else {
                replaced[node.it.result] = found->second;
            }
        }
        body.parts[at].code = std::move(code);
        way.push_back(step);
    };
    enter(0);
    while (!way.empty()) {
        auto& step = way.back();
        if (step.next < children[step.at].size()) {
            enter(children[step.at][step.next++]);
            continue;
        }
        while (added.size() > step.mark)
            table.erase(added.back()), added.pop_back();
        way.pop_back();
    }
    for (const auto b : order) {
        auto& part = body.parts[b];
        for (auto& node : part.code)
            for (auto& operand : node.operands)
                operand = resolve(operand);
        if (part.exit.on != ir::kNone)
            part.exit.on = resolve(part.exit.on);
        for (auto& value : part.exit.results)
            value = resolve(value);
        for (auto& edge : part.exit.edges)
            for (auto& value : edge.arguments)
                value = resolve(value);
    }
}

}  // namespace

void simplify(ir::Function& function, const ir::Module&) {
    auto body = take_apart(function);
    for (int round = 0; round < 4; ++round) {
        Simplifier simplifier{body};
        const bool changed = simplifier.round();
        number_values(body);
        if (!changed)
            break;
    }
    function = put_together(body);
}

void tidy(ir::Function& function) {
    auto body = take_apart(function);
    Simplifier{body}.tidy();
    function = put_together(body);
}

namespace {

std::expected<void, ir::Problem> checked(const ir::Function& function, const ir::Module& program,
                                         std::string_view after) {
    if (const auto wrong = ir::verify(program, function); !wrong.empty()) {
        auto problem = wrong.front();
        problem.what = std::format("after {}: {}", after, problem.what);
        return std::unexpected(problem);
    }
    return {};
}

}  // namespace

std::expected<void, ir::Problem> prepare(ir::Function& function, const ir::Module& program,
                                         bool narrowing) {
    if (auto ok = checked(function, program, "decoding"); !ok)
        return ok;
    if (!function.locals.empty()) {
        reduce(function);
        if (auto ok = checked(function, program, "reducing"); !ok)
            return ok;
        values(function);
        if (auto ok = checked(function, program, "making values"); !ok)
            return ok;
    }
    skip_held(function);
    if (auto ok = checked(function, program, "keeping the words"); !ok)
        return ok;
    // Where signatures are narrowed afterwards, only the dead weight goes first, and the rest is
    // done once, after.
    if (narrowing) {
        tidy(function);
    } else {
        simplify(function, program);
        bound_ways(function);
    }
    if (settle_loops(function))
        tidy(function);  // the stack pointer may have gone round for that alone
    return checked(function, program, "simplifying");
}

std::expected<void, ir::Problem> finish(ir::Function& function, const ir::Module& program) {
    if (auto ok = checked(function, program, "narrowing"); !ok)
        return ok;
    simplify(function, program);
    bound_ways(function);  // last: what simplifies would join the blocks between again
    return checked(function, program, "simplifying");
}

std::expected<void, ir::Problem> optimise(ir::Module& program, std::uint32_t narrowable) {
    for (auto& function : program.functions)
        if (auto ok = prepare(function, program, narrowable > 0); !ok)
            return ok;
    if (narrowable) {
        narrow(program, narrowable);
        for (auto& function : program.functions)
            if (auto ok = finish(function, program); !ok)
                return ok;
    }
    return {};
}

}  // namespace okbc::pass
