// From variables to values: one way into every loop first, then each block takes what is live where
// it begins.
module okbc.pass;

import std;
import okbc.ir;
import :body;

namespace okbc::pass {

namespace {

using ir::Op;
using ir::Type;
using ir::Value;

// The strongly connected parts of the blocks in `inside` that hold a cycle (Tarjan, without
// recursion).
std::vector<std::vector<ir::Block>> cycles(const Body& body, const std::vector<bool>& inside) {
    const auto count = body.parts.size();
    std::vector<std::uint32_t> index(count, ir::kNone), low(count, 0);
    std::vector<bool> on(count, false);
    std::vector<ir::Block> stack;
    std::vector<std::vector<ir::Block>> out;
    std::uint32_t clock = 0;
    for (ir::Block root = 0; root < count; ++root) {
        if (!inside[root] || index[root] != ir::kNone)
            continue;
        std::vector<std::pair<ir::Block, std::size_t>> way{{root, 0}};
        index[root] = low[root] = clock++;
        stack.push_back(root), on[root] = true;
        while (!way.empty()) {
            auto& [at, next] = way.back();
            const auto& edges = body.parts[at].exit.edges;
            bool descended = false;
            while (next < edges.size()) {
                const auto to = edges[next++].to;
                if (!inside[to])
                    continue;
                if (index[to] == ir::kNone) {
                    index[to] = low[to] = clock++;
                    stack.push_back(to), on[to] = true;
                    way.push_back({to, 0});
                    descended = true;
                    break;
                }
                if (on[to])
                    low[at] = std::min(low[at], index[to]);
            }
            if (descended)
                continue;
            const auto done = at;
            way.pop_back();
            if (!way.empty())
                low[way.back().first] = std::min(low[way.back().first], low[done]);
            if (low[done] != index[done])
                continue;
            std::vector<ir::Block> part;
            for (;;) {
                const auto top = stack.back();
                stack.pop_back(), on[top] = false;
                part.push_back(top);
                if (top == done)
                    break;
            }
            const bool self =
                std::ranges::any_of(body.parts[done].exit.edges,
                                    [&](const Edge& edge) { return edge.to == done; });
            if (part.size() > 1 || self)
                out.push_back(std::move(part));
        }
    }
    return out;
}

// Whether every loop has one way in: each edge that goes back, in an order of the blocks where a
// block comes before what it leads to, goes to a block that all ways to its source pass through.
bool reducible(const ir::Function& function) {
    const auto count = function.blocks.size();
    std::vector<ir::Block> order;
    std::vector<std::uint32_t> rank(count, ir::kNone);
    {
        std::vector<bool> seen(count, false);
        std::vector<std::pair<ir::Block, std::uint32_t>> way;
        if (count)
            way.push_back({0, 0}), seen[0] = true;
        while (!way.empty()) {
            auto& [at, next] = way.back();
            const auto edges = function.edges_of(function.blocks[at]);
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
    }
    for (std::uint32_t i = 0; i < order.size(); ++i)
        rank[order[i]] = i;
    // The block every way to a block passes through last (Cooper, Harvey and Kennedy).
    std::vector<std::uint32_t> first(count + 1, 0);
    for (const auto b : order)
        for (const auto& edge : function.edges_of(function.blocks[b]))
            ++first[edge.to + 1];
    for (std::size_t i = 1; i <= count; ++i)
        first[i] += first[i - 1];
    std::vector<ir::Block> before(first[count]);
    {
        std::vector<std::uint32_t> at(first.begin(), first.end() - 1);
        for (const auto b : order)
            for (const auto& edge : function.edges_of(function.blocks[b]))
                before[at[edge.to]++] = b;
    }
    std::vector<ir::Block> over(count, ir::kNone);
    if (count)
        over[0] = 0;
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto at : order | std::views::drop(1)) {
            ir::Block found = ir::kNone;
            for (auto i = first[at]; i < first[at + 1]; ++i) {
                auto from = before[i];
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
    for (const auto b : order)
        for (const auto& edge : function.edges_of(function.blocks[b])) {
            if (rank[edge.to] > rank[b])
                continue;
            auto from = b;
            while (rank[from] > rank[edge.to])
                from = over[from];
            if (from != edge.to)
                return false;
        }
    return true;
}

}  // namespace

void reduce(ir::Function& function) {
    if (reducible(function))
        return;
    auto body = take_apart(function);
    bool changed = false;
    std::vector<std::vector<bool>> work;
    {
        std::vector<bool> all(body.parts.size(), false);
        for (const auto b : reached(body))
            all[b] = true;
        work.push_back(std::move(all));
    }
    while (!work.empty()) {
        auto region = std::move(work.back());
        work.pop_back();
        region.resize(body.parts.size(), false);
        for (auto& cycle : cycles(body, region)) {
            std::vector<bool> member(body.parts.size(), false);
            for (const auto b : cycle)
                member[b] = true;
            // Where it is entered: its blocks that a block outside it goes to.
            std::vector<ir::Block> entries;
            const auto order = reached(body);
            for (const auto b : order) {
                if (member[b])
                    continue;
                for (const auto& edge : body.parts[b].exit.edges)
                    if (member[edge.to] && !std::ranges::contains(entries, edge.to))
                        entries.push_back(edge.to);
            }
            if (entries.size() <= 1) {
                if (!entries.empty())
                    member[entries.front()] = false;
                else
                    member[cycle.front()] = false;
                work.push_back(std::move(member));
                continue;
            }
            // By pointers: comparing the iterators of this vector here meets a mangling clash of
            // GCC 16's modules.
            std::sort(entries.data(), entries.data() + entries.size());
            // A variable says which way in was taken; every edge to an entry goes by the block that
            // reads it.
            changed = true;
            const auto selector = static_cast<std::uint32_t>(body.head.locals.size());
            body.head.locals.push_back(Type::i32);
            const auto header = static_cast<ir::Block>(body.parts.size());
            body.parts.emplace_back();
            const auto count = body.parts.size() - 1;
            for (ir::Block b = 0; b < count; ++b) {
                for (std::size_t e = 0; e < body.parts[b].exit.edges.size(); ++e) {
                    const auto to = body.parts[b].exit.edges[e].to;
                    const auto found = std::ranges::find(entries, to);
                    if (found == entries.end())
                        continue;
                    const auto number = static_cast<std::int64_t>(found - entries.begin());
                    Part way;
                    auto set = body.make(Op::constant, Type::i32, {}, number);
                    Node store;
                    store.it = {.op = Op::set, .type = Type::i32, .immediate = selector};
                    store.operands = {set.it.result};
                    way.code.push_back(std::move(set));
                    way.code.push_back(std::move(store));
                    way.exit.end = ir::End::jump;
                    way.exit.edges.push_back({header, {}});
                    body.parts[b].exit.edges[e].to = static_cast<ir::Block>(body.parts.size());
                    body.parts.push_back(std::move(way));
                }
            }
            Part& made = body.parts[header];
            auto get = body.make(Op::get, Type::i32, {}, selector);
            made.exit.end = ir::End::choose;
            made.exit.on = get.it.result;
            made.code.push_back(std::move(get));
            for (const auto entry : entries)
                made.exit.edges.push_back({entry, {}});
            // Again within the cycle: what goes to its entries goes by the header now, which is not
            // of it, so only the loops inside are left to look at.
            member.resize(body.parts.size(), false);
            work.push_back(std::move(member));
        }
    }
    if (changed)
        function = put_together(body);
}

void values(ir::Function& function) {
    if (function.locals.empty())
        return;
    auto body = take_apart(function);
    const auto order = reached(body);
    const auto locals = body.head.locals.size();
    const auto words = (locals + 63) / 64;
    // Sets of variables, one of each kind for each block, all in one array.
    class Sets {
    public:
        Sets(std::size_t blocks, std::size_t words) : words_{words}, bits_(blocks * words, 0) {}
        std::uint64_t* of(std::size_t block) {
            return bits_.data() + block * words_;
        }
    private:
        std::size_t words_;
        std::vector<std::uint64_t> bits_;
    };
    const auto has = [](const std::uint64_t* set, std::size_t i) {
        return (set[i / 64] >> (i % 64)) & 1;
    };
    const auto add = [](std::uint64_t* set, std::size_t i) {
        set[i / 64] |= std::uint64_t{1} << (i % 64);
    };

    // What each block reads before writing, and whether all 64 bits, and what it writes.
    const auto count = body.parts.size();
    Sets read{count, words}, wide{count, words}, written{count, words};
    for (const auto b : order) {
        for (const auto& node : body.parts[b].code) {
            if (node.it.op != Op::get && node.it.op != Op::set)
                continue;
            const auto l = static_cast<std::size_t>(node.it.immediate);
            if (node.it.op == Op::get && !has(written.of(b), l)) {
                add(read.of(b), l);
                if (node.it.type != Type::i32)
                    add(wide.of(b), l);
            } else if (node.it.op == Op::set) {
                add(written.of(b), l);
            }
        }
    }
    // What is live where each begins: read here, or live where it goes and not written here.
    Sets live{count, words}, live_wide{count, words};
    std::vector<std::uint64_t> out(words), out_wide(words);
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto b : order | std::views::reverse) {
            std::ranges::fill(out, 0), std::ranges::fill(out_wide, 0);
            for (const auto& edge : body.parts[b].exit.edges)
                for (std::size_t i = 0; i < words; ++i)
                    out[i] |= live.of(edge.to)[i], out_wide[i] |= live_wide.of(edge.to)[i];
            for (std::size_t i = 0; i < words; ++i) {
                const auto in = read.of(b)[i] | (out[i] & ~written.of(b)[i]);
                const auto in_wide = wide.of(b)[i] | (out_wide[i] & ~written.of(b)[i]);
                if (in != live.of(b)[i] || in_wide != live_wide.of(b)[i])
                    live.of(b)[i] = in, live_wide.of(b)[i] = in_wide, changed = true;
            }
        }
    }

