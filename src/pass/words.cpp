// A vector word of a task written with what it holds already. A decoder that passes the vector
// registers to every call writes them before each, also those that hold what the call before left
// there; a word keeps its value until a call or a write, so that such a write says nothing. The
// frame's words are not looked at: a function reads those to hand them on, and its callers go by
// what it reads.
module okbc.pass;

import std;
import okbc.ir;
import :body;

namespace okbc::pass {

namespace {

// The words looked at: those that pass vectors.
constexpr std::uint32_t kWords = 8;
using Held = std::array<ir::Value, kWords>;  // kNone: not known

// Where a word is among them; `kWords` where it is none.
std::uint32_t place_of(std::int64_t word) {
    if (word >= ir::word::vectors && word < ir::word::vectors + kWords)
        return static_cast<std::uint32_t>(word - ir::word::vectors);
    return kWords;
}

void through(Held& held, const Node& node) {
    if (node.it.op == ir::Op::call || node.it.op == ir::Op::call_indirect ||
        node.it.op == ir::Op::leave_to || node.it.op == ir::Op::hear)
        held.fill(ir::kNone);
    if (node.it.op != ir::Op::slot_get && node.it.op != ir::Op::slot_set)
        return;
    const auto word = place_of(node.it.immediate);
    if (word >= kWords)
        return;
    held[word] = node.it.op == ir::Op::slot_get ? node.it.result : node.operands[0];
}

}  // namespace

void skip_held(ir::Function& function) {
    std::uint32_t written =
        0;  // the words written here, a bit each: the others have no write to take out
    for (const auto& each : function.instructions)
        if (each.op == ir::Op::slot_set && place_of(each.immediate) < kWords)
            written |= 1u << place_of(each.immediate);
    if (!written)
        return;
    auto body = take_apart(function);
    const auto order = reached(body);
    std::vector<std::vector<std::pair<ir::Block, std::uint32_t>>> into(
        body.parts.size());  // by which edge of which
    for (const auto b : order)
        for (std::uint32_t e = 0; e < body.parts[b].exit.edges.size(); ++e)
            into[body.parts[b].exit.edges[e].to].push_back({b, e});

    // What each block leaves in the words, from what every way into it brings: a value, or the
    // parameter every way gives that value. Ways not looked at yet say nothing; what is held only
    // gets less, so that this ends.
    std::vector<std::optional<Held>> entered(body.parts.size()), left(body.parts.size());
    const auto entry = [&](ir::Block b) {
        Held held;
        held.fill(ir::kNone);
        if (b == 0)
            return held;
        const auto& parameters = body.parts[b].parameters;
        for (std::uint32_t w = 0; w < kWords; ++w) {
            if (!(written >> w & 1))
                continue;
            std::vector<ir::Value> candidates;
            bool first = true;
            for (const auto& [from, e] : into[b]) {
                if (!left[from])
                    continue;
                const auto value = (*left[from])[w];
                const auto& arguments = body.parts[from].exit.edges[e].arguments;
                const auto brings = [&](ir::Value candidate) {
                    for (std::size_t i = 0; i < parameters.size(); ++i)
                        if (parameters[i] == candidate)
                            return arguments[i] == value;
                    return candidate == value;
                };
                if (value == ir::kNone) {
                    candidates.clear();
                } else if (first) {
                    candidates.push_back(value);
                    for (std::size_t i = 0; i < parameters.size(); ++i)
                        if (arguments[i] == value)
                            candidates.push_back(parameters[i]);
                    std::erase_if(candidates,
                                  [&](ir::Value candidate) { return !brings(candidate); });
                } else {
                    std::erase_if(candidates,
                                  [&](ir::Value candidate) { return !brings(candidate); });
                }
                first = false;
                if (candidates.empty())
                    break;
            }
            if (!candidates.empty())
                held[w] = candidates.back();
        }
        return held;
    };
    bool changed = true;
    for (int rounds = 0; changed && rounds < 16; ++rounds) {
        changed = false;
        for (const auto b : order) {
            auto held = entry(b);
            if (entered[b] && *entered[b] == held)
                continue;
            entered[b] = held, changed = true;
            for (const auto& node : body.parts[b].code)
                through(held, node);
            left[b] = held;
        }
    }
    if (changed)
        return;  // not settled: the function stays as it is
    bool dropped = false;
    for (const auto b : order) {
        auto held = *entered[b];
        std::erase_if(body.parts[b].code, [&](const Node& node) {
            const auto word = node.it.op == ir::Op::slot_set ? place_of(node.it.immediate) : kWords;
            const bool says_nothing =
                node.it.op == ir::Op::slot_set && word < kWords && held[word] == node.operands[0];
            through(held, node);
            dropped = dropped || says_nothing;
            return says_nothing;
        });
    }
    if (dropped)
        function = put_together(body);
}

}  // namespace okbc::pass
