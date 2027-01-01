// A function's body. Blocks and loops are written along the dominator tree (N. Ramsey, "Beyond
// Relooper", 2022). A value used once, where it can be moved to, is written where it is used; the
// others have locals, shared by those not alive together, a block's parameter with what it is given
// where they can be, and the most used numbered lowest.
module okbc.wasm;

import std;
import okbc.ir;
import :code;
import :features;

namespace okbc::wasm {

namespace {

using ir::Block;
using ir::Op;
using ir::Type;
using ir::Value;

constexpr std::uint32_t kNone = ir::kNone;

// Half-open stretches of the positions where a value is alive.
using Ranges = std::vector<std::pair<std::uint32_t, std::uint32_t>>;

void tidy(Ranges& ranges) {
    std::sort(ranges.data(), ranges.data() + ranges.size());
    Ranges out;
    for (const auto& [from, to] : ranges) {
        if (!out.empty() && from <= out.back().second)
            out.back().second = std::max(out.back().second, to);
        else
            out.push_back({from, to});
    }
    ranges = std::move(out);
}

bool meets(const Ranges& one, const Ranges& other) {
    std::size_t i = 0, j = 0;
    while (i < one.size() && j < other.size()) {
        if (one[i].first < other[j].second && other[j].first < one[i].second)
            return true;
        if (one[i].second <= other[j].second)
            ++i;
        else
            ++j;
    }
    return false;
}

// Both into `into`, by way of `spare`, so that a class that takes in one value after another keeps
// one stretch of memory that grows, not one for each it took.
void add(Ranges& into, const Ranges& other, Ranges& spare) {
    spare.clear();
    std::size_t i = 0, j = 0;
    while (i < into.size() || j < other.size()) {
        const auto& next = j == other.size() || (i < into.size() && into[i].first <= other[j].first)
                               ? into[i++]
                               : other[j++];
        if (!spare.empty() && next.first <= spare.back().second)
            spare.back().second = std::max(spare.back().second, next.second);
        else
            spare.push_back(next);
    }
    if (spare.size() > into.capacity())
        into.reserve(std::max(spare.size(), into.capacity() * 2));
    into.assign(spare.begin(), spare.end());
}

int lane_column(int lane) {
    return lane == 1 ? 0 : lane == 2 ? 1 : lane == 4 ? 2 : 3;
}

class Writer {
public:
    Writer(const ir::Module& program, const ir::Function& function, const Indices& indices,
           const Features& features,
           const std::function<std::uint32_t(const ir::Signature&)>& type_of)
        : program_{program},
          f_{function},
          indices_{indices},
          features_{features},
          type_of_{type_of} {}

    std::expected<Body, ir::Problem> write() {
        if (!shape())
            return std::unexpected(ir::Problem{f_.name, f_.address, why_});
        slots();
        uses();
        inline_values();
        allocate();
        // A function beneath which a copy of the program may be begun writes its record as that
        // passes.
        const bool records = !f_.entries.empty();
        if (f_.resumes.empty()) {
            if (records)
                code_.op({0x06, 0x40});
            blocks();
            if (records) {
                code_.byte(0x00);
                record();
                code_.byte(0x0b);
            }
        } else {  // loop { try { the body } catch { come back into it, or throw on } }
            code_.op({0x03, 0x40});
            code_.stops();
            code_.op({0x06, 0x40});
            blocks();
            code_.byte(0x00);
            handler();
            if (records)
                record();
            code_.byte(0x0b);
            code_.byte(0x00);
            code_.byte(0x0b);
        }
        code_.byte(0x00);  // no way falls out of the end
        code_.byte(0x0b);
        if (!why_.empty())
            return std::unexpected(ir::Problem{f_.name, f_.address, why_});
        return Body{std::move(declared_), std::move(code_), std::move(returns_),
                    std::move(caught_at_), std::move(records_)};
    }
private:
    // ── what a record holds ──

    // The slots that calls are held at, the call's first. A slot that is given one and the same
    // constant at every call that gives it anything is not in the record: it is that constant.
    void slots() {
        std::vector<const ir::Instruction*> made(f_.values.size(), nullptr);
        for (const auto& each : f_.instructions)
            for (std::uint32_t r = 0; r < each.result_count; ++r)
                made[each.result + r] = &each;
        std::map<std::int64_t, const ir::Instruction*> same;  // nullptr: nothing but none
        std::set<std::int64_t> varies;
        const auto equal = [&](const ir::Instruction& one, const ir::Instruction& other) {
            if (one.op != other.op || one.type != other.type)
                return false;
            if (one.op == Op::vector)
                return f_.wide[static_cast<std::size_t>(one.immediate)] ==
                       f_.wide[static_cast<std::size_t>(other.immediate)];
            return one.immediate == other.immediate;
        };
        for (const auto& each : f_.instructions) {
            if (each.op != Op::hold)
                continue;
            const auto slot = each.immediate;
            const auto* const value = made[f_.operands_of(each)[0]];
            auto& constant = same.try_emplace(slot, nullptr).first->second;
            if (value && value->op == Op::held && value->immediate == slot)
                continue;  // what a record gave, held again
            if (!value || (value->op != Op::constant && value->op != Op::vector))
                varies.insert(slot);
            else if (value->extra != 1) {
                if (constant && !equal(*constant, *value))
                    varies.insert(slot);
                constant = value;
            }
        }
        for (const auto& [slot, constant] : same) {
            // A call that says it keeps no record (-1) is one of several.
            if (varies.contains(slot) ||
                (slot == ir::record::site && constant && constant->immediate == -1))
                slots_.push_back(slot);
            else
                constants_[slot] = constant;
        }
        std::ranges::sort(slots_, {}, [](std::int64_t slot) {
            return std::pair{slot != ir::record::site, slot};
        });
    }

    bool fails(std::string why) {
        if (why_.empty())
            why_ = std::move(why);
        return false;
    }

    // ── the shape of the graph ──

    bool shape() {
        const auto count = f_.blocks.size();
        std::vector<bool> seen(count, false);
        std::vector<std::pair<Block, std::size_t>> way{{0, 0}};
        seen[0] = true;
        while (!way.empty()) {
            auto& [at, next] = way.back();
            const auto edges = f_.edges_of(f_.blocks[at]);
            if (next == edges.size()) {
                order_.push_back(at);
                way.pop_back();
                continue;
            }
            const auto to = edges[next++].to;
            if (!seen[to])
                seen[to] = true, way.push_back({to, 0});
        }
        std::ranges::reverse(order_);
        rank_.assign(count, kNone);
        for (std::uint32_t i = 0; i < order_.size(); ++i)
            rank_[order_[i]] = i;
        over_ = ir::dominators(f_);
        header_.assign(count, false), label_.assign(count, false), depth_.assign(count, 0);
        before_.assign(count, {});
        std::vector<std::uint32_t> forward(count, 0);
        for (const auto b : order_) {
            const auto& body = f_.blocks[b];
            for (const auto& edge : f_.edges_of(body)) {
                before_[edge.to].push_back(b);
                if (rank_[edge.to] <= rank_[b]) {
                    if (!dominates(edge.to, b))
                        return fails("a loop entered at more than one place");
                    header_[edge.to] = true;
                } else if (++forward[edge.to] >= 2) {
                    label_[edge.to] = true;
                }
                if (body.end == ir::End::choose && rank_[edge.to] > rank_[b])
                    label_[edge.to] = true;
            }
        }
        // Loop depth, for which copies are worth the most to save.
        for (const auto b : order_)
            for (const auto& edge : f_.edges_of(f_.blocks[b])) {
                if (rank_[edge.to] > rank_[b])
                    continue;
                const auto head = edge.to;
                std::vector<bool> in(count, false);
                std::vector<Block> work{b};
                in[head] = true, ++depth_[head];
                while (!work.empty()) {
                    const auto at = work.back();
                    work.pop_back();
                    if (in[at])
                        continue;
                    in[at] = true, ++depth_[at];
                    for (const auto from : before_[at])
                        work.push_back(from);
                }
            }
        children_.assign(count, {});
        for (const auto b : order_ | std::views::drop(1))
            if (label_[b])
                children_[over_[b]].push_back(b);
        for (auto& list : children_)
            std::sort(list.data(), list.data() + list.size(),
                      [&](Block a, Block b) { return rank_[a] > rank_[b]; });
        return true;
    }

    bool dominates(Block one, Block other) const {
        while (other != 0 && other != one)
            other = over_[other];
        return other == one;
    }

    // ── uses ──

    struct Where {
        Block block{kNone};
        std::uint32_t place{
            0};  // the instruction's number in its block; the count of them for the block's end
    };