    // Of the variables a resumed activation may go on with, those it reads stay variables: live
    // where a stub of a way back (a block that asks what was caught) goes, and what a stub takes
    // one of those from. The others become values.
    std::vector<bool> stays(locals, false);
    if (!body.head.kept.empty()) {
        std::vector<bool> offered(locals, false);
        for (const auto l : body.head.kept)
            offered[l] = true;
        std::vector<ir::Block> stubs;
        for (const auto b : order)
            if (std::ranges::any_of(body.parts[b].code,
                                    [](const Node& node) { return node.it.op == Op::caught; }))
                stubs.push_back(b);
        for (const auto b : stubs)
            for (const auto& edge : body.parts[b].exit.edges)
                for (std::size_t l = 0; l < locals; ++l)
                    if (offered[l] && has(live.of(edge.to), l))
                        stays[l] = true;
        for (const auto b : stubs) {
            std::unordered_map<Value, std::size_t>
                got;  // the variable each `get` of the stub reads
            for (const auto& node : body.parts[b].code) {
                if (node.it.op == Op::get)
                    got[node.it.result] = static_cast<std::size_t>(node.it.immediate);
                if (node.it.op != Op::set || !stays[static_cast<std::size_t>(node.it.immediate)])
                    continue;
                if (const auto from = got.find(node.operands[0]); from != got.end())
                    stays[from->second] = true;
            }
        }
        std::erase_if(body.head.kept, [&](std::uint32_t l) { return !stays[l]; });
    }

