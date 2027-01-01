// Which loops ask whether the program is asked for something.
module okbc.pass;

import std;
import okbc.ir;
import :body;

namespace okbc::pass {

namespace {

// Whether the loop of these blocks may go on until it is told: it looks at one place of the memory
// at every turn, by a load whose address stays the same, or nothing changes in it at all.
bool waits(const Body& body, std::span<const ir::Block> order, const std::vector<bool>& within) {
    std::vector<bool> varies(body.types.size(), false);
    bool changes = false;
    for (const auto b : order) {
        if (!within[b])
            continue;
        for (const auto parameter : body.parts[b].parameters)
            varies[parameter] = changes = true;
        for (const auto& node : body.parts[b].code) {
            const bool is_load = node.it.op == ir::Op::load || node.it.op == ir::Op::load_s ||
                                 node.it.op == ir::Op::atomic_load;
            if (is_load && !varies[node.operands[0]])
                return true;
            const bool varying =
                !ir::is_pure(node.it.op) ||
                std::ranges::any_of(node.operands, [&](ir::Value each) { return varies[each]; });
            for (std::uint32_t i = 0; i < node.it.result_count; ++i)
                varies[node.it.result + i] = varying;
        }
    }
    return !changes;
}

}  // namespace

bool settle_loops(ir::Function& function) {
    if (!std::ranges::contains(function.instructions, ir::Op::hear, &ir::Instruction::op))
        return false;
    auto body = take_apart(function);
    const auto order = reached(body);
    std::vector<std::uint32_t> at(body.parts.size(), ir::kNone);
    for (std::uint32_t i = 0; i < order.size(); ++i)
        at[order[i]] = i;
    std::vector<std::vector<ir::Block>> before(body.parts.size());
    std::vector<bool> is_head(body.parts.size(), false);
    for (const auto from : order)
        for (const auto& edge : body.parts[from].exit.edges) {
            before[edge.to].push_back(from);
            is_head[edge.to] = is_head[edge.to] || at[edge.to] <= at[from];
        }
    const auto calls = [&](ir::Block b) {
        return std::ranges::any_of(body.parts[b].code, [](const Node& node) {
            return node.it.op == ir::Op::call || node.it.op == ir::Op::call_indirect;
        });
    };
    bool settled = false;
    for (const auto head : order) {
        auto& code = body.parts[head].code;
        const auto hears = [](const Node& node) { return node.it.op == ir::Op::hear; };
        if (!is_head[head] || std::ranges::none_of(code, hears))
            continue;
        // The blocks of the loop: what reaches a way back to its head without passing it.
        std::vector<bool> within(body.parts.size(), false);
        within[head] = true;
        std::vector<ir::Block> work;
        for (const auto from : before[head])
            if (at[from] >= at[head])
                work.push_back(from);
        bool is_small = !calls(head);
        while (is_small && !work.empty()) {
            const auto b = work.back();
            work.pop_back();
            if (within[b])
                continue;
            within[b] = true;
            is_small = !is_head[b] && !calls(b);
            work.append_range(before[b]);
        }
        if (is_small && !waits(body, order, within))
            std::erase_if(code, hears), settled = true;
    }
    if (settled)
        function = put_together(body);
    return settled;
}

}  // namespace okbc::pass