    void uses() {
        const auto values = f_.values.size();
        uses_.assign(values, 0), used_at_.assign(values, {}), defined_.assign(values, {}),
            made_.assign(values, nullptr);
        for (const auto b : order_) {
            const auto& body = f_.blocks[b];
            for (std::uint32_t i = 0; i < body.parameter_count; ++i)
                defined_[body.parameter + i] = {b, 0};
            const auto instructions = f_.instructions_of(body);
            for (std::uint32_t i = 0; i < instructions.size(); ++i) {
                const auto& each = instructions[i];
                for (std::uint32_t r = 0; r < each.result_count; ++r)
                    defined_[each.result + r] = {b, i}, made_[each.result + r] = &each;
                for (const auto value : f_.operands_of(each))
                    use(value, {b, i});
            }
            const auto end = static_cast<std::uint32_t>(instructions.size());
            if (body.on != kNone)
                use(body.on, {b, end});
            for (const auto value : f_.operands_of(body))
                use(value, {b, end});
        }
        // Parameters nothing uses take nothing: an edge's argument to one is not a use.
        std::vector<bool> used(values, false);
        for (std::size_t v = 0; v < values; ++v)
            used[v] = uses_[v] != 0;
        for (bool changed = true; changed;) {
            changed = false;
            for (const auto b : order_)
                for (const auto& edge : f_.edges_of(f_.blocks[b])) {
                    const auto& to = f_.blocks[edge.to];
                    const auto arguments = f_.arguments_of(edge);
                    for (std::uint32_t i = 0; i < to.parameter_count; ++i)
                        if (used[to.parameter + i] && !used[arguments[i]])
                            used[arguments[i]] = true, changed = true;
                }
        }
        live_param_.assign(values, false);
        for (const auto b : order_) {
            const auto end = f_.blocks[b].instruction_count;
            for (const auto& edge : f_.edges_of(f_.blocks[b])) {
                const auto& to = f_.blocks[edge.to];
                const auto arguments = f_.arguments_of(edge);
                for (std::uint32_t i = 0; i < to.parameter_count; ++i)
                    if (used[to.parameter + i]) {
                        live_param_[to.parameter + i] = true;
                        use(arguments[i], {b, end});
                        if (f_.blocks[b].end != ir::End::jump)
                            conditional_use_.insert(arguments[i]);
                    }
            }
        }
    }
    void use(Value value, Where where) {
        ++uses_[value];
        used_at_[value] = where;
    }

    // ── what is written where it is used ──

    void inline_values() {
        const auto values = f_.values.size();
        inlined_.assign(values, false), constant_.assign(values, false);
        root_.assign(f_.instructions.size(), 0);
        for (const auto b : order_) {
            const auto& body = f_.blocks[b];
            const auto instructions = f_.instructions_of(body);
            const auto first = body.instruction_first;
            // The writes before each place: a read may move past none of them.
            // and the calls before it.
            std::vector<std::uint32_t> writes(instructions.size() + 1, 0),
                touches(instructions.size() + 1, 0), calls(instructions.size() + 1, 0);
            for (std::size_t i = 0; i < instructions.size(); ++i) {
                writes[i + 1] = writes[i] + ir::writes_state(instructions[i].op);
                touches[i + 1] = touches[i] + (ir::writes_state(instructions[i].op) ||
                                               ir::reads_state(instructions[i].op));
                calls[i + 1] = calls[i] + (instructions[i].op == Op::call ||
                                           instructions[i].op == Op::call_indirect);
            }
            for (std::size_t i = instructions.size(); i-- > 0;) {
                const auto& each = instructions[i];
                root_[first + i] = static_cast<std::uint32_t>(i);
                if (each.result_count != 1)
                    continue;
                const auto value = each.result;
                if (each.op == Op::constant || each.op == Op::place ||
                    (each.op == Op::vector && uses_[value] <= 1)) {
                    constant_[value] = true;
                    continue;
                }
                if (uses_[value] != 1 || used_at_[value].block != b || each.op == Op::vector)
                    continue;
                const auto at = used_at_[value].place;
                const auto target = at < instructions.size()
                                        ? root_[first + at]
                                        : static_cast<std::uint32_t>(instructions.size());
                if (ir::is_pure(each.op)) {
                    // Written where it is used, a value is worked out there from its operands,
                    // which then live that long. Past a call that costs where they are more than
                    // the one value: two or more that are not constants.
                    if (calls[target] != calls[i + 1] &&
                        std::ranges::count_if(f_.operands_of(each), [&](Value operand) {
                            return !rewritten(operand);
                        }) > 1)
                        continue;
                } else {
                    if (ir::reads_state(each.op) && !ir::writes_state(each.op)) {
                        if (writes[target] - writes[i + 1] != 0)
                            continue;
                    } else {
                        if (touches[target] - touches[i + 1] != 0 ||
                            conditional_use_.contains(value))
                            continue;
                    }
                }
                inlined_[value] = true;
                root_[first + i] = target;
            }
        }
    }
    // Whether a value is a constant, which is written again wherever it is used.
    bool rewritten(Value value) const {
        const auto* const made = made_[value];
        return made && (made->op == Op::constant || made->op == Op::place ||
                        (made->op == Op::vector && uses_[value] <= 1));
    }
    // Whether its bits are known here: an address of a placed image is written again as a constant
    // is, and is not one.
    bool known(Value value) const {
        return constant_[value] && made_[value]->op == Op::constant;
    }
    bool needs_local(Value value) const {
        return !inlined_[value] && !constant_[value] && (uses_[value] > 0 || (live_param_[value]));
    }

    // ── locals ──

