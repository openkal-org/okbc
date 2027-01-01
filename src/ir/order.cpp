// A function in an order that follows from what it computes alone. What makes a function writes
// some of its operations as arguments of one call, and the order those are made in is the
// compiler's that built okbc; the output must not be.
module okbc.ir;

import std;

namespace okbc::ir {

void canonical(Function& function) {
    const auto values = function.values.size();
    std::vector<std::uint32_t> made(values, kNone);  // the instruction each value comes from
    for (std::uint32_t i = 0; i < function.instructions.size(); ++i) {
        const auto& each = function.instructions[i];
        for (std::uint32_t r = 0; r < each.result_count; ++r)
            made[each.result + r] = i;
    }

    // Numbers in the order a walk from what is done comes to each operation, its operands first:
    // the writes of each block in their order, then what its end takes.
    std::vector<std::uint32_t> number(function.instructions.size(), kNone);
    std::vector<std::pair<std::uint32_t, std::uint32_t>>
        way;  // an instruction and the next of its operands
    std::vector<bool> entered(function.instructions.size(), false);
    std::uint32_t next = 0;
    const auto visit = [&](std::uint32_t from) {
        if (from == kNone || entered[from])
            return;
        entered[from] = true;
        way.push_back({from, 0});
        while (!way.empty()) {
            const auto at = way.back().first;
            const auto operands = function.operands_of(function.instructions[at]);
            if (const auto k = way.back().second++; k < operands.size()) {
                if (const auto g = made[operands[k]]; g != kNone && !entered[g])
                    entered[g] = true, way.push_back({g, 0});
                continue;
            }
            number[at] = next++;
            way.pop_back();
        }
    };
    const auto of = [&](Value value) { visit(value == kNone ? kNone : made[value]); };
    for (const auto& block : function.blocks) {
        for (std::uint32_t i = 0; i < block.instruction_count; ++i)
            if (writes_state(function.instructions[block.instruction_first + i].op))
                visit(block.instruction_first + i);
        of(block.on);
        for (const auto value : function.operands_of(block))
            of(value);
        for (const auto& edge : function.edges_of(block))
            for (const auto value : function.arguments_of(edge))
                of(value);
    }
    // What nothing done takes: in an order of its own.
    std::vector<std::uint32_t> rest;
    for (std::uint32_t i = 0; i < function.instructions.size(); ++i)
        if (!entered[i])
            rest.push_back(i);
    const auto key = [&](std::uint32_t i) {
        const auto& each = function.instructions[i];
        return std::tuple{each.address, each.op, each.type, each.immediate, each.extra};
    };
    std::stable_sort(rest.data(), rest.data() + rest.size(),
                     [&](std::uint32_t a, std::uint32_t b) { return key(a) < key(b); });
    for (const auto i : rest)
        visit(i);

    // Each block's operations: the writes stay where they are among themselves, and what lies
    // between two of them is ordered by the numbers, which a use has above what it uses.
    std::vector<std::uint32_t> order;
    order.reserve(function.instructions.size());
    for (const auto& block : function.blocks) {
        auto from = order.size();
        const auto settle = [&] {
            std::sort(order.data() + from, order.data() + order.size(),
                      [&](std::uint32_t a, std::uint32_t b) { return number[a] < number[b]; });
        };
        for (std::uint32_t i = 0; i < block.instruction_count; ++i) {
            const auto at = block.instruction_first + i;
            if (!writes_state(function.instructions[at].op)) {
                order.push_back(at);
                continue;
            }
            settle();
            order.push_back(at);
            from = order.size();
        }
        settle();
    }

    // Written anew in that order, the values numbered as they are given.
    Function out;
    out.values.reserve(values);
    std::vector<Value> named(values, kNone);
    const auto name = [&](Value value) {
        named[value] = static_cast<Value>(out.values.size());
        out.values.push_back(function.values[value]);
    };
    std::uint32_t at = 0;
    for (const auto& block : function.blocks) {
        for (std::uint32_t i = 0; i < block.parameter_count; ++i)
            name(block.parameter + i);
        for (std::uint32_t i = 0; i < block.instruction_count; ++i, ++at) {
            const auto& each = function.instructions[order[at]];
            for (std::uint32_t r = 0; r < each.result_count; ++r)
                name(each.result + r);
        }
    }
    const auto kept = [&](std::span<const Value> operands) {
        const auto first = static_cast<std::uint32_t>(out.operands.size());
        for (const auto value : operands)
            out.operands.push_back(named[value]);
        return std::pair{first, static_cast<std::uint32_t>(operands.size())};
    };
    std::map<std::array<std::uint8_t, 16>, std::int64_t> wide;
    out.instructions.reserve(order.size());
    at = 0;
    for (const auto& block : function.blocks) {
        auto into = block;
        if (into.parameter_count)
            into.parameter = named[block.parameter];
        into.instruction_first = static_cast<std::uint32_t>(out.instructions.size());
        for (std::uint32_t i = 0; i < block.instruction_count; ++i, ++at) {
            auto each = function.instructions[order[at]];
            std::tie(each.operand_first, each.operand_count) =
                kept(function.operands_of(function.instructions[order[at]]));
            if (each.result_count)
                each.result = named[each.result];
            if (each.op == Op::vector || each.op == Op::shuffle) {
                const auto& bytes = function.wide[static_cast<std::size_t>(each.immediate)];
                const auto [found, fresh] =
                    wide.try_emplace(bytes, static_cast<std::int64_t>(out.wide.size()));
                if (fresh)
                    out.wide.push_back(bytes);
                each.immediate = found->second;
            }
            out.instructions.push_back(each);
        }
        into.on = block.on == kNone ? kNone : named[block.on];
        into.edge_first = static_cast<std::uint32_t>(out.edges.size());
        for (const auto& edge : function.edges_of(block)) {
            const auto [first, count] = kept(function.arguments_of(edge));
            out.edges.push_back({edge.to, first, count});
        }
        std::tie(into.operand_first, into.operand_count) = kept(function.operands_of(block));
        out.blocks.push_back(into);
    }
    function.values = std::move(out.values);
    function.instructions = std::move(out.instructions);
    function.operands = std::move(out.operands);
    function.edges = std::move(out.edges);
    function.blocks = std::move(out.blocks);
    function.wide = std::move(out.wide);
}

bool reads_state(Op op) {
    return op == Op::load || op == Op::load_s || op == Op::slot_get || op == Op::get ||
           op == Op::resumed || op == Op::caught || op == Op::held;
}

bool writes_state(Op op) {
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

}  // namespace okbc::ir
