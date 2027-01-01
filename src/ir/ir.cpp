module okbc.ir;

import std;

namespace okbc::ir {

namespace {

constexpr std::array<std::string_view, 6> kTypes{"none", "i32", "i64", "f32", "f64", "v128"};

constexpr std::array<std::string_view, static_cast<std::size_t>(Op::count_)> kOps{
    "const",
    "place",
    "add",
    "sub",
    "mul",
    "mul_high.s",
    "mul_high.u",
    "div.s",
    "div.u",
    "and",
    "or",
    "xor",
    "shl",
    "shr.s",
    "shr.u",
    "rotr",
    "clz",
    "ctz",
    "byte_swap",
    "bit_reverse",
    "popcount",
    "extend.s",
    "extend.u",
    "trunc",
    "bits.s",
    "bits.u",
    "insert",
    "eq",
    "ne",
    "lt.s",
    "lt.u",
    "le.s",
    "le.u",
    "carry.add",
    "overflow.add",
    "overflow.sub",
    "select",
    "load",
    "load.s",
    "store",
    "atomic.load",
    "atomic.store",
    "atomic.add",
    "atomic.and",
    "atomic.or",
    "atomic.xor",
    "atomic.swap",
    "atomic.cas",
    "fence",
    "memory.copy",
    "memory.fill",
    "get",
    "set",
    "slot.get",
    "slot.set",
    "call",
    "call.indirect",
    "f.add",
    "f.sub",
    "f.mul",
    "f.div",
    "f.min",
    "f.max",
    "f.neg",
    "f.abs",
    "f.sqrt",
    "f.ceil",
    "f.floor",
    "f.trunc",
    "f.nearest",
    "f.fma",
    "f.eq",
    "f.lt",
    "f.le",
    "convert.s",
    "convert.u",
    "truncate.s",
    "truncate.u",
    "demote",
    "promote",
    "bitcast",
    "vector",
    "splat",
    "lane",
    "lane.s",
    "replace",
    "shuffle",
    "pick",
    "vector.and",
    "vector.or",
    "vector.xor",
    "vector.andnot",
    "vector.not",
    "bit_select",
    "lanes.add",
    "lanes.sub",
    "lanes.mul",
    "lanes.eq",
    "lanes.lt.s",
    "lanes.lt.u",
    "lanes.le.s",
    "lanes.le.u",
    "lanes.min.s",
    "lanes.min.u",
    "lanes.max.s",
    "lanes.max.u",
    "lanes.shl",
    "lanes.shr.s",
    "lanes.shr.u",
    "lanes.neg",
    "lanes.abs",
    "lanes.popcount",
    "lanes.add_sat.s",
    "lanes.add_sat.u",
    "lanes.sub_sat.s",
    "lanes.sub_sat.u",
    "lanes.avg.u",
    "lanes.q15",
    "lanes.dot",
    "widen_low.s",
    "widen_low.u",
    "widen_high.s",
    "widen_high.u",
    "narrow",
    "narrow.s",
    "narrow.u",
    "aes.sub",
    "aes.unsub",
    "carryless",
    "crc",
    "protect",
    "leave.to",
    "resumed",
    "caught",
    "hold",
    "held",
    "unwind",
    "hear",
};
static_assert(!kOps.back().empty(), "every operation has a name");

}  // namespace

std::string_view name_of(Op op) {
    return op < Op::count_ ? kOps[static_cast<std::size_t>(op)] : "?";
}
std::string_view name_of(Type type) {
    return kTypes[static_cast<std::size_t>(type)];
}

int width_of(Type type) {
    switch (type) {
        case Type::i32:
        case Type::f32:
            return 32;
        case Type::i64:
        case Type::f64:
            return 64;
        case Type::v128:
            return 128;
        case Type::none:
            break;
    }
    return 0;
}

bool has_result(Op op) {
    switch (op) {
        case Op::store:
        case Op::atomic_store:
        case Op::fence:
        case Op::memory_copy:
        case Op::memory_fill:
        case Op::set:
        case Op::slot_set:
        case Op::protect:
        case Op::leave_to:
        case Op::hold:
        case Op::unwind:
        case Op::hear:
            return false;
        default:
            return true;
    }
}

bool is_pure(Op op) {
    switch (op) {
        case Op::store:
        case Op::load:
        case Op::load_s:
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
        case Op::get:
        case Op::set:
        case Op::slot_get:
        case Op::slot_set:
        case Op::call:
        case Op::call_indirect:
        case Op::count_:
        case Op::protect:
        case Op::leave_to:
        case Op::resumed:
        case Op::caught:
        case Op::hold:
        case Op::held:
        case Op::unwind:
        case Op::hear:
            return false;
        default:
            return true;
    }
}

Builder::Builder(std::string name, Signature signature, std::uint64_t address) : address_{address} {
    function_.name = std::move(name);
    function_.address = address;
    function_.signature = std::move(signature);
    open(block(std::span<const Type>(function_.signature.takes)));
}

Value Builder::values(std::span<const Type> types) {
    const auto first = static_cast<Value>(function_.values.size());
    function_.values.insert(function_.values.end(), types.begin(), types.end());
    return first;
}

std::uint32_t Builder::keep(std::span<const Value> operands) {
    const auto first = static_cast<std::uint32_t>(function_.operands.size());
    function_.operands.insert(function_.operands.end(), operands.begin(), operands.end());
    return first;
}

Block Builder::block(std::span<const Type> parameters) {
    BlockBody made;
    made.parameter_count = static_cast<std::uint32_t>(parameters.size());
    made.parameter = parameters.empty() ? kNone : values(parameters);
    function_.blocks.push_back(made);
    return static_cast<Block>(function_.blocks.size() - 1);
}

void Builder::open(Block at) {
    open_ = at;
    function_.blocks[at].instruction_first =
        static_cast<std::uint32_t>(function_.instructions.size());
}

std::uint32_t Builder::local(Type type) {
    function_.locals.push_back(type);
    return static_cast<std::uint32_t>(function_.locals.size() - 1);
}

void Builder::add(Instruction made) {
    function_.instructions.push_back(made);
    ++function_.blocks[open_].instruction_count;
}

Value Builder::constant(Type type, std::int64_t bits) {
    // The lower half alone counts: written one way, as the number it is.
    return make(Op::constant, type, {},
                type == Type::i32 || type == Type::f32 ? static_cast<std::int32_t>(bits) : bits);
}

Value Builder::vector(const std::array<std::uint8_t, 16>& bytes) {
    function_.wide.push_back(bytes);
    return make(Op::vector, Type::v128, {}, static_cast<std::int64_t>(function_.wide.size() - 1));
}

Value Builder::shuffle(Value one, Value other, const std::array<std::uint8_t, 16>& bytes) {
    function_.wide.push_back(bytes);
    return make(Op::shuffle, Type::v128, {one, other},
                static_cast<std::int64_t>(function_.wide.size() - 1));
}

Value Builder::make(Op op, Type type, std::initializer_list<Value> operands, std::int64_t immediate,
                    std::uint8_t extra) {
    Instruction made;
    made.op = op;
    made.type = type;
    made.extra = extra;
    made.immediate = immediate;
    made.address = address_;
    made.operand_first = keep(std::span(operands.begin(), operands.size()));
    made.operand_count = static_cast<std::uint32_t>(operands.size());
    if (has_result(op)) {
        made.result = values(std::array{type});
        made.result_count = 1;
    }
    add(made);
    return made.result;
}

void Builder::act(Op op, Type type, std::initializer_list<Value> operands, std::int64_t immediate,
                  std::uint8_t extra) {
    make(op, type, operands, immediate, extra);
}

void Builder::store(Type type, Value address, Value value, std::int64_t offset,
                    std::uint8_t bytes) {
    make(Op::store, type, {address, value}, offset, bytes);
}

Value Builder::call(std::uint32_t callee, const Signature& signature,
                    std::span<const Value> arguments) {
    Instruction made;
    made.op = Op::call;
    made.callee = callee;
    made.address = address_;
    made.operand_first = keep(arguments);
    made.operand_count = static_cast<std::uint32_t>(arguments.size());
    made.result_count = static_cast<std::uint8_t>(signature.gives.size());
    made.result = signature.gives.empty() ? kNone : values(signature.gives);
    add(made);
    return made.result;
}

Value Builder::call_indirect(Value address, std::uint32_t signature_index,
                             const Signature& signature, std::span<const Value> arguments) {
    std::vector<Value> all{address};
    all.insert(all.end(), arguments.begin(), arguments.end());
    const auto result = call(signature_index, signature, all);
    function_.instructions.back().op = Op::call_indirect;
    return result;
}

Value Builder::repeat(const Instruction& like, std::span<const Value> operands,
                      std::span<const Type> results) {
    Instruction made = like;
    made.operand_first = keep(operands);
    made.operand_count = static_cast<std::uint32_t>(operands.size());
    made.result_count = static_cast<std::uint8_t>(results.size());
    made.result = results.empty() ? kNone : values(results);
    add(made);
    return made.result;
}

Edge Builder::edge(Block to, std::span<const Value> arguments) {
    return {.to = to,
            .argument_first = keep(arguments),
            .argument_count = static_cast<std::uint32_t>(arguments.size())};
}

void Builder::ends(End how, Value on, std::span<const Edge> edges) {
    auto& body = function_.blocks[open_];
    body.end = how;
    body.on = on;
    body.address = address_;
    body.edge_first = static_cast<std::uint32_t>(function_.edges.size());
    body.edge_count = static_cast<std::uint32_t>(edges.size());
    function_.edges.insert(function_.edges.end(), edges.begin(), edges.end());
    open_ = kNone;
}

void Builder::jump(Block to, std::span<const Value> arguments) {
    ends(End::jump, kNone, std::array{edge(to, arguments)});
}

void Builder::branch(Value on, Block then, std::span<const Value> then_arguments, Block otherwise,
                     std::span<const Value> otherwise_arguments) {
    const auto first = edge(then, then_arguments);
    ends(End::branch, on, std::array{first, edge(otherwise, otherwise_arguments)});
}

void Builder::choose(Value on, std::span<const std::pair<Block, std::vector<Value>>> edges) {
    std::vector<Edge> all;
    for (const auto& [to, arguments] : edges)
        all.push_back(edge(to, arguments));
    ends(End::choose, on, all);
}

void Builder::give(std::span<const Value> results) {
    auto& body = function_.blocks[open_];
    body.operand_first = keep(results);
    body.operand_count = static_cast<std::uint32_t>(results.size());
    ends(End::give, kNone, {});
}

void Builder::trap() {
    ends(End::trap, kNone, {});
}

std::vector<Block> dominators(const Function& function) {
    // K. Cooper, T. Harvey, K. Kennedy, "A Simple, Fast Dominance Algorithm", 2001.
    const auto count = function.blocks.size();
    std::vector<std::vector<Block>> before(count);
    std::vector<Block> order;  // last left first
    std::vector<std::uint32_t> rank(count, kNone), next(count, 0);
    std::vector<bool> seen(count, false);
    std::vector<Block> way;
    if (count)
        way.push_back(0), seen[0] = true;
    while (!way.empty()) {
        const auto at = way.back();
        const auto edges = function.edges_of(function.blocks[at]);
        if (next[at] == edges.size()) {
            order.push_back(at);
            way.pop_back();
            continue;
        }
        const auto to = edges[next[at]++].to;
        if (to >= count)
            continue;
        before[to].push_back(at);
        if (!seen[to])
            seen[to] = true, way.push_back(to);
    }
    std::ranges::reverse(order);
    for (std::uint32_t i = 0; i < order.size(); ++i)
        rank[order[i]] = i;
    std::vector<Block> over(count, kNone);
    if (count)
        over[0] = 0;
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto at : order | std::views::drop(1)) {
            Block found = kNone;
            for (auto from : before[at]) {
                if (over[from] == kNone)
                    continue;
                if (found == kNone) {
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
    return over;
}

}  // namespace okbc::ir