    void allocate() {
        const auto values = f_.values.size();
        const auto count = f_.blocks.size();
        start_.assign(count, 0), stop_.assign(count, 0);
        std::uint32_t clock = 0;
        for (const auto b : order_) {
            start_[b] = clock;
            stop_[b] = clock + 1 + f_.blocks[b].instruction_count;
            clock = stop_[b] +
                    1;  // so that what stays alive from one block into the next is one stretch
        }
        // Where each value with a local is alive: from where it is given to each use, back along
        // the ways there.
        std::vector<std::vector<std::pair<Block, std::uint32_t>>> at(
            values);  // the uses: block and position
        for (const auto b : order_) {
            const auto& body = f_.blocks[b];
            const auto instructions = f_.instructions_of(body);
            const auto position = [&](std::uint32_t place) { return start_[b] + 1 + place; };
            const auto operand = [&](Value value, std::uint32_t place) {
                if (needs_local(value))
                    at[value].push_back({b, position(place)});
            };
            for (std::uint32_t i = 0; i < instructions.size(); ++i)
                for (const auto value : f_.operands_of(instructions[i]))
                    operand(value, root_[body.instruction_first + i]);
            const auto end = static_cast<std::uint32_t>(instructions.size());
            if (body.on != kNone)
                operand(body.on, end);
            for (const auto value : f_.operands_of(body))
                operand(value, end);
            for (const auto& edge : f_.edges_of(body)) {
                const auto& to = f_.blocks[edge.to];
                const auto arguments = f_.arguments_of(edge);
                for (std::uint32_t i = 0; i < to.parameter_count; ++i)
                    if (live_param_[to.parameter + i])
                        operand(arguments[i], end);
            }
        }
        ranges_.assign(values, {});
        std::vector<std::uint32_t> marked(count, 0);
        std::uint32_t mark = 0;
        std::vector<Block> work;
        for (Value v = 0; v < values; ++v) {
            if (!needs_local(v))
                continue;
            const auto home = defined_[v].block;
            if (home == kNone)
                continue;
            const auto* const made = made_[v];
            const auto given = made ? start_[home] + 1 + defined_[v].place : start_[home];
            auto& ranges = ranges_[v];
            ranges.push_back({given, given + 1});
            ++mark;
            work.clear();
            for (const auto& [b, position] : at[v]) {
                if (b == home && position >= given)
                    ranges.push_back({given, position});
                else {
                    ranges.push_back({start_[b], position});
                    for (const auto from : before_[b])
                        work.push_back(from);
                }
            }
            while (!work.empty()) {
                const auto q = work.back();
                work.pop_back();
                if (marked[q] == mark)
                    continue;
                marked[q] = mark;
                if (q == home) {
                    ranges.push_back({given, stop_[q] + 1});
                } else {
                    ranges.push_back({start_[q], stop_[q] + 1});
                    for (const auto from : before_[q])
                        work.push_back(from);
                }
            }
            tidy(ranges);
        }

        // Parameters and what they are given share a local where they are not alive together;
        // loops' copies first.
        std::vector<Value> parent(values);
        std::iota(parent.begin(), parent.end(), 0u);
        const auto find = [&](Value v) {
            while (parent[v] != v)
                v = parent[v] = parent[parent[v]];
            return v;
        };
        const auto& first = f_.blocks[0];
        const auto params = first.parameter_count;
        std::vector<std::uint32_t> fixed(values, kNone);
        for (std::uint32_t i = 0; i < params; ++i)
            fixed[first.parameter + i] = i;
        struct Copy {
            std::uint32_t weight;
            Value to, from;
        };
        std::vector<Copy> copies;
        for (const auto b : order_)
            for (const auto& edge : f_.edges_of(f_.blocks[b])) {
                const auto& to = f_.blocks[edge.to];
                const auto arguments = f_.arguments_of(edge);
                for (std::uint32_t i = 0; i < to.parameter_count; ++i) {
                    const auto parameter = to.parameter + i;
                    if (live_param_[parameter] && needs_local(parameter) &&
                        needs_local(arguments[i]))
                        copies.push_back(
                            {std::min(depth_[b], depth_[edge.to]), parameter, arguments[i]});
                }
            }
        std::ranges::stable_sort(copies.data(), copies.data() + copies.size(), std::greater{},
                                 &Copy::weight);
        Ranges spare;

        // What a record holds has a local of its own for each slot: the class of the values that
        // are held there, as far as they are not alive together. What the class holds is where the
        // record takes it from, and a value of it needs no copy at a call. Positions `[from, to)`
        // are those at which a slot must hold the value given there, to the call it is held for.
        struct Required {
            std::uint32_t from, to;
            Value of;  // kNone: a constant, which no value shares
        };
        struct Slot {
            Type type{Type::i64};
            std::vector<Required> required;  // in the order of the positions, which do not meet
            std::vector<Value> values;       // that may join, the likeliest first
            Value of{kNone};                 // its class
            std::map<std::uint32_t, std::uint32_t> busy;  // where its class is alive: from → to
            std::uint64_t uses{0};
        };
        std::vector<Slot> slots(slots_.size());
        std::vector<std::vector<std::pair<std::uint32_t, Required>>> wants(
            slots_.empty() ? 0 : values);  // of a class: the places it is held at, by slot
        for (const auto b : order_) {
            const auto instructions = f_.instructions_of(f_.blocks[b]);
            std::size_t call = 0;
            for (std::size_t i = 0; i < instructions.size(); ++i) {
                const auto& each = instructions[i];
                if (each.op == Op::held && place_of(each.immediate) < slots_.size())
                    slots[place_of(each.immediate)].values.push_back(each.result);
                if (each.op != Op::hold)
                    continue;
                for (call = std::max(call, i); call < instructions.size() &&
                                               instructions[call].op != Op::call &&
                                               instructions[call].op != Op::call_indirect;)
                    ++call;
                const auto value = f_.operands_of(each)[0];
                const auto place = place_of(each.immediate);
                if (place == slots_.size())
                    continue;
                const Required made{start_[b] + 1 + static_cast<std::uint32_t>(i),
                                    start_[b] + 2 + static_cast<std::uint32_t>(call),
                                    needs_local(value) ? value : kNone};
                auto& slot = slots[place];
                slot.type = f_.values[value], ++slot.uses;
                slot.required.push_back(made);
                if (needs_local(value)) {
                    slot.values.push_back(value);
                    wants[value].push_back({place, made});
                }
            }
        }
        for (auto& slot : slots)
            std::ranges::sort(slot.required, {}, &Required::from);
        std::vector<std::uint32_t> slot_of(slots_.empty() ? 0 : values, kNone);  // of a class
        const auto slot_at = [&](Value c) { return slots_.empty() ? kNone : slot_of[c]; };
        // Whether anything of `[from, to)` is taken in `busy`.
        const auto overlaps = [](const std::map<std::uint32_t, std::uint32_t>& busy,
                                 std::uint32_t from, std::uint32_t to) {
            const auto after = busy.lower_bound(from);
            return (after != busy.end() && after->first < to) ||
                   (after != busy.begin() && std::prev(after)->second > from);
        };
        // Whether the class `c` may be where the slot `place` is taken from: the two are not alive
        // together, and neither is alive where the slot is given the other.
        const auto fits = [&](std::uint32_t place, Value c) {
            const auto& slot = slots[place];
            if (fixed[c] != kNone || f_.values[c] != slot.type)
                return false;
            for (const auto& [from, to] : ranges_[c]) {
                if (overlaps(slot.busy, from, to))
                    return false;
                for (auto it = std::ranges::upper_bound(slot.required, from, {}, &Required::to);
                     it != slot.required.end() && it->from < to; ++it)
                    if (it->of == kNone || find(it->of) != c)
                        return false;
            }
            return std::ranges::none_of(wants[c], [&](const auto& each) {
                return each.first == place && overlaps(slot.busy, each.second.from, each.second.to);
            });
        };
        // `c` into the class of the slot `place`.
        const auto take_in = [&](std::uint32_t place, Value c) {
            auto& slot = slots[place];
            for (const auto& [from, to] : ranges_[c])
                slot.busy[from] = to;
            Ranges{}.swap(ranges_[c]);
            if (slot.of == kNone)
                slot.of = c, slot_of[c] = place;
            else
                parent[c] = slot.of;
            std::vector<std::pair<std::uint32_t, Required>>{}.swap(wants[c]);
        };
        for (std::uint32_t place = 0; place < slots.size(); ++place)
            for (const auto value : slots[place].values) {
                if (!needs_local(value))
                    continue;
                if (const auto c = find(value); slot_at(c) == kNone && fits(place, c))
                    take_in(place, c);
            }
        for (const auto& copy : copies) {
            auto a = find(copy.to), b = find(copy.from);
            if (a == b || f_.values[a] != f_.values[b] || (fixed[a] != kNone && fixed[b] != kNone))
                continue;
            if (slot_at(b) != kNone)
                std::swap(a, b);
            if (slot_at(a) != kNone) {
                if (slot_at(b) == kNone && fits(slot_at(a), b))
                    take_in(slot_at(a), b);
                continue;
            }
            if (meets(ranges_[a], ranges_[b]))
                continue;
            parent[b] = a;
            add(ranges_[a], ranges_[b], spare);
            Ranges{}.swap(ranges_[b]);
            if (fixed[b] != kNone)
                fixed[a] = fixed[b];
            if (!slots_.empty()) {  // the longer list stays
                if (wants[a].size() < wants[b].size())
                    wants[a].swap(wants[b]);
                wants[a].insert(wants[a].end(), wants[b].begin(), wants[b].end());
                std::vector<std::pair<std::uint32_t, Required>>{}.swap(wants[b]);
            }
        }
        for (const auto& slot : slots)
            if (slot.of != kNone) {
                ranges_[slot.of].assign(slot.busy.begin(), slot.busy.end());
                tidy(ranges_[slot.of]);
            }

        // The classes get locals, the first that is free of the right type; the function's
        // parameters keep theirs.
        struct Local {
            Type type;
            std::map<std::uint32_t, std::uint32_t> busy;  // from → to
            std::uint64_t uses{0};
        };
        std::vector<Local> locals;
        for (std::uint32_t i = 0; i < params; ++i)
            locals.push_back({f_.values[first.parameter + i], {}, 0});
        std::vector<std::uint32_t> local_of_class(values, kNone);
        std::vector<Value> classes;
        for (Value v = 0; v < values; ++v)
            if (needs_local(v) && find(v) == v)
                classes.push_back(v);
        std::sort(classes.data(), classes.data() + classes.size(), [&](Value a, Value b) {
            const auto x = ranges_[a].empty() ? 0u : ranges_[a].front().first,
                       y = ranges_[b].empty() ? 0u : ranges_[b].front().first;
            return x != y ? x < y : a < b;
        });
        const auto free = [&](const Local& local, const Ranges& ranges) {
            for (const auto& [from, to] : ranges) {
                auto after = local.busy.lower_bound(from);
                if (after != local.busy.end() && after->first < to)
                    return false;
                if (after != local.busy.begin() && std::prev(after)->second > from)
                    return false;
            }
            return true;
        };
        const auto take = [&](std::uint32_t index, const Ranges& ranges) {
            for (const auto& [from, to] : ranges)
                locals[index].busy[from] = to;
        };
        for (const auto v : classes)
            if (fixed[v] != kNone)
                local_of_class[v] = fixed[v], take(fixed[v], ranges_[v]);
        std::array<std::vector<std::uint32_t>, 6> by_type;
        for (std::uint32_t i = 0; i < params; ++i)
            by_type[static_cast<std::size_t>(locals[i].type)].push_back(i);
        slot_local_.clear();
        for (auto& slot : slots) {
            const auto index = static_cast<std::uint32_t>(locals.size());
            locals.push_back({slot.type, {}, slot.uses});
            by_type[static_cast<std::size_t>(slot.type)].push_back(index);
            Ranges busy;
            for (const auto& each : slot.required)
                busy.push_back({each.from, each.to});
            tidy(busy);
            if (slot.of != kNone) {
                add(busy, ranges_[slot.of], spare);
                local_of_class[slot.of] = index;
            }
            take(index, busy);
            slot_local_.push_back(index);
        }
        for (const auto v : classes) {
            if (local_of_class[v] != kNone)
                continue;
            auto& candidates = by_type[static_cast<std::size_t>(f_.values[v])];
            std::uint32_t chosen = kNone;
            for (const auto index : candidates)
                if (free(locals[index], ranges_[v])) {
                    chosen = index;
                    break;
                }
            if (chosen == kNone) {
                chosen = static_cast<std::uint32_t>(locals.size());
                locals.push_back({f_.values[v], {}, 0});
                candidates.push_back(chosen);
            }
            local_of_class[v] = chosen;
            take(chosen, ranges_[v]);
        }
        local_.assign(values, kNone);
        for (Value v = 0; v < values; ++v) {
            if (!needs_local(v))
                continue;
            local_[v] = local_of_class[find(v)];
            locals[local_[v]].uses += uses_[v] + 1;
        }
        // The most used get the lowest numbers, after the parameters.
        std::vector<std::uint32_t> order(locals.size() - params);
        std::iota(order.begin(), order.end(), params);
        std::ranges::stable_sort(order.data(), order.data() + order.size(), std::greater{},
                                 [&](std::uint32_t i) { return locals[i].uses; });
        std::vector<std::uint32_t> renumbered(locals.size());
        for (std::uint32_t i = 0; i < params; ++i)
            renumbered[i] = i;
        declared_.clear();
        for (std::uint32_t i = 0; i < order.size(); ++i) {
            renumbered[order[i]] = params + i;
            declared_.push_back(locals[order[i]].type);
        }
        for (auto& index : local_)
            if (index != kNone)
                index = renumbered[index];
        for (auto& index : slot_local_)
            index = renumbered[index];
        // The lower half of a wide product is put aside while the upper is kept.
        if (features_.wide_arithmetic &&
            std::ranges::any_of(f_.instructions, [](const ir::Instruction& each) {
                return each.op == Op::mul_high_s || each.op == Op::mul_high_u;
            })) {
            scratch_ = params + static_cast<std::uint32_t>(declared_.size());
            declared_.push_back(Type::i64);
        }
        // The variables that stay variables have locals of their own, and a function that can be
        // come back into, the ones its handler and its dispatch go by.
        const auto own = [&](Type type) {
            declared_.push_back(type);
            return params + static_cast<std::uint32_t>(declared_.size()) - 1;
        };
        variable_.assign(f_.locals.size(), kNone);
        for (const auto l : f_.kept)
            variable_[l] = own(f_.locals[l]);
        if (!f_.resumes.empty()) {
            resume_ = own(Type::i32), entry_ = own(Type::i64), caught_ = own(Type::i64),
            own(Type::i64);
            address_ = own(Type::i64), below_ = own(Type::i64);
        }
        if (!f_.entries.empty() && !f_.resumes.empty())
            unwound_ = own(Type::i64), cursor_ = own(Type::i64), place_ = own(Type::i32);
    }

