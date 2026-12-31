// A function taken apart for rewriting: each block holds its parameters, its operations and its
// end, and every list of operands its own. It is put back flat, its values numbered in the order
// the blocks give them.
module okbc.pass:body;

import std;
import okbc.ir;

namespace okbc::pass {

struct Node {
    ir::Instruction it;  // its operand_first and operand_count are not kept: `operands` is
    std::vector<ir::Value> operands;
};

struct Edge {
    ir::Block to{ir::kNone};
    std::vector<ir::Value> arguments;
};

struct Exit {
    ir::End end{ir::End::none};
    ir::Value on{ir::kNone};
    std::vector<Edge> edges;
    std::vector<ir::Value> results;
    std::uint64_t address{0};
};

struct Part {
    std::vector<ir::Value> parameters;
    std::vector<Node> code;
    Exit exit;
    bool gone{false};
};

struct Body {
    ir::Function head;            // name, address, signature, variables, vector constants
    std::vector<ir::Type> types;  // of each value
    std::vector<Part> parts;

    ir::Value fresh(ir::Type type) {
        types.push_back(type);
        return static_cast<ir::Value>(types.size() - 1);
    }
    // An operation that is not there yet, giving one value.
    Node make(ir::Op op, ir::Type type, std::vector<ir::Value> operands, std::int64_t immediate = 0,
              std::uint8_t extra = 0, std::uint64_t address = 0) {
        Node out;
        out.it = {.op = op,
                  .type = type,
                  .result_count = 1,
                  .extra = extra,
                  .result = fresh(type),
                  .immediate = immediate,
                  .address = address};
        out.operands = std::move(operands);
        return out;
    }
};

inline Body take_apart(const ir::Function& function) {
    Body body;
    body.head.name = function.name;
    body.head.address = function.address;
    body.head.signature = function.signature;
    body.head.locals = function.locals;
    body.head.wide = function.wide;
    body.head.resumes = function.resumes;
    body.head.kept = function.kept;
    body.head.entries = function.entries;
    body.types = function.values;
    body.parts.resize(function.blocks.size());
    for (std::size_t b = 0; b < function.blocks.size(); ++b) {
        const auto& from = function.blocks[b];
        auto& into = body.parts[b];
        for (std::uint32_t i = 0; i < from.parameter_count; ++i)
            into.parameters.push_back(from.parameter + i);
        into.code.reserve(from.instruction_count);
        for (const auto& each : function.instructions_of(from)) {
            const auto operands = function.operands_of(each);
            into.code.push_back({each, {operands.begin(), operands.end()}});
        }
        into.exit.end = from.end, into.exit.on = from.on, into.exit.address = from.address;
        for (const auto& edge : function.edges_of(from)) {
            const auto arguments = function.arguments_of(edge);
            into.exit.edges.push_back({edge.to, {arguments.begin(), arguments.end()}});
        }
        const auto results = function.operands_of(from);
        into.exit.results.assign(results.begin(), results.end());
    }
    return body;
}

// The blocks that can be reached from the first, in an order where each comes after some block that
// leads to it.
inline std::vector<ir::Block> reached(const Body& body) {
    std::vector<ir::Block> order;
    std::vector<bool> seen(body.parts.size(), false);
    std::vector<std::pair<ir::Block, std::size_t>> way;
    if (!body.parts.empty())
        way.push_back({0, 0}), seen[0] = true;
    while (!way.empty()) {
        auto& [at, next] = way.back();
        const auto& edges = body.parts[at].exit.edges;
        if (next == edges.size()) {
            order.push_back(at);
            way.pop_back();
            continue;
        }
        const auto to = edges[next++].to;
        if (!seen[to])
            seen[to] = true, way.push_back({to, 0});
    }
    std::ranges::reverse(order);
    return order;
}

// No block come to by more ways, and no `choose` of more entries, than the runners of a module
// take: what would have more goes through blocks between.
void bound_ways(ir::Function& function);

// Put together again: the reached blocks in that order, values numbered as they are given.
inline ir::Function put_together(const Body& body) {
    ir::Function out;
    out.name = body.head.name, out.address = body.head.address, out.signature = body.head.signature,
    out.locals = body.head.locals;
    out.resumes = body.head.resumes, out.kept = body.head.kept, out.entries = body.head.entries;
    const auto order = reached(body);
    std::vector<ir::Block> block_of(body.parts.size(), ir::kNone);
    for (std::size_t i = 0; i < order.size(); ++i)
        block_of[order[i]] = static_cast<ir::Block>(i);
    std::vector<ir::Value> value_of(body.types.size(), ir::kNone);
    const auto name = [&](ir::Value value) {
        value_of[value] = static_cast<ir::Value>(out.values.size());
        out.values.push_back(body.types[value]);
    };
    for (const auto b : order) {
        for (const auto value : body.parts[b].parameters)
            name(value);
        for (const auto& node : body.parts[b].code)
            for (std::uint32_t i = 0; i < node.it.result_count; ++i)
                name(node.it.result + i);
    }
    const auto keep = [&](const std::vector<ir::Value>& values) {
        const auto first = static_cast<std::uint32_t>(out.operands.size());
        for (const auto value : values)
            out.operands.push_back(value_of[value]);
        return std::pair{first, static_cast<std::uint32_t>(values.size())};
    };
    std::map<std::array<std::uint8_t, 16>, std::int64_t> wide;
    for (const auto b : order) {
        const auto& from = body.parts[b];
        ir::BlockBody into;
        into.parameter_count = static_cast<std::uint32_t>(from.parameters.size());
        into.parameter = from.parameters.empty() ? ir::kNone : value_of[from.parameters.front()];
        into.instruction_first = static_cast<std::uint32_t>(out.instructions.size());
        into.instruction_count = static_cast<std::uint32_t>(from.code.size());
        for (const auto& node : from.code) {
            auto it = node.it;
            std::tie(it.operand_first, it.operand_count) = keep(node.operands);
            if (it.result_count)
                it.result = value_of[it.result];
            else
                it.result = ir::kNone;
            if (it.op == ir::Op::vector || it.op == ir::Op::shuffle) {
                const auto& bytes = body.head.wide[static_cast<std::size_t>(it.immediate)];
                const auto [found, made] =
                    wide.try_emplace(bytes, static_cast<std::int64_t>(out.wide.size()));
                if (made)
                    out.wide.push_back(bytes);
                it.immediate = found->second;
            }
            out.instructions.push_back(it);
        }
        into.end = from.exit.end, into.address = from.exit.address;
        into.on = from.exit.on == ir::kNone ? ir::kNone : value_of[from.exit.on];
        into.edge_first = static_cast<std::uint32_t>(out.edges.size());
        into.edge_count = static_cast<std::uint32_t>(from.exit.edges.size());
        for (const auto& edge : from.exit.edges) {
            const auto [first, count] = keep(edge.arguments);
            out.edges.push_back({block_of[edge.to], first, count});
        }
        std::tie(into.operand_first, into.operand_count) = keep(from.exit.results);
        out.blocks.push_back(into);
    }
    return out;
}

}  // namespace okbc::pass