    // The parameters, and the value each variable has where each block begins.
    std::vector<std::vector<std::pair<std::uint32_t, Value>>> takes(body.parts.size());
    for (const auto b : order) {
        if (b == 0)
            continue;
        for (std::size_t l = 0; l < locals; ++l) {
            if (!has(live.of(b), l) || stays[l])
                continue;
            auto type = body.head.locals[l];
            if (type == Type::i64 && !has(live_wide.of(b), l))
                type = Type::i32;
            const auto value = body.fresh(type);
            body.parts[b].parameters.push_back(value);
            takes[b].push_back({static_cast<std::uint32_t>(l), value});
        }
    }

    std::vector<Value> replaced;
    const auto replace = [&](Value from, Value to) {
        if (replaced.size() < body.types.size())
            replaced.resize(body.types.size(), ir::kNone);
        replaced[from] = to;
    };
    const auto resolve = [&](Value value) {
        while (value < replaced.size() && replaced[value] != ir::kNone)
            value = replaced[value];
        return value;
    };
    std::vector<Value> current(locals);
    for (const auto b : order) {
        auto& part = body.parts[b];
        std::ranges::fill(current, ir::kNone);
        for (const auto& [l, value] : takes[b])
            current[l] = value;
        std::vector<Node> code;
        code.reserve(part.code.size());
        const auto zero = [&](Type type, std::uint64_t address) {
            // `extra` 1: a value that is none (a register read before anything was written to it).
            if (type == Type::v128) {
                body.head.wide.push_back({});
                auto made =
                    body.make(Op::vector, Type::v128, {},
                              static_cast<std::int64_t>(body.head.wide.size() - 1), 1, address);
                code.push_back(made);
                return made.it.result;
            }
            auto made = body.make(Op::constant, type, {}, 0, 1, address);
            code.push_back(made);
            return made.it.result;
        };
        // The value of variable `l` as `type`, made where it is wider or narrower than what is
        // held.
        const auto as = [&](std::size_t l, Type type, std::uint64_t address) {
            if (current[l] == ir::kNone)
                return zero(type, address);
            const auto value = current[l];
            const auto held = body.types[value];
            if (held == type)
                return value;
            auto made = held == Type::i64
                            ? body.make(Op::trunc, Type::i32, {value}, 0, 0, address)
                            : body.make(Op::extend_u, Type::i64, {value}, 32, 0, address);
            code.push_back(made);
            return made.it.result;
        };
        // What a record holds of a register is of use only where the code behind the call reads it,
        // but for the stack pointer: what the call kept in the memory is found by it.
        std::unordered_map<Value, std::size_t> got;  // the variable each `get` of the block reads
        const auto read_behind = [&](std::size_t l) {
            return std::ranges::any_of(part.exit.edges, [&](const Edge& edge) {
                return has(live.of(edge.to), l) != 0;
            });
        };
        for (auto& node : part.code) {
            if (node.it.op == Op::get)
                got[node.it.result] = static_cast<std::size_t>(node.it.immediate);
            if (node.it.op == Op::hold)
                if (const auto from = got.find(node.operands[0]);
                    from != got.end() && !stays[from->second] && !read_behind(from->second) &&
                    node.it.immediate != ir::record::sp)
                    continue;
            for (auto& operand : node.operands)
                operand = resolve(operand);
            if (node.it.op == Op::get && !stays[static_cast<std::size_t>(node.it.immediate)]) {
                const auto l = static_cast<std::size_t>(node.it.immediate);
                replace(node.it.result, as(l, node.it.type, node.it.address));
                continue;
            }
            if (node.it.op == Op::set && !stays[static_cast<std::size_t>(node.it.immediate)]) {
                current[static_cast<std::size_t>(node.it.immediate)] = node.operands[0];
                continue;
            }
            code.push_back(std::move(node));
        }
        if (part.exit.on != ir::kNone)
            part.exit.on = resolve(part.exit.on);
        for (auto& value : part.exit.results)
            value = resolve(value);
        for (auto& edge : part.exit.edges)
            for (const auto& [l, parameter] : takes[edge.to])
                edge.arguments.push_back(as(l, body.types[parameter], part.exit.address));
        part.code = std::move(code);
    }
    if (body.head.kept.empty())
        body.head.locals.clear();
    function = put_together(body);
}

}  // namespace okbc::pass