    // What a `leave.to` thrown below brings here: taken up where it is for this activation, else
    // thrown on.
    void handler() {
        set_end_ = std::string::npos;  // what stands before is reached from elsewhere too
        code_.op({0x07, 0x00});        // catch, of the module's one tag: address, sp, x0, x1
        set_local(caught_ + 1), set_local(caught_), set_local(below_), set_local(address_);
        caught_at_.push_back(code_.bytes.size());
        set_end_ = std::string::npos;
        get_local(below_), get_local(entry_);
        code_.byte(0x54);  // below what this activation was entered with
        code_.op({0x04, 0x40});
        for (std::size_t k = 0; k < f_.resumes.size(); ++k) {
            get_local(address_);
            code_.address_wide(f_.resumes[k], indices_.placed);
            code_.byte(0x51);
            code_.op({0x04, 0x40});
            code_.byte(0x41), code_.s(static_cast<std::int32_t>(k + 1));
            set_local(resume_);
            set_end_ = std::string::npos;
            code_.op({0x0c, 3});  // to the loop, past the two ifs and the try
            code_.byte(0x0b);
        }
        code_.byte(0x0b);
        get_local(address_), get_local(below_), get_local(caught_), get_local(caught_ + 1);
        code_.op({0x08, 0x00});
    }

    // ── records ──

    // A record: the address of the function and the size of the record; where the function can be
    // come back into, how far its addresses go from the first and the stack pointer it was entered
    // with; then what it holds, eight bytes a slot.
    std::uint32_t header() const {
        return f_.resumes.empty() ? 8 : 24;
    }
    std::uint32_t place_of(std::int64_t slot) const {
        return static_cast<std::uint32_t>(std::ranges::find(slots_, slot) - slots_.begin());
    }
    void held_value(std::uint32_t place) {
        get_local(slot_local_[place]);
        if (declared_[slot_local_[place] - f_.blocks[0].parameter_count] == Type::v128)
            simd(29), code_.byte(0);  // i64x2.extract_lane 0
    }

    // What a `copy` passing takes: the record written below those of the activations above, but by
    // one whose call did not come back to it (the site, the first slot, -1).
    void record() {
        set_end_ = std::string::npos;
        code_.op({0x07, 0x01});  // catch, of the second tag: where the last record is
        const auto count = static_cast<std::uint32_t>(slots_.size());
        const auto size = header() + 8 * count;
        const bool with_site = count && slots_.front() == ir::record::site;
        if (f_.resumes.empty()) {  // by a function of the module, the same for every such
            code_.address(f_.address, indices_.placed);
            for (std::uint32_t i = 0; i < count; ++i)
                held_value(i);
            records_.push_back(writes_record(count, with_site));
            code_.byte(0x10), code_.u(indices_.record + records_.back());
        } else {
            set_local(unwound_);
            if (with_site) {
                held_value(0);
                code_.op({0x42, 0x7f, 0x52, 0x04, 0x40});  // if it is not -1
            }
            get_local(unwound_), code_.byte(0xa7);
            get_local(unwound_), code_.byte(0xa7), code_.byte(0x29), memarg(8, 48);
            code_.byte(0x42), code_.s(size), code_.byte(0x7d), set_local(cursor_);
            get_local(cursor_);
            code_.byte(0x37), memarg(8, 48);
            get_local(cursor_), code_.byte(0xa7), set_local(place_);
            const auto number = [&](std::uint32_t at, std::int32_t value) {
                get_local(place_);
                code_.byte(0x41), code_.s(value), code_.byte(0x36), memarg(4, at);
            };
            get_local(place_), code_.address(f_.address + 1, indices_.placed);
            code_.byte(0x36), memarg(4, 0);
            number(4, static_cast<std::int32_t>(size));
            number(8, static_cast<std::int32_t>(*std::ranges::max_element(f_.resumes) - f_.address +
                                                1));
            get_local(place_), get_local(entry_), code_.byte(0x37), memarg(8, 16);
            for (std::uint32_t i = 0; i < count; ++i)
                get_local(place_), held_value(i), code_.byte(0x37), memarg(8, header() + 8 * i);
            if (with_site)
                code_.byte(0x0b);
        }
        code_.op({0x09, 0x00});  // rethrow
    }

    // ── writing ──

    void get_local(std::uint32_t index) {
        // `local.set n; local.get n` is `local.tee n`.
        if (set_end_ == code_.bytes.size() && set_local_ == index) {
            code_.bytes[set_at_] = 0x22;
            set_end_ = std::string::npos;
            return;
        }
        code_.byte(0x20), code_.u(index);
    }
    void set_local(std::uint32_t index) {
        set_at_ = code_.bytes.size();
        code_.byte(0x21), code_.u(index);
        set_end_ = code_.bytes.size(), set_local_ = index;
    }

    void constant(const ir::Instruction& each) {
        if (each.op == Op::place)
            return code_.address_wide(static_cast<std::uint64_t>(each.immediate), indices_.placed);
        switch (each.type) {
            case Type::i32:
                code_.byte(0x41), code_.s(static_cast<std::int32_t>(each.immediate));
                break;
            case Type::i64:
                code_.byte(0x42), code_.s(each.immediate);
                break;
            case Type::f32:
            case Type::f64:
                {
                    code_.byte(each.type == Type::f32 ? 0x43 : 0x44);
                    const auto bits = static_cast<std::uint64_t>(each.immediate);
                    for (int i = 0; i < (each.type == Type::f32 ? 4 : 8); ++i)
                        code_.byte(static_cast<std::uint8_t>(bits >> (8 * i)));
                    break;
                }
            case Type::v128:
                {
                    simd(12);
                    for (const auto byte : f_.wide[static_cast<std::size_t>(each.immediate)])
                        code_.byte(byte);
                    break;
                }
            default:
                fails("a constant of no type");
                break;
        }
    }

    void value(Value v) {
        if (constant_[v])
            constant(*made_[v]);
        else if (inlined_[v])
            operation(*made_[v]);
        else if (local_[v] != kNone)
            get_local(local_[v]);
        else
            fails(std::format("%{} has nowhere to be", v));
    }

    // The value as an i32: the lower half, and where it is worked out here, worked out in 32 bits.
    void narrow(Value v) {
        if (f_.values[v] == Type::i32)
            return value(v);
        if (constant_[v]) {
            code_.address(static_cast<std::uint64_t>(made_[v]->immediate),
                          made_[v]->op == Op::place ? indices_.placed : std::nullopt);
            return;
        }
        if (inlined_[v]) {
            const auto& each = *made_[v];
            const auto operands = f_.operands_of(each);
            const auto halves = [&](std::uint8_t op) {
                narrow(operands[0]), narrow(operands[1]);
                code_.byte(op);
            };
            switch (each.op) {
                case Op::add:
                    return halves(0x6a);
                case Op::sub:
                    return halves(0x6b);
                case Op::mul:
                    return halves(0x6c);
                case Op::bit_and:
                    return halves(0x71);
                case Op::bit_or:
                    return halves(0x72);
                case Op::bit_xor:
                    return halves(0x73);
                case Op::shl:
                    if (known(operands[1]) &&
                        static_cast<std::uint64_t>(made_[operands[1]]->immediate) < 32)
                        return halves(0x74);
                    break;
                case Op::extend_u:
                case Op::extend_s:
                    if (each.immediate == 32 && f_.values[operands[0]] == Type::i32)
                        return value(operands[0]);
                    break;
                default:
                    break;
            }
        }
        value(v);
        code_.byte(0xa7);
    }

