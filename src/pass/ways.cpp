// The bounds of a module's runners on its blocks: V8 takes a meeting of at most 65535 ways and a
// `br_table` of at most 65520 entries, its last aside.
module okbc.pass;

import std;
import okbc.ir;
import :body;

namespace okbc::pass {

namespace {

using ir::Op;
using ir::Type;

constexpr std::size_t kMostWays = 65535;
constexpr std::size_t kMostEntries = 65520;

bool beyond(const ir::Function& function) {
    std::vector<std::uint32_t> ways(function.blocks.size(), 0);
    bool out = false;
    for (const auto& block : function.blocks) {
        const auto edges = function.edges_of(block);
        out |= block.end == ir::End::choose && edges.size() > kMostEntries + 1;
        for (const auto& edge : edges)
            out |= ++ways[edge.to] > kMostWays;
    }
    return out;
}

// A `choose` of too many entries asks first which part of them its value is among.
void split_choices(Body& body) {
    for (std::size_t b = 0; b < body.parts.size(); ++b) {
        if (body.parts[b].exit.end != ir::End::choose ||
            body.parts[b].exit.edges.size() <= kMostEntries + 1)
            continue;
        const auto on = body.parts[b].exit.on;
        const auto address = body.parts[b].exit.address;
        auto edges = std::move(body.parts[b].exit.edges);
        const auto otherwise = edges.back();
        Part low, high;
        low.exit = {.end = ir::End::choose,
                    .on = on,
                    .edges = {},
                    .results = {},
                    .address = address};
        low.exit.edges.assign(edges.begin(), edges.begin() + kMostEntries);
        low.exit.edges.push_back(otherwise);
        auto first =
            body.make(Op::constant, Type::i32, {}, static_cast<std::int64_t>(kMostEntries));
        auto past = body.make(Op::sub, Type::i32, {on, first.it.result});
        high.exit = {.end = ir::End::choose,
                     .on = past.it.result,
                     .edges = {},
                     .results = {},
                     .address = address};
        high.exit.edges.assign(edges.begin() + kMostEntries, edges.end() - 1);
        high.exit.edges.push_back(otherwise);
        auto most = body.make(Op::constant, Type::i32, {}, static_cast<std::int64_t>(kMostEntries));
        auto among = body.make(Op::lt_u, Type::i32, {on, most.it.result});
        const auto at = static_cast<ir::Block>(body.parts.size());
        auto& part = body.parts[b];
        part.exit.end = ir::End::branch;
        part.exit.on = among.it.result;
        part.exit.edges = {{at, {}}, {at + 1, {}}};
        part.code.push_back(std::move(most));
        part.code.push_back(std::move(among));
        high.code.push_back(std::move(first));
        high.code.push_back(std::move(past));
        body.parts.push_back(std::move(low));
        body.parts.push_back(std::move(high));
    }
}

// The ways into a block that has too many go by blocks that pass on what they are given. Those
// that go back to the header of a loop are kept apart from those that enter it, or the block
// between would be a second way into the loop.
void gather(Body& body, const std::vector<ir::Block>& over) {
    const auto count = body.parts.size();
    std::vector<std::vector<std::pair<ir::Block, std::size_t>>> into(count);
    for (ir::Block b = 0; b < count; ++b)
        for (std::size_t e = 0; e < body.parts[b].exit.edges.size(); ++e)
            into[body.parts[b].exit.edges[e].to].push_back({b, e});
    const auto under = [&](ir::Block one, ir::Block other) {
        while (other != one && other != over[other])
            other = over[other];
        return other == one;
    };
    for (ir::Block target = 0; target < count; ++target) {
        if (into[target].size() <= kMostWays)
            continue;
        std::vector<std::pair<ir::Block, std::size_t>> back, forward;
        for (const auto& way : into[target])
            (under(target, way.first) ? back : forward).push_back(way);
        for (const auto* ways : {&back, &forward})
            for (std::size_t from = 0; from < ways->size(); from += kMostWays) {
                const auto between = static_cast<ir::Block>(body.parts.size());
                Part part;
                for (const auto value : body.parts[target].parameters)
                    part.parameters.push_back(body.fresh(body.types[value]));
                part.exit.end = ir::End::jump;
                part.exit.edges = {{target, part.parameters}};
                body.parts.push_back(std::move(part));
                for (std::size_t i = from; i < std::min(from + kMostWays, ways->size()); ++i)
                    body.parts[(*ways)[i].first].exit.edges[(*ways)[i].second].to = between;
            }
    }
}

}  // namespace

void bound_ways(ir::Function& function) {
    if (!beyond(function))
        return;
    auto body = take_apart(function);
    split_choices(body);
    function = put_together(body);
    if (!beyond(function))
        return;
    const auto over = ir::dominators(function);
    body = take_apart(function);
    gather(body, over);
    function = put_together(body);
}

}  // namespace okbc::pass