    void simd(std::uint32_t op) {
        code_.byte(0xfd), code_.u(op);
    }
    void memarg(int bytes, std::uint64_t offset) {
        code_.u(static_cast<std::uint32_t>(std::countr_zero(static_cast<unsigned>(bytes)))),
            code_.u(offset);
    }

    // The address of an access: the operand, and what of the offset wasm's cannot carry.
    std::uint64_t address(Value v, std::int64_t offset) {
        // Of an image that is placed, where it is and how far from there.
        if (constant_[v] && made_[v]->op == Op::place && indices_.placed) {
            const auto at = made_[v]->immediate + offset;
            if (made_[v]->immediate >= 0 && at >= 0 && at < 0x8000'0000ll) {
                code_.byte(0x23), code_.u(*indices_.placed), code_.byte(0xa7);
                return static_cast<std::uint64_t>(at);
            }
        }
        narrow(v);
        if (offset >= 0 && offset <= 0xffff'ffffll)
            return static_cast<std::uint64_t>(offset);
        code_.byte(0x41), code_.s(static_cast<std::int32_t>(offset));
        code_.byte(0x6a);
        return 0;
    }

    // What an integer comparison is, and the opposite one; 0 for what is none.
    static std::uint8_t comparison(Op op, bool wide, bool opposite) {
        const std::uint8_t base =
            wide ? 0x51 : 0x46;  // eq; then ne, lt_s, lt_u, gt_s, gt_u, le_s, le_u, ge_s, ge_u
        switch (op) {
            case Op::eq:
                return static_cast<std::uint8_t>(base + (opposite ? 1 : 0));
            case Op::ne:
                return static_cast<std::uint8_t>(base + (opposite ? 0 : 1));
            case Op::lt_s:
                return static_cast<std::uint8_t>(base + (opposite ? 8 : 2));
            case Op::lt_u:
                return static_cast<std::uint8_t>(base + (opposite ? 9 : 3));
            case Op::le_s:
                return static_cast<std::uint8_t>(base + (opposite ? 4 : 6));
            case Op::le_u:
                return static_cast<std::uint8_t>(base + (opposite ? 5 : 7));
            default:
                return 0;
        }
    }

    // An i32 that says whether to branch: true where `v` is not 0, or where it is, with `opposite`.
    void condition(Value v, bool opposite) {
        if (inlined_[v]) {
            const auto& each = *made_[v];
            const auto operands = f_.operands_of(each);
            if (comparison(each.op, false, false)) {
                const bool wide = f_.values[operands[0]] == Type::i64;
                const bool to_zero = known(operands[1]) && made_[operands[1]]->immediate == 0;
                if (to_zero && (each.op == Op::eq || each.op == Op::ne)) {
                    const bool wants_zero = (each.op == Op::eq) != opposite;
                    if (!wants_zero && !wide)
                        return value(operands[0]);
                    value(operands[0]);
                    if (wants_zero)
                        code_.byte(wide ? 0x50 : 0x45);
                    else
                        code_.byte(0x50), code_.byte(0x45);
                    return;
                }
                value(operands[0]), value(operands[1]);
                code_.byte(comparison(each.op, wide, opposite));
                return;
            }
        }
        value(v);
        if (opposite)
            code_.byte(0x45);
    }

    void operation(const ir::Instruction& each);

    // The values a run of `held` takes from one record, read by one call where that is shorter.
    std::size_t restore(std::span<const ir::Instruction> instructions, std::size_t from) {
        const auto record = f_.operands_of(instructions[from])[0];
        std::vector<Value> at(slots_.size(), kNone);  // by the place in the record
        std::vector<const ir::Instruction*> others;
        auto to = from;
        for (; to < instructions.size(); ++to) {
            const auto& each = instructions[to];
            if (each.op != Op::held || f_.operands_of(each)[0] != record)
                break;
            const auto place = place_of(each.immediate);
            if (inlined_[each.result] || constant_[each.result])
                continue;
            if (place == slots_.size() || at[place] != kNone)
                others.push_back(&each);
            else
                at[place] = each.result;
        }
        std::uint32_t most = 0, read = 0;  // the places to be read, and up to which
        for (std::uint32_t place = 0; place < at.size(); ++place)
            if (at[place] != kNone)
                most = place + 1, ++read;
        if (read < 2 || 2 * most + 6 > 8 * read) {
            for (auto i = from; i < to; ++i)
                statement(instructions[i]);
            return std::max(to, from + 1);
        }
        value(record);
        records_.push_back(reads_record(most));
        code_.byte(0x10), code_.u(indices_.record + records_.back());
        for (auto place = most; place-- > 0;) {
            const auto v = at[place];
            if (v == kNone || local_[v] == kNone) {
                code_.byte(0x1a);
                continue;
            }
            if (f_.values[v] == Type::v128)
                simd(18);  // i64x2.splat
            set_local(local_[v]);
        }
        for (const auto* each : others)
            statement(*each);
        return to;
    }

    void statement(const ir::Instruction& each) {
        if (each.result_count == 1 && (inlined_[each.result] || constant_[each.result]))
            return;
        operation(each);
        for (std::uint32_t r = each.result_count; r-- > 0;) {
            const auto v = each.result + r;
            if (local_[v] != kNone)
                set_local(local_[v]);
            else
                code_.byte(0x1a);
        }
    }

    // ── structure ──

    struct Frame {
        enum Kind : std::uint8_t { block, loop, within_if, trampoline } kind;
        Block target;
    };

    // What is written once what is being written is done. It is a list, and no calls within calls:
    // a function may be thousands of blocks deep, and the stack of a thread is not.
    struct Step {
        enum Kind : std::uint8_t { tree, otherwise, close } kind;
        Block block{kNone};
    };

    // All blocks, each within those that lead to it.
    void blocks() {
        steps_.push_back({Step::tree, 0});
        while (!steps_.empty()) {
            const Step step = steps_.back();
            steps_.pop_back();
            switch (step.kind) {
                case Step::tree:
                    tree(step.block);
                    break;
                case Step::otherwise:
                    {
                        const auto& edge = f_.edges_of(f_.blocks[step.block])[1];
                        code_.byte(0x05);
                        copies(edge);
                        go(step.block, edge.to, false);
                        break;
                    }
                case Step::close:
                    close();
                    break;
            }
        }
    }
    void open(std::uint8_t what, Frame frame) {
        code_.op({what, 0x40});
        frames_.push_back(frame);
    }
    void close() {
        frames_.pop_back();
        code_.byte(0x0b);
    }

    // A block, within one that is open for each child that is gone to by a branch; the child
    // follows where that one closes.
    void tree(Block x) {
        if (header_[x]) {
            open(0x03, {Frame::loop, x});
            if (!std::ranges::contains(f_.instructions_of(f_.blocks[x]), Op::hear,
                                       &ir::Instruction::op))
                code_.stops();
            steps_.push_back({Step::close});
        }
        for (const Block child : children_[x]) {
            open(0x02, {Frame::block, child});
            steps_.push_back({Step::tree, child});
            steps_.push_back({Step::close});
        }
        const auto instructions = f_.instructions_of(f_.blocks[x]);
        for (std::size_t i = 0; i < instructions.size();)
            if (instructions[i].op == Op::held && f_.resumes.empty())
                i = restore(instructions, i);
            else
                statement(instructions[i++]);
        finish(x);
    }

    bool backward(Block from, Block to) const {
        return rank_[to] <= rank_[from];
    }
    bool jumps(Block from, Block to) const {
        return backward(from, to) || label_[to];
    }  // by a branch, not by writing it here

    std::uint32_t depth_of(Block from, Block to) {
        const bool back = backward(from, to);
        for (std::size_t i = frames_.size(); i-- > 0;) {
            const auto& frame = frames_[i];
            if (frame.target == to && frame.kind == (back ? Frame::loop : Frame::block))
                return static_cast<std::uint32_t>(frames_.size() - 1 - i);
        }
        fails(std::format("no label for block {}", to));
        return 0;
    }
    // Whether falling off what is being written arrives at `to`.
    bool falls(Block from, Block to) const {
        if (backward(from, to))
            return false;
        for (std::size_t i = frames_.size(); i-- > 0;) {
            const auto& frame = frames_[i];
            if (frame.kind == Frame::block)
                return frame.target == to;
            if (frame.kind == Frame::trampoline)
                return false;
        }
        return false;
    }

    // What an edge gives the block it goes to, where that is not in its locals already.
    std::vector<std::pair<std::uint32_t, Value>> moves(const ir::Edge& edge) const {
        std::vector<std::pair<std::uint32_t, Value>> out;
        const auto& to = f_.blocks[edge.to];
        const auto arguments = f_.arguments_of(edge);
        for (std::uint32_t i = 0; i < to.parameter_count; ++i) {
            const auto parameter = to.parameter + i;
            if (!live_param_[parameter] || local_[parameter] == kNone)
                continue;
            const auto argument = arguments[i];
            if (needs_local(argument) && local_[argument] == local_[parameter])
                continue;
            // What is none (`extra` 1) is not written: the local keeps what it has, which nothing
            // may rely on.
            if (const auto* const made = made_[argument];
                made && (made->op == Op::constant || made->op == Op::vector) && made->extra == 1)
                continue;
            out.push_back({local_[parameter], argument});
        }
        return out;
    }
    void copies(const ir::Edge& edge) {
        const auto pairs = moves(edge);
        for (const auto& [local, argument] : pairs)
            value(argument);  // all read before any is written
        for (const auto& [local, argument] : pairs | std::views::reverse)
            set_local(local);
    }
    void go(Block from, Block to, bool explicit_branch) {
        if (!jumps(from, to))
            return steps_.push_back({Step::tree, to});
        if (!explicit_branch && falls(from, to))
            return;
        code_.byte(0x0c), code_.u(depth_of(from, to));
    }
    void branch_if(Block from, Block to) {
        code_.byte(0x0d), code_.u(depth_of(from, to));
    }

    void finish(Block x) {
        const auto& body = f_.blocks[x];
        const auto edges = f_.edges_of(body);
        switch (body.end) {
            case ir::End::jump:
                copies(edges[0]);
                go(x, edges[0].to, false);
                break;
            case ir::End::give:
                for (const auto v : f_.operands_of(body))
                    value(v);
                returns_.push_back(code_.bytes.size());
                code_.byte(0x0f);
                break;
            case ir::End::trap:
                code_.byte(0x00);
                break;
            case ir::End::branch:
                {
                    const auto &then = edges[0], &otherwise = edges[1];
                    const bool then_jumps = jumps(x, then.to), else_jumps = jumps(x, otherwise.to);
                    const bool then_moves = !moves(then).empty(),
                               else_moves = !moves(otherwise).empty();
                    if (then_jumps && !then_moves) {
                        condition(body.on, false);
                        branch_if(x, then.to);
                        copies(otherwise);
                        go(x, otherwise.to, false);
                    } else if (else_jumps && !else_moves) {
                        condition(body.on, true);
                        branch_if(x, otherwise.to);
                        copies(then);
                        go(x, then.to, false);
                    } else if (then_jumps) {
                        condition(body.on, false);
                        open(0x04, {Frame::within_if, kNone});
                        copies(then);
                        go(x, then.to, true);
                        close();
                        copies(otherwise);
                        go(x, otherwise.to, false);
                    } else if (else_jumps) {
                        condition(body.on, true);
                        open(0x04, {Frame::within_if, kNone});
                        copies(otherwise);
                        go(x, otherwise.to, true);
                        close();
                        copies(then);
                        go(x, then.to, false);
                    } else {
                        condition(body.on, false);
                        open(0x04, {Frame::within_if, kNone});
                        copies(then);
                        steps_.push_back({Step::close});
                        steps_.push_back({Step::otherwise, x});
                        go(x, then.to, false);
                    }
                    break;
                }
            case ir::End::choose:
                {
                    // Edges that have something to copy go by a block of their own, that copies and
                    // branches on.
                    std::vector<const ir::Edge*> ways;
                    std::vector<std::uint32_t> way_of(edges.size(), kNone);
                    for (std::size_t i = 0; i < edges.size(); ++i) {
                        if (moves(edges[i]).empty())
                            continue;
                        for (std::uint32_t w = 0; w < ways.size(); ++w)
                            if (ways[w]->to == edges[i].to &&
                                std::ranges::equal(f_.arguments_of(*ways[w]),
                                                   f_.arguments_of(edges[i])))
                                way_of[i] = w;
                        if (way_of[i] == kNone)
                            way_of[i] = static_cast<std::uint32_t>(ways.size()),
                            ways.push_back(&edges[i]);
                    }
                    for (std::size_t w = ways.size(); w-- > 0;) {
                        code_.op({0x02, 0x40});
                        frames_.push_back({Frame::trampoline, static_cast<Block>(w)});
                    }
                    value(body.on);
                    code_.byte(0x0e);
                    code_.u(edges.size() - 1);
                    for (std::size_t i = 0; i < edges.size(); ++i) {
                        if (way_of[i] != kNone)
                            code_.u(way_of[i]);
                        else
                            code_.u(depth_of(x, edges[i].to));
                    }
                    for (std::uint32_t w = 0; w < ways.size(); ++w) {
                        frames_.pop_back();
                        code_.byte(0x0b);
                        copies(*ways[w]);
                        code_.byte(0x0c), code_.u(depth_of(x, ways[w]->to));
                    }
                    break;
                }
            default:
                fails("a block that does not end");
                break;
        }
    }

    const ir::Module& program_;
    const ir::Function& f_;
    const Indices& indices_;
    const Features& features_;
    const std::function<std::uint32_t(const ir::Signature&)>& type_of_;
    std::string why_;

    std::vector<Block> order_, over_;
    std::vector<std::uint32_t> rank_, depth_;
    std::vector<bool> header_, label_;
    std::vector<std::vector<Block>> before_, children_;

    std::vector<std::uint32_t> uses_;
    std::vector<Where> used_at_, defined_;
    std::vector<const ir::Instruction*> made_;
    std::vector<bool> live_param_;
    std::unordered_set<Value> conditional_use_;
    std::vector<bool> inlined_, constant_;
    std::vector<std::uint32_t> root_;
    std::vector<std::uint32_t> start_, stop_;
    std::vector<Ranges> ranges_;
    std::vector<std::uint32_t> local_;
    std::vector<Type> declared_;
    std::uint32_t scratch_{0};
    std::vector<std::uint32_t> variable_;  // the local of each variable kept
    std::uint32_t resume_{0}, entry_{0}, caught_{0}, address_{0}, below_{0};
    std::uint32_t unwound_{0}, cursor_{0}, place_{0};
    std::vector<std::int64_t> slots_;        // what the record holds, in order; the site first
    std::vector<std::uint32_t> slot_local_;  // and the local of each
    std::map<std::int64_t, const ir::Instruction*> constants_;  // and the slots it need not

    Code code_;
    std::vector<std::size_t> returns_,
        caught_at_;  // where `return`s stand, and where a catch has taken what it caught
    std::vector<std::uint32_t> records_;
    std::vector<Frame> frames_;
    std::vector<Step> steps_;
    std::size_t set_at_{0}, set_end_{std::string::npos};  // of the last `local.set` written
    std::uint32_t set_local_{0};
};

void Writer::operation(const ir::Instruction& each) {
    const auto operands = f_.operands_of(each);
    const auto type = each.type;
    const bool wide = type == Type::i64;
    const int lane = each.extra, column = lane_column(lane ? lane : 1);
    const auto all = [&] {
        for (const auto v : operands)
            value(v);
    };
    const auto integer = [&](std::uint8_t i32_op, std::uint8_t i64_op) {
        all();
        code_.byte(wide ? i64_op : i32_op);
    };
    const auto vector_op = [&](std::array<std::uint32_t, 4> ops) {
        all();
        if (!ops[static_cast<std::size_t>(column)])
            fails(std::format("no lanes of {} bytes for {}", lane, ir::name_of(each.op)));
        simd(ops[static_cast<std::size_t>(column)]);
    };
    // Scalar floating point by type, or in lanes.
    const auto floating = [&](std::uint8_t f32_op, std::uint8_t f64_op, std::uint32_t f32x4,
                              std::uint32_t f64x2) {
        all();
        if (type == Type::v128)
            simd(lane == 4 ? f32x4 : f64x2);
        else
            code_.byte(type == Type::f32 ? f32_op : f64_op);
    };
    switch (each.op) {
        case Op::constant:
        case Op::place:
            constant(each);
            break;
        case Op::vector:
            constant(each);
            break;
        case Op::add:
            integer(0x6a, 0x7c);
            break;
        case Op::sub:
            integer(0x6b, 0x7d);
            break;
        case Op::mul:
            integer(0x6c, 0x7e);
            break;
        case Op::div_s:
            integer(0x6d, 0x7f);
            break;
        case Op::div_u:
            integer(0x6e, 0x80);
            break;
        case Op::bit_and:
            integer(0x71, 0x83);
            break;
        case Op::bit_or:
            integer(0x72, 0x84);
            break;
        case Op::bit_xor:
            integer(0x73, 0x85);
            break;
        case Op::shl:
            integer(0x74, 0x86);
            break;
        case Op::shr_s:
            integer(0x75, 0x87);
            break;
        case Op::shr_u:
            integer(0x76, 0x88);
            break;
        case Op::rotr:
            integer(0x78, 0x8a);
            break;
        case Op::mul_high_s:
        case Op::mul_high_u:  // with wide arithmetic: the product in two halves, the upper kept
            all();
            code_.byte(0xfc), code_.u(each.op == Op::mul_high_s ? 21 : 22);
            // The upper half is on top: keep it.
            code_.byte(0x21), code_.u(scratch_);
            code_.byte(0x1a);
            code_.byte(0x20), code_.u(scratch_);
            break;
        case Op::clz:
            integer(0x67, 0x79);
            break;
        case Op::ctz:
            integer(0x68, 0x7a);
            break;
        case Op::popcount:
            integer(0x69, 0x7b);
            break;
        case Op::extend_s:
        case Op::extend_u:
            {
                const bool by_sign = each.op == Op::extend_s;
                const auto from = static_cast<int>(each.immediate);
                const bool wide = type == Type::i64,
                           narrow_source = f_.values[operands[0]] == Type::i32;
                // In the width of the source, or of the result where the source is as wide: the
                // bits above `from` made those of the sign, or 0. A width wasm has an instruction
                // for takes that one.
                const bool in_narrow = narrow_source && from <= 32;
                value(operands[0]);
                if (!in_narrow && !wide)
                    code_.byte(0xa7);  // a wider source, for a narrow result
                const bool small = in_narrow || !wide;
                const int width = small ? 32 : 64;
                if (from < width) {
                    if (by_sign && (from == 8 || from == 16 || (from == 32 && !small))) {
                        code_.byte(small        ? (from == 8 ? 0xc0 : 0xc1)
                                   : from == 8  ? 0xc2
                                   : from == 16 ? 0xc3
                                                : 0xc4);
                    } else if (by_sign) {
                        for (const std::uint8_t op : {small ? 0x74 : 0x86, small ? 0x75 : 0x87}) {
                            code_.byte(small ? 0x41 : 0x42), code_.s(width - from);
                            code_.byte(op);
                        }
                    } else {
                        const auto mask = (std::uint64_t{1} << from) - 1;
                        if (small)
                            code_.byte(0x41), code_.s(static_cast<std::int32_t>(mask)),
                                code_.byte(0x71);
                        else
                            code_.byte(0x42), code_.s(static_cast<std::int64_t>(mask)),
                                code_.byte(0x83);
                    }
                }
                if (wide && small)
                    code_.byte(by_sign ? 0xac : 0xad);
                break;
            }
        case Op::trunc:
            narrow(operands[0]);
            break;
        case Op::eq:
        case Op::ne:
        case Op::lt_s:
        case Op::lt_u:
        case Op::le_s:
        case Op::le_u:
            {
                const bool of_wide = f_.values[operands[0]] == Type::i64;
                if (each.op == Op::eq && known(operands[1]) && made_[operands[1]]->immediate == 0) {
                    value(operands[0]);
                    code_.byte(of_wide ? 0x50 : 0x45);
                    break;
                }
                all();
                code_.byte(comparison(each.op, of_wide, false));
                break;
            }
        case Op::select:
            value(operands[1]), value(operands[2]), condition(operands[0], false);
            code_.byte(0x1b);
            break;
        case Op::load:
        case Op::load_s:
            {
                const auto offset = address(operands[0], each.immediate);
                const bool by_sign = each.op == Op::load_s;
                if (type == Type::v128) {
                    if (lane == 16)
                        simd(0), memarg(16, offset);
                    else if (lane == 8)
                        simd(93), memarg(8, offset);
                    else if (lane == 4)
                        simd(92), memarg(4, offset);
                    else {
                        simd(12);
                        for (int i = 0; i < 16; ++i)
                            code_.byte(0);
                        simd(lane == 2 ? 85 : 84), memarg(lane, offset), code_.byte(0);
                    }
                    break;
                }
                std::uint8_t op = 0;
                if (type == Type::i32)
                    op = lane == 4   ? 0x28
                         : lane == 2 ? (by_sign ? 0x2e : 0x2f)
                                     : (by_sign ? 0x2c : 0x2d);
                else if (type == Type::i64)
                    op = lane == 8   ? 0x29
                         : lane == 4 ? (by_sign ? 0x34 : 0x35)
                         : lane == 2 ? (by_sign ? 0x32 : 0x33)
                                     : (by_sign ? 0x30 : 0x31);
                else
                    op = type == Type::f32 ? 0x2a : 0x2b;
                code_.byte(op), memarg(lane, offset);
                break;
            }
        case Op::store:
            {
                const auto offset = address(operands[0], each.immediate);
                value(operands[1]);
                if (type == Type::v128) {
                    if (lane == 16)
                        simd(11), memarg(16, offset);
                    else
                        simd(lane == 8   ? 91
                             : lane == 4 ? 90
                             : lane == 2 ? 89
                                         : 88),
                            memarg(lane, offset), code_.byte(0);
                    break;
                }
                std::uint8_t op = 0;
                if (type == Type::i32)
                    op = lane == 4 ? 0x36 : lane == 2 ? 0x3b : 0x3a;
                else if (type == Type::i64)
                    op = lane == 8 ? 0x37 : lane == 4 ? 0x3e : lane == 2 ? 0x3d : 0x3c;
                else
                    op = type == Type::f32 ? 0x38 : 0x39;
                code_.byte(op), memarg(lane, offset);
                break;
            }
        case Op::atomic_load:
        case Op::atomic_store:
        case Op::atomic_add:
        case Op::atomic_and:
        case Op::atomic_or:
        case Op::atomic_xor:
        case Op::atomic_swap:
        case Op::atomic_cas:
            {
                const auto offset = address(operands[0], 0);
                for (std::size_t i = 1; i < operands.size(); ++i)
                    value(operands[i]);
                // i32, i64, i32 of 1 and 2 bytes, i64 of 1, 2 and 4: the order each group of
                // opcodes keeps.
                const int kind = !wide ? (lane == 4   ? 0
                                          : lane == 1 ? 2
                                                      : 3)
                                       : (lane == 8   ? 1
                                          : lane == 1 ? 4
                                          : lane == 2 ? 5
                                                      : 6);
                code_.byte(0xfe);
                if (each.op == Op::atomic_load) {
                    constexpr std::array<std::uint8_t, 7> ops{0x10, 0x11, 0x12, 0x13,
                                                              0x14, 0x15, 0x16};
                    code_.byte(ops[static_cast<std::size_t>(kind)]);
                } else if (each.op == Op::atomic_store) {
                    constexpr std::array<std::uint8_t, 7> ops{0x17, 0x18, 0x19, 0x1a,
                                                              0x1b, 0x1c, 0x1d};
                    code_.byte(ops[static_cast<std::size_t>(kind)]);
                } else {
                    const int group = each.op == Op::atomic_add    ? 0x1e
                                      : each.op == Op::atomic_and  ? 0x2c
                                      : each.op == Op::atomic_or   ? 0x33
                                      : each.op == Op::atomic_xor  ? 0x3a
                                      : each.op == Op::atomic_swap ? 0x41
                                                                   : 0x48;
                    code_.byte(static_cast<std::uint8_t>(group + kind));
                }
                memarg(lane, offset);
                break;
            }
        case Op::fence:
            code_.op({0xfe, 0x03, 0x00});
            break;
        case Op::memory_copy:
            narrow(operands[0]), narrow(operands[1]), narrow(operands[2]),
                code_.op({0xfc, 10, 0, 0});
            break;
        case Op::memory_fill:
            narrow(operands[0]), value(operands[1]), narrow(operands[2]), code_.op({0xfc, 11, 0});
            break;
        case Op::get:
            {
                const auto l = static_cast<std::size_t>(each.immediate);
                get_local(variable_[l]);
                if (type == Type::i32 && f_.locals[l] == Type::i64)
                    code_.byte(0xa7);
                break;
            }
        case Op::set:
            {
                const auto l = static_cast<std::size_t>(each.immediate);
                value(operands[0]);
                if (f_.values[operands[0]] == Type::i32 && f_.locals[l] == Type::i64)
                    code_.byte(0xad);
                set_local(variable_[l]);
                break;
            }
        case Op::protect:
            value(operands[0]), set_local(entry_);
            break;
        case Op::resumed:
            get_local(resume_);
            break;
        case Op::caught:
            get_local(caught_ + static_cast<std::uint32_t>(each.immediate));
            break;
        case Op::leave_to:
            all();
            code_.op({0x08, 0x00});  // throw
            break;
        case Op::hear:
            static_assert(ir::low::asked + 4 == ir::low::stop);  // both, in one
            code_.op({0x41, 0, 0x29, 3, kAsked, 0x50, 0x45, 0x04, 0x40});
            value(operands[0]);
            code_.address_wide(static_cast<std::uint64_t>(each.immediate), indices_.placed);
            code_.byte(0x10), code_.u(indices_.hear);
            code_.byte(0x0b);
            break;
        case Op::hold:
            {
                const auto v = operands[0];
                const auto place = place_of(each.immediate);
                if (place == slots_.size() || (constant_[v] && made_[v]->extra == 1))
                    break;  // not of the record, or what is none and needs no keeping
                const auto into = slot_local_[place];
                if (needs_local(v) && local_[v] == into)
                    break;
                value(v), set_local(into);
                break;
            }
        case Op::held:
            {
                const auto place = place_of(each.immediate);
                if (place == slots_.size()) {  // a constant at every call, or held by none
                    const auto found = constants_.find(each.immediate);
                    if (found != constants_.end() && found->second) {
                        constant(*found->second);
                    } else if (type == Type::v128) {
                        simd(12);
                        for (int i = 0; i < 16; ++i)
                            code_.byte(0);
                    } else {
                        code_.op({0x42, 0x00});
                    }
                    break;
                }
                narrow(operands[0]);
                if (type == Type::v128)
                    simd(93);  // v128.load64_zero
                else
                    code_.byte(0x29);
                memarg(8, header() + 8 * place);
                break;
            }
        case Op::unwind:
            all();
            code_.op({0x08, 0x01});  // throw
            break;
        case Op::slot_get:
            code_.byte(0x23),
                code_.u(indices_.first_slot + static_cast<std::uint64_t>(each.immediate));
            break;
        case Op::slot_set:
            value(operands[0]), code_.byte(0x24),
                code_.u(indices_.first_slot + static_cast<std::uint64_t>(each.immediate));
            break;
        case Op::call:
            {
                all();
                const auto functions = program_.functions.size();
                code_.byte(0x10);
                code_.u(each.callee < functions ? indices_.imports + each.callee
                                                : each.callee - functions);
                break;
            }
        case Op::call_indirect:
            {
                for (std::size_t i = 1; i < operands.size(); ++i)
                    value(operands[i]);
                value(operands[0]);
                code_.byte(0x10), code_.u(indices_.slot_of);
                code_.byte(0x11), code_.u(type_of_(program_.signatures[each.callee])),
                    code_.byte(indices_.table);
                break;
            }
        case Op::f_add:
            floating(0x92, 0xa0, 228, 240);
            break;
        case Op::f_sub:
            floating(0x93, 0xa1, 229, 241);
            break;
        case Op::f_mul:
            floating(0x94, 0xa2, 230, 242);
            break;
        case Op::f_div:
            floating(0x95, 0xa3, 231, 243);
            break;
        case Op::f_min:
            floating(0x96, 0xa4, 232, 244);
            break;
        case Op::f_max:
            floating(0x97, 0xa5, 233, 245);
            break;
        case Op::f_neg:
            floating(0x8c, 0x9a, 225, 237);
            break;
        case Op::f_abs:
            floating(0x8b, 0x99, 224, 236);
            break;
        case Op::f_sqrt:
            floating(0x91, 0x9f, 227, 239);
            break;
        case Op::f_ceil:
            floating(0x8d, 0x9b, 103, 116);
            break;
        case Op::f_floor:
            floating(0x8e, 0x9c, 104, 117);
            break;
        case Op::f_trunc:
            floating(0x8f, 0x9d, 105, 122);
            break;
        case Op::f_nearest:
            floating(0x90, 0x9e, 106, 148);
            break;
        case Op::f_fma:  // with relaxed SIMD: `relaxed_madd`, a scalar by way of the lowest lane
            if (type == Type::v128) {
                all();
                simd(lane == 4 ? 0x105 : 0x107);
            } else {
                const bool single = type == Type::f32;
                for (const auto v : operands)
                    value(v), simd(single ? 19 : 20);
                simd(single ? 0x105 : 0x107);
                simd(single ? 31 : 33), code_.byte(0);
            }
            break;
        case Op::f_eq:
        case Op::f_lt:
        case Op::f_le:
            {
                all();
                const int which = each.op == Op::f_eq ? 0 : each.op == Op::f_lt ? 1 : 2;
                if (type == Type::v128)
                    simd(static_cast<std::uint32_t>((lane == 4 ? 65 : 71) + 2 * which));
                else
                    code_.byte(static_cast<std::uint8_t>(
                        (f_.values[operands[0]] == Type::f32 ? 0x5b : 0x61) + 2 * which));
                break;
            }
        case Op::convert_s:
        case Op::convert_u:
            {
                all();
                const int u = each.op == Op::convert_u;
                if (type == Type::v128)
                    simd(250 + u);
                else {
                    const int from = f_.values[operands[0]] == Type::i64 ? 2 : 0;
                    code_.byte(
                        static_cast<std::uint8_t>((type == Type::f32 ? 0xb2 : 0xb7) + from + u));
                }
                break;
            }
        case Op::truncate_s:
        case Op::truncate_u:
            {
                all();
                const int u = each.op == Op::truncate_u;
                if (type == Type::v128)
                    simd(248 + u);
                else {
                    const int from = f_.values[operands[0]] == Type::f64 ? 2 : 0;
                    code_.byte(0xfc),
                        code_.u(static_cast<std::uint32_t>((type == Type::i64 ? 4 : 0) + from + u));
                }
                break;
            }
        case Op::f_demote:
            all();
            if (type == Type::v128)
                simd(94);  // f32x4.demote_f64x2_zero
            else
                code_.byte(0xb6);
            break;
        case Op::f_promote:
            all();
            if (type == Type::v128)
                simd(95);  // f64x2.promote_low_f32x4
            else
                code_.byte(0xbb);
            break;
        case Op::bitcast:
            all();
            code_.byte(type == Type::i32   ? 0xbc
                       : type == Type::i64 ? 0xbd
                       : type == Type::f32 ? 0xbe
                                           : 0xbf);
            break;
        case Op::splat:
            {
                all();
                constexpr std::array<std::uint32_t, 4> ops{15, 16, 17, 18};
                simd(ops[static_cast<std::size_t>(column)]);
                break;
            }
        case Op::lane:
        case Op::lane_s:
            {
                all();
                const bool by_sign = each.op == Op::lane_s;
                const std::array<std::uint32_t, 4> ops{by_sign ? 21u : 22u, by_sign ? 24u : 25u, 27,
                                                       29};
                simd(ops[static_cast<std::size_t>(column)]),
                    code_.byte(static_cast<std::uint8_t>(each.immediate));
                break;
            }
        case Op::replace:
            {
                all();
                constexpr std::array<std::uint32_t, 4> ops{23, 26, 28, 30};
                simd(ops[static_cast<std::size_t>(column)]),
                    code_.byte(static_cast<std::uint8_t>(each.immediate));
                break;
            }
        case Op::shuffle:
            all();
            simd(13);
            for (const auto byte : f_.wide[static_cast<std::size_t>(each.immediate)])
                code_.byte(byte);
            break;
        case Op::pick:
            all(), simd(14);
            break;
        case Op::vector_and:
            all(), simd(78);
            break;
        case Op::vector_andnot:
            all(), simd(79);
            break;
        case Op::vector_or:
            all(), simd(80);
            break;
        case Op::vector_xor:
            all(), simd(81);
            break;
        case Op::vector_not:
            all(), simd(77);
            break;
        case Op::bit_select:
            value(operands[1]), value(operands[2]), value(operands[0]), simd(82);
            break;
        case Op::lanes_add:
            vector_op({110, 142, 174, 206});
            break;
        case Op::lanes_sub:
            vector_op({113, 145, 177, 209});
            break;
        case Op::lanes_mul:
            vector_op({0, 149, 181, 213});
            break;
        case Op::lanes_eq:
            vector_op({35, 45, 55, 214});
            break;
        case Op::lanes_lt_s:
            vector_op({37, 47, 57, 216});
            break;
        case Op::lanes_lt_u:
            vector_op({38, 48, 58, 0});
            break;
        case Op::lanes_le_s:
            vector_op({41, 51, 61, 218});
            break;
        case Op::lanes_le_u:
            vector_op({42, 52, 62, 0});
            break;
        case Op::lanes_min_s:
            vector_op({118, 150, 182, 0});
            break;
        case Op::lanes_min_u:
            vector_op({119, 151, 183, 0});
            break;
        case Op::lanes_max_s:
            vector_op({120, 152, 184, 0});
            break;
        case Op::lanes_max_u:
            vector_op({121, 153, 185, 0});
            break;
        case Op::lanes_shl:
            vector_op({107, 139, 171, 203});
            break;
        case Op::lanes_shr_s:
            vector_op({108, 140, 172, 204});
            break;
        case Op::lanes_shr_u:
            vector_op({109, 141, 173, 205});
            break;
        case Op::lanes_neg:
            vector_op({97, 129, 161, 193});
            break;
        case Op::lanes_abs:
            vector_op({96, 128, 160, 192});
            break;
        case Op::lanes_popcount:
            vector_op({98, 0, 0, 0});
            break;
        case Op::lanes_add_sat_s:
            vector_op({111, 143, 0, 0});
            break;
        case Op::lanes_add_sat_u:
            vector_op({112, 144, 0, 0});
            break;
        case Op::lanes_sub_sat_s:
            vector_op({114, 146, 0, 0});
            break;
        case Op::lanes_sub_sat_u:
            vector_op({115, 147, 0, 0});
            break;
        case Op::lanes_avg_u:
            vector_op({123, 155, 0, 0});
            break;
        case Op::lanes_q15:
            vector_op({0, 130, 0, 0});
            break;
        case Op::lanes_dot:
            vector_op({0, 0, 186, 0});
            break;
        case Op::widen_low_s:
            vector_op({0, 135, 167, 199});
            break;
        case Op::widen_high_s:
            vector_op({0, 136, 168, 200});
            break;
        case Op::widen_low_u:
            vector_op({0, 137, 169, 201});
            break;
        case Op::widen_high_u:
            vector_op({0, 138, 170, 202});
            break;
        case Op::narrow_s:
            vector_op({0, 101, 133, 0});
            break;  // of lanes of 2 and 4 bytes
        case Op::narrow_u:
            vector_op({0, 102, 134, 0});
            break;
        default:
            fails(std::format("{} is not written", ir::name_of(each.op)));
            break;
    }
}

}  // namespace

std::expected<Body, ir::Problem>
body_of(const ir::Module& program, const ir::Function& function, const Indices& indices,
        const Features& features,
        const std::function<std::uint32_t(const ir::Signature&)>& type_of) {
    return Writer{program, function, indices, features, type_of}.write();
}

}  // namespace okbc::wasm
