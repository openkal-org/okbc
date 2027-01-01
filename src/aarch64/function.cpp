// One function: its blocks, found by following where its instructions go; the targets of its
// switches; what its flags are of where a block begins; and the block ends, calls and returns that
// hold it together.
module okbc.aarch64;

import std;
import okbc.image;
import okbc.ir;
import :lifter;

namespace okbc::aarch64 {

// ── jumps through a register ──

// Where `br xN` goes: to the places of a switch's table or to what the register may hold within
// the function, to another function (a call whose caller it returns to), or nowhere okbc can follow
// (T-5). The function is read once for all of its jumps.
JumpTo Lifter::jump_through(std::uint64_t at) {
    if (!jumps_)
        jumps_ = read_jumps(context_, function_, end_);
    const auto found = jumps_->at.find(at);
    return found != jumps_->at.end() ? found->second : JumpTo{};
}

// The address is compared with where the function lies; inside, a map says which landing it is, and
// another instruction of the function is a trap. Outside, and at the function's own beginning, it
// is a function called and not come back from.
void Lifter::jump_anywhere(Value address) {
    const auto begin = function_.address;
    const auto span = end_ - begin;
    if (landings_.size() >= 0xffff) {
        fail("T-5: a jump in a function with more places than can be told apart");
        build_.trap();
        return;
    }
    if (map_.empty()) {
        map_.assign(span / 4 * 2, std::byte{0});
        for (std::size_t i = 0; i < landings_.size(); ++i) {
            const auto at = (landings_[i] - begin) / 4 * 2;
            map_[at] = static_cast<std::byte>(i + 1),
            map_[at + 1] = static_cast<std::byte>((i + 1) >> 8);
        }
    }
    const auto offset = two(Op::sub, address, placed_at(begin));
    const auto inside =
        compare(Op::lt_u, two(Op::sub, offset, i64(4)), i64(static_cast<std::int64_t>(span - 4)));
    const auto here = build_.block(), away = build_.block(), nowhere = build_.block();
    build_.branch(inside, here, away);
    build_.open(here);
    const auto place =
        two(Op::add, placed_at(free_ - context_.base), two(Op::shr_u, offset, i64(1)));
    const auto which = build_.make(Op::load, Type::i32, {place}, 0, 2);
    std::vector<std::pair<ir::Block, std::vector<Value>>> edges{{nowhere, {}}};
    for (const auto each : landings_)
        edges.push_back({block_to(each), {}});
    edges.push_back({nowhere, {}});
    build_.choose(which, edges);
    build_.open(nowhere);
    build_.trap();
    build_.open(away);
    tail_ = true;
    call_through(address);
    tail_ = false;
    leave();
}

// ── blocks ──

// ── what is read, of the function and put into it ──

std::uint32_t Lifter::word_of(std::uint64_t at) const {
    return at >= kPutInAt ? placed_[(at - kPutInAt) / 4].word : context_.word_at(at);
}

std::uint64_t Lifter::real_of(std::uint64_t at) const {
    return at >= kPutInAt ? placed_[(at - kPutInAt) / 4].real : at;
}

Flow Lifter::flow_at(std::uint64_t at) const {
    if (at >= kPutInAt)
        return placed_[(at - kPutInAt) / 4].flow;
    if (const auto found = redirected_.find(at); found != redirected_.end())
        return found->second;
    return flow_of(context_.word_at(at), at);
}

std::uint64_t Lifter::limit_of(std::uint64_t at) const {
    return at >= kPutInAt ? placed_end_[(at - kPutInAt) / 4] : end_;
}

bool Lifter::inside(std::uint64_t at) const {
    return (at >= (context_.written ? code_begin() : function_.address) && at < end_) ||
           (at >= kPutInAt && at < kPutInAt + 4 * placed_.size());
}

Flow Lifter::resolve(std::uint64_t at) {
    if (at >= kPutInAt || !context_.convention || redirected_.contains(at))
        return flow_at(at);
    const auto& convention = *context_.convention;
    const auto flow = flow_of(context_.word_at(at), at);
    if (context_.written && flow.kind == Flow::call && inside(flow.target)) {
        linking_.insert(at);  // no call, for its parts keep no convention: it goes there
        return redirected_[at] = {Flow::jump, flow.target};
    }
    if (const auto found = convention.refused.find(at); found != convention.refused.end()) {
        now_ = at;
        fail(found->second);
        stopped_ = false;
        return redirected_[at] = {Flow::stop};
    }
    if (!convention.put_in.contains(at))
        return flow;
    const auto target = target_of(context_, flow.target);
    std::vector<std::uint32_t> within{context_.function_at.at(function_.address)};
    const bool calls = flow.kind == Flow::call;
    const auto start = put(target.callee, calls ? std::optional{at + 4} : std::nullopt, within);
    if (calls)
        linking_.insert(at);
    return redirected_[at] = {calls ? Flow::jump : flow.kind, start};
}

std::uint64_t Lifter::put(std::uint32_t function, std::optional<std::uint64_t> after,
                          std::vector<std::uint32_t>& within) {
    const auto& convention = *context_.convention;
    const auto& straight = *convention.straight[function];
    within.push_back(function);
    const auto start = placed_.size();
    const auto address_of = [](std::size_t i) { return kPutInAt + 4 * i; };
    struct Nested {
        std::size_t at;
        std::uint32_t function;
        std::optional<std::uint64_t> after;
        bool links;
    };
    std::vector<Nested> nested;
    const auto push = [&](std::uint32_t word, std::uint64_t real, Flow flow, bool through = false) {
        placed_.push_back({word, real, flow, false, through});
    };
    // A call or a branch of the run: put in as well where what it goes to has to be, a call where
    // it does not. A branch of a run that was called goes there and comes back.
    const auto go = [&](std::uint32_t word, std::uint64_t at, Flow flow, bool calls) {
        const auto target = target_of(context_, flow.target);
        const bool needed =
            !target.imported && target.callee < convention.effects.size() &&
            !context_.saving.contains(target.callee) &&
            !convention.handed.contains(target.callee) &&
            (convention.unconventional(target.callee) ||
             (convention.straight[target.callee] && convention.sets_scratch(target.callee)));
        if (needed && convention.straight[target.callee] &&
            !std::ranges::contains(within, target.callee)) {
            push(word, at, {Flow::jump, 0});
            nested.push_back({placed_.size() - 1, target.callee,
                              calls ? std::optional{address_of(placed_.size())} : after, calls});
        } else if (needed) {
            now_ = at;
            fail("T-7: a function that does not keep the processor's convention cannot be put in "
                 "here");
            stopped_ = false;
            push(word, at, {Flow::stop});
        } else if (calls) {
            push(word, at, flow);
        } else if (after) {
            push(word, at, {Flow::call, flow.target}, true);
            push(0xd503201f, at, {Flow::jump, *after});
        } else {
            push(word, at, {Flow::jump, flow.target});
        }
    };
    bool ended = false;
    for (auto at = straight.begin; at < straight.end && !ended; at += 4) {
        const auto word = context_.word_at(at);
        const auto flow = flow_of(word, at);
        switch (flow.kind) {
            case Flow::next:
            case Flow::call_register:
                push(word, at, flow);
                break;
            case Flow::call:
                go(word, at, flow, true);
                break;
            case Flow::jump:
                go(word, at, flow, false);
                ended = true;
                break;
            case Flow::leave:
            case Flow::jump_register:
                ended = true;
                if (straight.last == Straight::leaves) {
                    push(word, at, flow);
                } else if (straight.last == Straight::returns) {
                    push(word, at, after ? Flow{Flow::jump, *after} : Flow{Flow::leave});
                } else if (after) {
                    push(word, at, {Flow::call_register, 0, flow.reg}, true);
                    push(0xd503201f, at, {Flow::jump, *after});
                } else {
                    push(word, at, flow);
                }
                break;
            case Flow::stop:
            case Flow::conditional:
                push(word, at, {Flow::stop});
                ended = true;
                break;
        }
    }
    if (!ended) {  // on into what follows, as a branch to it; after a call, nowhere
        const auto kind = flow_of(context_.word_at(straight.end - 4), straight.end - 4).kind;
        if (context_.function_at.contains(straight.end) && kind != Flow::call &&
            kind != Flow::call_register)
            go(0xd503201f, straight.end - 4, {Flow::jump, straight.end}, false);
        else
            push(0xd4200000, straight.end - 4, {Flow::stop});
    }
    placed_end_.resize(placed_.size(), address_of(placed_.size()));
    for (const auto& each : nested) {
        const auto into = put(each.function, each.after, within);
        placed_[each.at].flow = {Flow::jump, into};
        placed_[each.at].links = each.links;
    }
    within.pop_back();
    return address_of(start);
}

std::vector<Lifter::Node> Lifter::graph() {
    find_resumes();
    discover();
    std::vector<Node> out;
    out.reserve(blocks_.size());
    for (const auto& [start, block] : blocks_)
        out.push_back({block.begin, block.end, block.after});
    return out;
}

void Lifter::discover() {
    const auto begin = function_.address;
    std::set<std::uint64_t> leaders{begin}, seen;
    std::vector<std::uint64_t> work{begin};
    for (const auto& each : resumes_)
        leaders.insert(each.address), work.push_back(each.address);
    std::set<std::uint64_t> anywhere, back;  // `back`: of written code, the places it comes back to
    std::map<std::uint64_t, std::vector<std::uint64_t>> tables;
    const auto found = [&](std::uint64_t address) {
        leaders.insert(address);
        work.push_back(address);
    };
    while (!work.empty()) {
        const auto start = work.back();
        work.pop_back();
        const auto limit = limit_of(start);
        for (auto at = start; at < limit && !seen.contains(at); at += 4) {
            seen.insert(at);
            const auto flow = resolve(at);
            now_ = at;
            if (flow.kind == Flow::call || flow.kind == Flow::call_register) {
                if (context_.copies && at + 4 < limit &&
                    (flow.kind == Flow::call_register || leads(target_of(context_, flow.target)))) {
                    entries_.insert(at + 4);
                    found(at + 4);
                }
                continue;
            }
            if (flow.kind == Flow::next) {
                if (const auto made = context_.written ? made_within(context_, at) : std::nullopt)
                    back.insert(*made), found(*made);
                if (context_.copies && at + 4 < limit && word_of(at) == kSystemCall)
                    if (const auto called = system_called(at); called && leads({*called, false})) {
                        entries_.insert(at + 4);
                        across_[at + 4] = {};
                        found(at + 4);
                    }
                continue;
            }
            if (flow.kind == Flow::jump && inside(flow.target))
                found(flow.target);
            if (context_.written) {
                if (flow.kind == Flow::jump && links(at))
                    back.insert(at + 4), found(at + 4);
                goes_out_ = goes_out_ || flow.kind == Flow::jump_register ||
                            ((flow.kind == Flow::jump || flow.kind == Flow::conditional) &&
                             !inside(flow.target));
            }
            if (flow.kind == Flow::conditional) {
                if (inside(flow.target))
                    found(flow.target);
                if (at + 4 < limit)
                    found(at + 4);
            }
            if (flow.kind == Flow::jump_register && at < kPutInAt && !context_.written) {
                auto jump = jump_through(at);
                if (!jump.places.empty()) {
                    for (const auto target : jump.places)
                        found(target);
                    tables[at] = std::move(jump.places);
                } else if (jump.anywhere) {
                    landings_ = jumps_->landings;
                    for (const auto target : landings_)
                        found(target);
                    anywhere.insert(at);
                } else if (!jump.why.empty()) {
                    now_ = at;
                    fail(std::string{jump.why});
                    stopped_ = false;
                    refused_.insert(at);
                }
            }
            break;
        }
    }
    if (context_.written)
        landings_.assign(back.begin(), back.end());
    for (auto next = leaders.begin(); next != leaders.end(); ++next) {
        const auto start = *next;
        const auto limit = limit_of(start);
        const auto following =
            std::next(next) == leaders.end() ? limit : std::min(*std::next(next), limit);
        Block block;
        block.begin = start;
        auto at = start;
        for (; at < limit; at += 4) {
            const auto flow = flow_at(at);
            const bool ends = flow.kind == Flow::jump || flow.kind == Flow::conditional ||
                              flow.kind == Flow::leave || flow.kind == Flow::jump_register ||
                              flow.kind == Flow::stop;
            if (ends || at + 4 >= following)
                break;
        }
        block.end = std::min(at + 4, limit);
        const auto last = block.end - 4;
        const auto flow = flow_at(last);
        switch (flow.kind) {
            case Flow::jump:
                if (inside(flow.target))
                    block.after.push_back(flow.target);
                else if (context_.written)
                    block.after = landings_;
                break;
            case Flow::conditional:
                if (inside(flow.target))
                    block.after.push_back(flow.target);
                else if (context_.written)
                    block.after = landings_;
                if (block.end < limit)
                    block.after.push_back(block.end);
                break;
            case Flow::jump_register:
                if (context_.written) {
                    block.after = landings_;
                } else if (anywhere.contains(last)) {
                    block.anywhere = true;
                    block.after = landings_;
                } else if (const auto table = tables.find(last); table != tables.end()) {
                    block.table = table->second;
                    block.table_low = *std::ranges::min_element(block.table);
                    for (const auto target : block.table)
                        if (!std::ranges::contains(block.after, target))
                            block.after.push_back(target);
                }
                break;
            case Flow::leave:
                if (context_.written)
                    block.after = landings_;
                break;
            case Flow::stop:
                break;
            default:
                if (block.end < limit && leaders.contains(block.end))
                    block.after.push_back(block.end);
                break;
        }
        blocks_.emplace(start, std::move(block));
    }
    shared_ = anywhere.size() > 1 || !back.empty();
    find_across();
}

namespace {
constexpr unsigned kFlagsHanded = 32;  // the bit of `Registers`
constexpr std::int64_t kHanded = ir::handed_below, kVectorsHanded = 256;
}  // namespace

void Lifter::find_across() {
    if (across_.empty())
        return;
    constexpr Registers kScratch{(std::uint64_t{1} << 19) - 1 | std::uint64_t{1} << 30 |
                                     std::uint64_t{1} << kFlagsHanded,
                                 0xffff'00ff};
    constexpr Registers kArgumentsOfAny{0x1ff, 0xff};
    // It gives a vector that it writes, or that came from what it calls.
    const bool calls = std::ranges::any_of(blocks_, [&](const auto& each) {
        for (auto at = each.second.begin; at < each.second.end; at += 4)
            if (const auto kind = flow_at(at).kind;
                kind == Flow::call || kind == Flow::call_register)
                return true;
        return false;
    });
    const Registers results{3, calls ? 0xf : written_ & 0xf};
    const auto given = [&](const Target& target) -> Registers {
        if (const auto* const handed = handed_to(target))
            return handed->those | kArgumentsOfAny;
        if (context_.convention && !target.imported &&
            target.callee < context_.convention->effects.size())
            return context_.convention->effects[target.callee].wants |
                   context_.convention->effects[target.callee].takes;
        return kArgumentsOfAny;
    };
    const auto own = handed_ ? handed_->those : Registers{};
    std::unordered_map<std::uint32_t, Uses> known;
    // What is read from the instruction at `at` on, given what is from the next.
    const auto read = [&](std::uint64_t at, Registers behind) -> Registers {
        const auto word = word_of(at);
        const auto flow = flow_at(at);
        const auto of = [&](unsigned reg) {
            return Registers{reg < 31 ? std::uint64_t{1} << reg : 0, 0};
        };
        switch (flow.kind) {
            case Flow::call:
                return behind.without(kScratch) | given(target_of(context_, flow.target));
            case Flow::call_register:
                return behind.without(kScratch) | kArgumentsOfAny | of(flow.reg);
            case Flow::leave:
                return results | own | of(30);
            case Flow::jump:
                return inside(flow.target) ? behind
                                           : given(target_of(context_, flow.target)) | own | of(30);
            case Flow::jump_register:
                return behind | kArgumentsOfAny | own | of(30) | of(flow.reg);
            case Flow::conditional:
                {
                    const bool by_flags = word >> 24 == 0x54;
                    const auto condition =
                        by_flags ? Registers{std::uint64_t{1} << kFlagsHanded, 0} : of(word & 0x1f);
                    return behind | condition |
                           (inside(flow.target)
                                ? Registers{}
                                : given(target_of(context_, flow.target)) | own | of(30));
                }
            case Flow::stop:
                return {};
            default:
                {
                    const auto [found, is_new] = known.try_emplace(word);
                    if (is_new)
                        found->second = uses_of(word);
                    return behind.without(found->second.writes) | found->second.reads;
                }
        }
    };
    std::map<std::uint64_t, Registers> at_begin;
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& [start, block] : std::views::reverse(blocks_)) {
            Registers behind;
            for (const auto to : block.after)
                behind |= at_begin[to];
            if (const auto across = across_.find(block.end); across != across_.end())
                across->second.those = behind.without(Registers{1, 0}) &
                                       Registers{kScratch.general, ~std::uint32_t{0}};
            for (auto at = block.end; at > block.begin;)
                at -= 4, behind = read(at, behind);
            if (auto& known_there = at_begin[start]; !(known_there == behind))
                known_there = behind, changed = true;
        }
    }
    for (auto& [behind, across] : across_)
        across.moves = across.those.any() ? kHanded : 0;
}

void Lifter::flags_through() {
    std::map<std::uint64_t, std::vector<std::uint64_t>> before;
    for (const auto& [start, block] : blocks_)
        for (const auto to : block.after)
            before[to].push_back(start);
    const auto meet = [](const Flags& one, const Flags& other) {
        if (one.what == Flags::unknown)
            return other;
        if (other.what == Flags::unknown || one == other)
            return one;
        return Flags{Flags::packed};
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (auto& [start, block] : blocks_) {
            Flags in;
            if ((handed_ || context_.written) && start == function_.address)
                in.what = Flags::packed;
            for (const auto from : before[start])
                in = meet(in, blocks_[from].flags_out);
            Flags out = in;
            for (auto at = block.begin; at < block.end; at += 4) {
                const auto word = word_of(at);
                const auto flow = flow_at(at);
                if (flow.kind == Flow::call || flow.kind == Flow::call_register)
                    out = flow.kind == Flow::call && handed_to(target_of(context_, flow.target))
                              ? Flags{.what = Flags::packed}
                              : Flags{};
                else if (const auto across = across_.find(at + 4); across != across_.end())
                    out = across->second.those.general >> kFlagsHanded & 1
                              ? Flags{.what = Flags::packed}
                              : Flags{};
                else if (const auto left = flags_left(word))
                    out = *left;
            }
            if (!(in == block.flags_in) || !(out == block.flags_out))
                block.flags_in = in, block.flags_out = out, changed = true;
        }
    }
}

// ── calls ──

bool calls_descriptor(const Context& context, std::uint64_t at) {
    if (at < 12)
        return false;
    const auto called = context.word_at(at), page = context.word_at(at - 12),
               load = context.word_at(at - 8), add = context.word_at(at - 4);
    const auto reg = field(called, 9, 5);
    return (called & 0xfffffc1f) == 0xd63f0000 && (page & 0x9f00001f) == 0x90000000 &&
           (load & 0xffc003ff) == (0xf9400000 | reg) && (add & 0xffc003ff) == 0x91000000 &&
           field(load, 21, 10) * 8 == field(add, 21, 10);
}

std::uint64_t page_of(std::uint32_t word, std::uint64_t at) {
    const auto offset = sign_extend(field(word, 23, 5) << 2 | field(word, 30, 29), 21);
    return (at & ~std::uint64_t{0xfff}) + static_cast<std::uint64_t>(offset * 4096);
}

std::uint64_t descriptor_at(const Context& context, std::uint64_t at) {
    return page_of(context.word_at(at - 12), at - 12) + field(context.word_at(at - 8), 21, 10) * 8;
}

Target held_at(const Context& context, std::uint64_t at) {
    const auto held = context.pointer_at.find(at);
    if (held == context.pointer_at.end())
        return {};
    const auto& pointer = *held->second;
    if (pointer.import_index != image::kNone) {
        const auto callee = context.callee_of_import[pointer.import_index];
        // An import a library has of its own (memcpy and its kind) is a function of the module.
        return {callee, callee != ir::kNone && callee >= context.first_import};
    }
    if (const auto found = context.function_at.find(pointer.value);
        found != context.function_at.end())
        return {found->second, false};
    return {};
}

Target target_of(const Context& context, std::uint64_t address) {
    if (const auto found = context.function_at.find(address); found != context.function_at.end())
        return {found->second, false};
    // A stub of the procedure linkage table: it loads a word of the table of addresses and goes
    // there.
    auto at = address;
    if (context.word_at(at) == 0xd503245f)
        at += 4;  // BTI c
    const auto page = context.word_at(at), load = context.word_at(at + 4),
               sum = context.word_at(at + 8);
    if ((page & 0x9f00001f) != 0x90000010 || (load & 0xffc003ff) != 0xf9400211 ||
        (sum & 0xffc003ff) != 0x91000210)
        return {};
    const auto slot = page_of(page, at) + field(load, 21, 10) * 8;
    return held_at(context, slot);
}

const Handed* Lifter::handed_to(const Target& target) const {
    if (!context_.convention || target.imported)
        return nullptr;
    const auto found = context_.convention->handed.find(target.callee);
    return found == context_.convention->handed.end() ? nullptr : &found->second;
}

void Lifter::hand(const Registers& those, Value stack, Value link) {
    const auto at = two(Op::sub, stack, i64(kHanded));
    for (unsigned r = 0; r < 31; ++r)
        if (those.general >> r & 1)
            store(at, 8 * r, 8, r == 30 ? link : x(r));
    if (those.general >> kFlagsHanded & 1)
        store(at, 8 * kFlagsHanded - 8, 4,
              flags_.what == Flags::unknown ? i32(0) : four_bits(flags_));
    for (unsigned r = 0; r < 32; ++r)
        if (those.vector >> r & 1)
            store(at, kVectorsHanded + 16 * r, 16, v(r));
}

void Lifter::take_back(const Registers& those, Value stack) {
    const auto at = two(Op::sub, stack, i64(kHanded));
    for (unsigned r = 0; r < 31; ++r)
        if (those.general >> r & 1)
            set(r, load(at, 8 * r, 8, Type::i64, false));
    if (those.general >> kFlagsHanded & 1)
        build_.set(kNzcv, load(at, 8 * kFlagsHanded - 8, 4, Type::i32, false));
    for (unsigned r = 0; r < 32; ++r)
        if (those.vector >> r & 1)
            set_v(r, load(at, kVectorsHanded + 16 * r, 16, Type::v128, false));
}

void Lifter::take_back(const Handed& from) {
    if (from.moves)
        build_.set(kSp, two(Op::add, build_.get(Type::i64, kSp), i64(from.moves)));
    take_back(from.those, build_.get(Type::i64, kSp));
}

void Lifter::before_call() {
    for (std::uint32_t k = 0; k < 8; ++k)
        if (written_ >> k & 1)
            build_.act(Op::slot_set, Type::v128, {v(k)}, kVectorSlot + k);
}

void Lifter::after_call() {
    // The words hold what the callee put there, and what it did not touch is what was there before.
    for (std::uint32_t k = 0; k < 4; ++k)
        build_.set(kVector + k, build_.make(Op::slot_get, Type::v128, {}, kVectorSlot + k));
}

void Lifter::call(const Target& target) {
    if (target.callee == ir::kNone) {
        fail("T-1: a call to an address where no function begins");
        return;
    }
    if (const auto finds = context_.area_found_by.find(target.callee);
        finds != context_.area_found_by.end() && !target.imported && !tail_) {
        set(0, area(finds->second));
        return;
    }
    std::vector<Value> arguments;
    for (unsigned r = 0; r < 8; ++r)
        arguments.push_back(x(r));
    if (!target.imported)
        arguments.push_back(x(8));
    arguments.push_back(build_.get(Type::i64, kSp));
    // A record is written as a copy passes; a call that does not come back leaves none.
    if (!entries_.empty() && leads(target)) {
        const auto entry = entries_.find(now_ + 4);
        hold(i64(tail_ || entry == entries_.end()
                     ? -1
                     : static_cast<std::int64_t>(std::distance(entries_.begin(), entry))));
    }
    if (target.imported) {
        const auto result = build_.call(target.callee, context_.external, arguments);
        set(0, result);
        return;
    }
    if (saves(target))  // what the registers hold here, for the way back
        for (const auto& each : resumes_)
            if (each.address == now_ + 4)
                for (const auto& [variable, kept] : each.sets)
                    build_.set(kept, build_.get(variable >= kVector && variable < kVector + 32
                                                    ? Type::v128
                                                    : Type::i64,
                                                variable));
    const auto link = tail_ || through(now_) ? x(30) : placed_at(real_of(now_) + 4);
    hand_on(link, saves(target));
    const auto* handed = handed_to(target);
    if (handed)
        hand(handed->those, arguments.back(), link);
    before_call();
    const auto results = build_.call(target.callee, context_.internal, arguments);
    set(0, results), set(1, results + 1);
    after_call();
    if (handed && !tail_)
        take_back(*handed), flags_ = {.what = Flags::packed};
}

void Lifter::call_at(std::uint64_t address) {
    const auto target = target_of(context_, address);
    if (target.callee == ir::kNone && context_.written)
        call_through(placed_at(address));
    else
        call(target);
}

void Lifter::call_through(Value address) {
    if (context_.written && !tail_)  // an entry may take what these two hold, as a callback's does
        hand({std::uint64_t{3} << 16, 0}, build_.get(Type::i64, kSp), x(30));
    std::vector<Value> arguments;
    for (unsigned r = 0; r < kArguments; ++r)
        arguments.push_back(x(r));
    arguments.push_back(build_.get(Type::i64, kSp));
    if (!entries_.empty()) {
        const auto entry = entries_.find(now_ + 4);
        hold(i64(tail_ || entry == entries_.end()
                     ? -1
                     : static_cast<std::int64_t>(std::distance(entries_.begin(), entry))));
    }
    hand_on(tail_ || through(now_) ? x(30) : placed_at(real_of(now_) + 4), false);
    before_call();
    const auto results =
        build_.call_indirect(address, context_.signature_index, context_.internal, arguments);
    set(0, results), set(1, results + 1);
    after_call();
}

std::optional<std::uint32_t> Lifter::system_here() const {
    const auto at = real_of(now_);
    for (std::uint32_t i = 0; i < context_.image.systems.size(); ++i)
        if (context_.image.systems[i].image.holds(at))
            return i;
    return std::nullopt;
}

Value Lifter::area(std::uint32_t which) {
    const auto word = ir::word::areas + which;
    const auto known = build_.make(Op::slot_get, Type::i64, {}, word);
    const auto asking = build_.block(), done = build_.block({Type::i64});
    const std::array<Value, 1> held{known};
    build_.branch(compare(Op::ne, known, i64(0)), done, held, asking, {});
    build_.open(asking);
    // It is called as any function is, and nothing it leaves in a register is read.
    std::vector<Value> arguments(kArguments, i64(0));
    arguments.push_back(build_.get(Type::i64, kSp));
    const auto found = context_.function_at.at(context_.image.systems[which].find);
    const std::array<Value, 1> made{build_.call(found, context_.internal, arguments)};
    build_.act(Op::slot_set, Type::i64, {made[0]}, word);
    build_.jump(done, made);
    build_.open(done);
    return build_.parameter(done, 0);
}

void Lifter::keeping(const std::function<void()>& calls) {
    const auto second = x(1);
    std::array<Value, 4> vectors;
    for (unsigned r = 0; r < 4; ++r)
        vectors[r] = v(r);
    const auto flags = flags_;
    calls();
    set(1, second);
    for (unsigned r = 0; r < 4; ++r)
        set_v(r, vectors[r]);
    flags_ = flags;
}

std::optional<std::uint32_t> Lifter::system_called(std::uint64_t at) const {
    for (const auto& each : context_.image.systems)
        if (each.call && each.image.holds(real_of(at)))
            if (const auto found = context_.function_at.find(each.call);
                found != context_.function_at.end())
                return found->second;
    return std::nullopt;
}

bool Lifter::call_system() {
    const auto called = system_called(now_);
    if (!called)
        return false;
    const auto makes = [&] { call({*called, false}); };
    const auto across = across_.find(now_ + 4);
    if (across == across_.end() || !across->second.moves) {
        keeping(makes);
        if (across != across_.end())
            flags_ = {};
        return true;
    }
    const auto& [those, moves] = across->second;
    const auto stack = build_.get(Type::i64, kSp);
    hand(those, stack, x(30));
    build_.set(kSp, two(Op::sub, stack, i64(moves)));
    keeping(makes);
    build_.set(kSp, stack);
    if (those.general >> kFlagsHanded & 1) {
        build_.set(kNzcv, four_bits(flags_));
        flags_ = {.what = Flags::packed};
    } else {
        flags_ = {};
    }
    return true;
}

bool Lifter::describe() {
    const auto here = system_here();
    const auto at = real_of(now_);
    if (!here || !calls_descriptor(context_, at))
        return false;
    const auto& area = context_.image.systems[*here];
    const auto held = context_.pointer_at.find(descriptor_at(context_, at));
    if (held == context_.pointer_at.end() || held->second->import_index != image::kNone)
        return false;
    const auto function = held->second->value;
    const auto pointer = [&] {
        return area.pointed ? this->area(*here)
                            : build_.make(Op::slot_get, Type::i64, {}, kThreadSlot);
    };
    const auto word = load(x(0), 8, 8, Type::i64, false);
    if (function && function == area.own) {
        set(0,
            area.pointed ? word : two(Op::sub, two(Op::add, this->area(*here), word), pointer()));
    } else if (function && function == area.named) {
        // A function gives the variable's address.
        const auto two_words = context_.pointer_at.find(descriptor_at(context_, at) + 8);
        const auto target = two_words == context_.pointer_at.end()
                                ? Target{}
                                : held_at(context_, two_words->second->value);
        const auto past = load(word, 8, 8, Type::i64, false);
        keeping([&] {
            if (target.callee != ir::kNone)
                call(target);
            else
                call_through(load(word, 0, 8, Type::i64, false));
        });
        set(0, two(Op::sub, two(Op::add, x(0), past), pointer()));
    } else {
        return false;
    }
    return true;
}

void Lifter::hand_on(Value link, bool to_saving) {
    if (!context_.frames && !to_saving)
        return;
    build_.act(Op::slot_set, Type::i64, {link}, kLinkSlot);
    build_.act(Op::slot_set, Type::i64, {x(29)}, kFrameSlot);
}

void Lifter::watch(std::uint32_t word) {
    const auto rt = field(word, 4, 0), rn = field(word, 9, 5), rt2 = field(word, 14, 10);
    const bool one = (word & 0xffc00000) == 0xf9400000 ||
                     (word & 0xffe00c00) == 0xf8400000;   // LDR, LDUR of 64 bits
    const bool pair = (word & 0xfe400000) == 0xa8400000;  // LDP of 64 bits, any indexing
    if ((one || pair) && rn != 31 && rn != 29) {
        read_from_memory_ |= 1u << rt;
        if (pair)
            read_from_memory_ |= 1u << rt2;
    }
    if ((word & 0xfffffc1f) == 0x9100001f && (read_from_memory_ >> rn & 1))
        replaces_sp_ = true;                // MOV sp, xN
    if ((word & 0x1f800000) == 0x12800000)  // MOVZ, MOVN, MOVK
        constant_ |= 1u << rt;
    const auto by = field(word, 20, 16);
    if ((word & 0xffe003ff) == 0x8b2003ff && !(constant_ >> by & 1))
        moves_sp_by_ = x(by);  // ADD sp, sp, xN
}

void Lifter::find_resumes() {
    const auto begin = function_.address;
    if (!context_.saving.empty())
        for (auto at = begin; at + 4 < end_; at += 4) {
            const auto flow = flow_of(context_.word_at(at), at);
            if (flow.kind != Flow::call || !saves(target_of(context_, flow.target)) ||
                (context_.convention && context_.convention->put_in.contains(at)))
                continue;
            Resume made{.address = at + 4, .sets = {}};
            const auto keeps = [&](std::uint32_t variable, Type type) {
                made.sets.push_back({variable, build_.local(type)});
            };
            for (std::uint32_t r = 19; r < 30; ++r)
                keeps(kX + r, Type::i64);
            keeps(kSp, Type::i64);
            for (std::uint32_t k = 8; k < 16; ++k)
                keeps(kVector + k, Type::v128);
            resumes_.push_back(std::move(made));
        }
    for (const auto pad : function_.pads)
        if (pad >= begin && pad < end_ && !std::ranges::contains(resumes_, pad, &Resume::address))
            resumes_.push_back({.address = pad, .sets = {}});
}

// The first block asks how the function is entered. Where it was come back into, the registers are
// taken from what it was come back with and, after `setjmp`, from what was kept at its call, or,
// where the words hold them, from those.
void Lifter::enter_resumes() {
    const auto which = build_.make(Op::resumed, Type::i32, {});
    const auto entry = build_.block(), back = build_.block();
    build_.branch(compare(Op::eq, which, i32(0)), entry, back);
    std::vector<std::pair<ir::Block, std::vector<Value>>> edges;
    for (std::size_t i = 0; i < resumes_.size(); ++i)
        edges.push_back({build_.block(), {}});
    const auto never = build_.block();
    edges.push_back({never, {}});
    build_.open(back);
    build_.choose(two(Op::sub, which, i32(1)), edges);
    for (std::size_t i = 0; i < resumes_.size(); ++i) {
        const auto& each = resumes_[i];
        build_.open(edges[i].first);
        for (const auto& [variable, kept] : each.sets)
            build_.set(variable,
                       build_.get(variable >= kVector && variable < kVector + 32 ? Type::v128
                                                                                 : Type::i64,
                                  kept));
        build_.set(kX, build_.make(Op::caught, Type::i64, {}, 0));
        if (each.sets.empty())
            build_.set(kX + 1, build_.make(Op::caught, Type::i64, {}, 1));
        build_.jump(block_to(each.address));
    }
    build_.open(never);
    build_.trap();
    build_.open(entry);  // the first entry goes on here
}

// ── loops ──

void Lifter::find_loops() {
    std::vector<std::uint64_t>
        order;  // each block before those it goes to, but for the way round a loop
    {
        std::set<std::uint64_t> seen{function_.address};
        std::vector<std::pair<std::uint64_t, std::size_t>> way{{function_.address, 0}};
        while (!way.empty()) {
            auto& [at, next] = way.back();
            const auto& after = blocks_.at(at).after;
            if (next == after.size()) {
                order.push_back(at);
                way.pop_back();
                continue;
            }
            const auto to = after[next++];
            if (blocks_.contains(to) && seen.insert(to).second)
                way.push_back({to, 0});
        }
        std::ranges::reverse(order);
    }
    std::unordered_map<std::uint64_t, std::uint32_t> rank;
    for (std::uint32_t i = 0; i < order.size(); ++i)
        rank[order[i]] = i;
    std::vector<std::vector<std::uint32_t>> before(order.size());
    for (std::uint32_t i = 0; i < order.size(); ++i)
        for (const auto to : blocks_.at(order[i]).after)
            if (const auto found = rank.find(to); found != rank.end())
                before[found->second].push_back(i);
    // The block every way to a block passes through last (Cooper, Harvey and Kennedy).
    std::vector<std::uint32_t> over(order.size(), ir::kNone);
    over[0] = 0;
    for (bool changed = true; changed;) {
        changed = false;
        for (std::uint32_t at = 1; at < order.size(); ++at) {
            auto found = ir::kNone;
            for (auto from : before[at]) {
                if (over[from] == ir::kNone)
                    continue;
                if (found == ir::kNone) {
                    found = from;
                    continue;
                }
                while (from != found) {
                    while (from > found)
                        from = over[from];
                    while (found > from)
                        found = over[found];
                }
            }
            if (over[at] != found)
                over[at] = found, changed = true;
        }
    }
    // A way back to a block that all ways to its source pass through: a loop, of what reaches the
    // source without it.
    std::vector<std::pair<std::uint32_t, std::vector<std::uint32_t>>>
        loops;  // the block it is entered at, its blocks
    for (std::uint32_t head = 0; head < order.size(); ++head) {
        std::vector<std::uint32_t> work;
        for (const auto source : before[head]) {
            auto from = source;
            while (from > head)
                from = over[from];
            if (from == head && source >= head)
                work.push_back(source);
        }
        if (work.empty())
            continue;
        std::set<std::uint32_t> in{head};
        while (!work.empty()) {
            const auto at = work.back();
            work.pop_back();
            if (in.insert(at).second)
                work.append_range(before[at]);
        }
        loops.push_back({head, {in.begin(), in.end()}});
    }
    std::ranges::stable_sort(loops, std::greater{},
                             [](const auto& each) { return each.second.size(); });  // outer first
    for (const auto& [head, members] : loops)
        for (const auto at : members)
            loops_[order[at]].push_back(order[head]);
}

const std::vector<std::uint64_t>& Lifter::loops_of(std::uint64_t address) const {
    static const std::vector<std::uint64_t> none;
    const auto found = loops_.find(address);
    return found == loops_.end() ? none : found->second;
}

std::vector<std::uint64_t> Lifter::entered(std::optional<std::uint64_t> from,
                                           std::uint64_t to) const {
    const auto& into = loops_of(to);
    std::size_t common = 0;
    if (from) {
        const auto& leaving = loops_of(*from);
        while (common < leaving.size() && common < into.size() && leaving[common] == into[common])
            ++common;
    }
    std::vector<std::uint64_t> out(into.begin() + static_cast<std::ptrdiff_t>(common), into.end());
    if (!out.empty() && out.back() == to)
        out.pop_back();  // a loop entered at its header
    return out;
}

void Lifter::find_routes() {
    const auto note = [&](std::optional<std::uint64_t> from, std::uint64_t to) {
        const auto headers = entered(from, to);
        if (headers.empty())
            return;
        const auto [way, made] =
            ways_.try_emplace(to, static_cast<std::uint32_t>(way_to_.size() + 1));
        if (made)
            way_to_.push_back(to);
        for (std::size_t i = 0; i < headers.size(); ++i)
            routes_[headers[i]][way->second] = i + 1 < headers.size() ? headers[i + 1] : to;
    };
    for (const auto each : entries_)
        note({}, each);
    for (const auto& each : resumes_)
        note({}, each.address);
    for (const auto& [start, block] : blocks_)
        for (const auto to : block.after)
            note(start, to);
    if (shared_)  // the block the jumps go by is in no loop
        for (const auto each : landings_)
            note({}, each);
}

ir::Block Lifter::block_to(std::uint64_t address) {
    const auto headers = entered(at_, address);
    if (headers.empty())
        return blocks_.at(address).at;
    const auto [found, made] =
        entering_.try_emplace({headers.front(), ways_.at(address)}, ir::kNone);
    if (made)
        found->second = build_.block();
    return found->second;
}

void Lifter::write_routes() {
    for (const auto& [header, ways] : routes_) {
        build_.open(route_at_.at(header));
        const auto low = ways.begin()->first, high = ways.rbegin()->first;
        const auto never = build_.block();
        std::vector<std::pair<ir::Block, std::vector<Value>>> edges;
        std::vector<std::pair<ir::Block, std::uint64_t>> arriving;
        for (auto way = low; way <= high; ++way) {
            const auto found = ways.find(way);
            if (found == ways.end()) {
                edges.push_back({never, {}});
            } else if (found->second != way_to_[way - 1]) {
                edges.push_back({blocks_.at(found->second).at, {}});  // the header of a loop within
            } else {
                const auto there = build_.block();
                edges.push_back({there, {}});
                arriving.push_back({there, found->second});
            }
        }
        edges.push_back({never, {}});
        build_.choose(two(Op::sub, build_.get(Type::i32, told_), i32(static_cast<int>(low))),
                      edges);
        for (const auto& [there, place] : arriving) {
            build_.open(there);
            build_.set(told_, i32(0));
            build_.jump(blocks_.at(place).at);
        }
        build_.open(never);
        build_.trap();
    }
    for (const auto& [which, block] : entering_) {
        build_.open(block);
        build_.set(told_, i32(static_cast<int>(which.second)));
        build_.jump(blocks_.at(which.first).at);
    }
}

// ── copies of the program ──

bool Lifter::leads(const Target& target) const {
    if (target.callee == ir::kNone || target.imported)
        return false;  // an import begins none but through its function of the module
    if (target.callee >= context_.leads.size())
        return target.callee == context_.starts_copy || context_.is_bound(target.callee);
    return context_.leads[target.callee];
}

std::vector<std::pair<std::int64_t, std::uint32_t>> Lifter::held_variables() const {
    std::vector<std::pair<std::int64_t, std::uint32_t>> out;
    for (std::uint32_t r = 0; r < 10; ++r)
        if (saved_ >> r & 1)
            out.push_back({ir::record::x19 + r, kX + 19 + r});
    out.push_back({ir::record::fp, kX + 29});
    out.push_back({ir::record::sp, kSp});
    for (std::uint32_t k = 0; k < 8; ++k)
        if (saved_ >> (10 + k) & 1)
            out.push_back({ir::record::d8 + k, kVector + 8 + k});
    auto more = ir::record::kept;
    for (const auto& each : resumes_)
        for (const auto& [variable, kept] : each.sets)
            out.push_back({more++, kept});
    return out;
}

void Lifter::hold(Value site) {
    build_.act(Op::hold, Type::i64, {site}, ir::record::site);
    for (const auto& [slot, variable] : held_variables()) {
        const auto type = build_.type_of_local(variable);
        build_.act(Op::hold, type, {build_.get(type, variable)}, slot);
    }
}

// An activation made anew by a copy begun beneath it: `word::resume` gives its record, from which
// what it held is taken back. The activation above it is made anew by the function `next`, and the
// code behind the call this one was in goes on with what that gives.
void Lifter::enter_anew() {
    const auto asked = build_.local(Type::i64);
    build_.set(asked, build_.make(Op::slot_get, Type::i64, {}, ir::word::resume));
    const auto anew = build_.block(), called = build_.block();
    build_.branch(compare(Op::ne, build_.get(Type::i64, asked), i64(0)), anew, called);
    build_.open(anew);
    build_.act(Op::slot_set, Type::i64, {i64(0)}, ir::word::resume);
    const auto record = build_.get(Type::i64, asked);
    for (const auto& [slot, variable] : held_variables())
        build_.set(variable, build_.make(Op::held, build_.type_of_local(variable), {record}, slot));
    if (!resumes_.empty())
        build_.act(Op::protect, Type::none, {build_.make(Op::load, Type::i64, {record}, 16, 8)});
    const auto site = build_.make(Op::held, Type::i64, {record}, ir::record::site);
    hold(site);  // for a copy of the copy, begun above
    const std::array<Value, 1> argument{record};
    const auto results =
        build_.call(context_.next, {{Type::i64}, {Type::i64, Type::i64}}, argument);
    set(0, results), set(1, results + 1);
    after_call();
    std::vector<std::pair<ir::Block, std::vector<Value>>> edges;
    std::vector<std::pair<std::uint64_t, const Handed*>> handed;
    for (const auto each : entries_) {
        const auto flow = flow_at(each - 4);
        const auto across = across_.find(each);
        const auto* those = flow.kind == Flow::call ? handed_to(target_of(context_, flow.target))
                            : across != across_.end() && across->second.moves ? &across->second
                                                                              : nullptr;
        if (those)
            handed.push_back({each, those}), edges.push_back({build_.block(), {}});
        else
            edges.push_back({block_to(each), {}});
    }
    const auto never = build_.block();
    edges.push_back({never, {}});
    build_.choose(trunc(site), edges);
    build_.open(never);
    build_.trap();
    for (std::size_t i = 0, k = 0; const auto each : entries_) {
        if (k < handed.size() && handed[k].first == each) {
            build_.open(edges[i].first);
            take_back(*handed[k++].second);
            build_.jump(block_to(each));
        }
        ++i;
    }
    build_.open(called);  // the call goes on here
}

void Lifter::leave(bool gave_back) {
    if (handed_ && !gave_back)
        hand(handed_->those, build_.get(Type::i64, kSp), x(30));
    for (std::uint32_t k = 0; k < 4; ++k)
        if (written_ >> k & 1)
            build_.act(Op::slot_set, Type::v128, {v(k)}, kVectorSlot + k);
    const std::array<Value, 2> results{x(0), x(1)};
    build_.give(results);
}

// A branch out of the function: what is there is called, and what it gives is given.
void Lifter::tail(std::uint64_t address) {
    if (context_.written)
        return go_by(placed_at(address), false);
    const auto target = target_of(context_, address);
    if (target.callee == ir::kNone) {
        fail("T-1: a branch to an address where no function begins");
        build_.trap();
        return;
    }
    tail_ = true;  // the link register is what this function was given
    call(target);
    tail_ = false;
    // What this function was handed, one that is handed it too gives back to who called this one.
    leave(handed_to(target) != nullptr);
}

// For another activation. Where the address is behind a call that `Context::behind` tells of, the
// function it is in has returned: the rest of it is run here, with the stack pointer where it was,
// and leaves for the address it was itself called from.
void Lifter::leave_to(std::uint32_t address) {
    const auto away = [&](std::uint32_t to) {
        build_.act(Op::leave_to, Type::none, {x(to), build_.get(Type::i64, kSp), x(0), x(1)});
        build_.trap();
    };
    const auto flags = flags_;
    const auto last = now_;
    for (const auto& rest : context_.behind) {
        const auto here = build_.block(), other = build_.block();
        build_.branch(compare(Op::eq, x(address), placed_at(rest.begin)), here, other);
        build_.open(here);
        for (now_ = rest.begin; now_ + 4 < rest.end; now_ += 4)
            instruction(context_.word_at(now_));
        if (const auto flow = flow_of(context_.word_at(now_), now_); flow.kind == Flow::jump) {
            tail_ = true;
            call(target_of(context_, flow.target));
            tail_ = false;
        }
        away(30);
        now_ = last, flags_ = flags;
        build_.open(other);
    }
    away(address);
}

// ── one instruction ──

bool Lifter::instruction(std::uint32_t word) {
    if (word == 0xd503201f)
        return true;
    watch(word);
    if (word == kCallsNext)
        return data_immediate(kLinksNext);
    if ((word & 0xffc00000) == 0xd5000000)
        return system(word);
    if ((word & 0xffe0001f) == 0xd4000001)
        return word == kSystemCall && call_system() || fail("T-6: a system call (svc)");
    // The tags of memory (MTE): what stores and loads them, and what makes an address with one.
    if ((word & 0xff200000) == 0xd9200000 || (word & 0xbfc0c000) == 0x91800000)
        return fail("X: an instruction of MTE");
    const auto group = field(word, 28, 25);
    if ((group & 0xe) == 0x8)
        return data_immediate(word);
    if ((group & 0x5) == 0x4)
        return load_store(word);
    if ((group & 0x7) == 0x5)
        return data_register(word);
    if ((group & 0x7) == 0x7)
        return vector(word);
    if ((word & 0xffff0000) == 0)
        return fail("T-3: a word that is not an instruction (UDF)");
    if (group == 2 || (group == 0 && bit(word, 31)))
        return fail("X: an instruction of SVE or SME");
    return fail("T-3: a word that is not an instruction");
}

// ── the end of a block ──

void Lifter::end_block(const Block& block, const Flow& flow) {
    // Where a successor takes the flags as four bits, they are written so before the block ends.
    if (flags_.what != Flags::unknown && flags_.what != Flags::packed) {
        for (const auto to : block.after)
            if (blocks_[to].flags_in.what == Flags::packed) {
                build_.set(kNzcv, four_bits(flags_));
                break;
            }
    }
    const auto last = block.end - 4;
    now_ = last;
    build_.read_from(context_.base + real_of(last));
    const auto word = word_of(last);
    // Where the block goes: a block of the function; or, for an address outside it, a block that
    // calls what begins there and gives what it gives. A trap is written only where the program
    // cannot arrive: after a call at the end of the function with nothing after it, which does not
    // come back.
    std::vector<std::pair<ir::Block, std::uint64_t>> out_of;
    std::vector<ir::Block> never;
    const auto go_to = [&](std::uint64_t address) -> ir::Block {
        if (inside(address)) {
            if (blocks_.contains(address))
                return block_to(address);
            fail("okbc itself is wrong: no block where a branch goes");
        }
        const auto made = build_.block();
        out_of.push_back({made, address});
        return made;
    };
    // Past the block's last instruction.
    const auto onward = [&](bool after_call) -> ir::Block {
        if (block.end < limit_of(block.begin))
            return go_to(block.end);
        if (context_.function_at.contains(block.end) && word != kSystemCall)
            return go_to(block.end);  // into the function that follows
        if (!after_call && word != kSystemCall)
            fail("the function runs past its end, where no function begins");
        const auto made = build_.block();
        never.push_back(made);
        return made;
    };
    // A way out that takes the stack pointer and the target from the memory goes to another
    // activation: `longjmp`, and an unwinder's last instruction.
    const auto target_register = field(word, 9, 5);
    if (context_.written && (flow.kind == Flow::leave || flow.kind == Flow::jump_register)) {
        go_by(x(target_register), flow.kind == Flow::leave);
        for (const auto& [made, address] : out_of)
            build_.open(made), tail(address);
        return;
    }
    if (replaces_sp_ && (flow.kind == Flow::leave || flow.kind == Flow::jump_register) &&
        (read_from_memory_ >> target_register & 1)) {
        leave_to(target_register);
        return;
    }
    // So does one that has moved the stack pointer by more than the frame, as the compiler that
    // writes `__builtin_eh_return` has it: by nothing where the function returns.
    if (moves_sp_by_ && (flow.kind == Flow::leave || flow.kind == Flow::jump_register)) {
        const auto away = build_.block(), here = build_.block();
        build_.branch(compare(Op::ne, *moves_sp_by_, i64(0)), away, here);
        build_.open(away);
        leave_to(target_register);
        build_.open(here);
    }
    switch (flow.kind) {
        case Flow::jump:
            if (links(last))  // a call of what is put in there
                build_.set(kX + 30, placed_at(real_of(last) + 4));
            build_.jump(go_to(flow.target));
            break;
        case Flow::conditional:
            {
                Value held{};
                if ((word & 0xff000000) == 0x54000000) {
                    held = condition(word & 0xf);
                } else if ((word & 0x7e000000) == 0x34000000) {  // CBZ, CBNZ
                    const bool wide = bit(word, 31);
                    const auto value = reg(field(word, 4, 0), wide);
                    held = compare(bit(word, 24) ? Op::ne : Op::eq, value, wide_constant(wide, 0));
                } else {  // TBZ, TBNZ
                    const auto position = bit(word, 31) << 5 | field(word, 23, 19);
                    const auto value =
                        two(Op::bit_and, x(field(word, 4, 0)),
                            i64(static_cast<std::int64_t>(std::uint64_t{1} << position)));
                    held = compare(bit(word, 24) ? Op::ne : Op::eq, value, i64(0));
                }
                const auto taken = go_to(flow.target), otherwise = onward(false);
                build_.branch(held, taken, otherwise);
                break;
            }
        case Flow::leave:
            leave();
            break;
        case Flow::stop:
            build_.trap();
            break;
        case Flow::jump_register:
            {
                if (refused_.contains(last)) {
                    build_.trap();
                    break;
                }
                const auto address = x(flow.reg);
                if (block.anywhere) {
                    if (!shared_) {
                        jump_anywhere(address);
                    } else {
                        build_.set(jumped_, address);
                        build_.jump(dispatch_);
                    }
                    break;
                }
                if (block.table.empty()) {  // a call that does not come back here
                    tail_ = true;
                    call_through(address);
                    tail_ = false;
                    leave();
                    break;
                }
                const auto high = *std::ranges::max_element(block.table);
                const auto span = (high - block.table_low) / 4 + 1;
                const auto offset = two(Op::sub, address, placed_at(block.table_low));
                const auto number = trunc(two(Op::rotr, offset, i64(2)));
                const auto stop = build_.block();
                std::vector<std::pair<ir::Block, std::vector<Value>>> edges;
                for (std::uint64_t i = 0; i < span; ++i) {
                    const auto target = block.table_low + 4 * i;
                    edges.push_back(
                        {std::ranges::contains(block.table, target) ? block_to(target) : stop, {}});
                }
                edges.push_back({stop, {}});
                build_.choose(number, edges);
                build_.open(stop);
                build_.trap();
                break;
            }
        default:
            {  // the block ends because another begins here, or the function ends
                const bool calls = flow.kind == Flow::call || flow.kind == Flow::call_register;
                if (flow.kind == Flow::call)
                    call_at(flow.target);
                if (flow.kind == Flow::call_register && !describe())
                    call_through(x(flow.reg));
                if (stopped_) {
                    build_.trap();
                    break;
                }
                build_.jump(onward(calls));
                break;
            }
    }
    for (const auto flags = flags_; const auto& [made, address] : out_of) {
        build_.open(made);
        flags_ = flags;
        tail(address);
    }
    for (const auto made : never) {
        build_.open(made);
        build_.trap();
    }
}

void Lifter::write(const Block& block) {
    build_.open(block.at);
    if (block.begin >= block.end) {  // a damaged image's: nothing is there to read
        now_ = block.begin;
        fail("a function where there is no instruction");
        build_.trap();
        return;
    }
    at_ = block.begin;
    if (routes_.contains(block.begin)) {  // a header: it may be told where to go on
        const auto route = build_.block(), body = build_.block();
        route_at_[block.begin] = route;
        build_.branch(compare(Op::ne, build_.get(Type::i32, told_), i32(0)), route, body);
        build_.open(body);
    }
    now_ = block.begin;
    if (const auto here = system_here(); here && context_.image.systems[*here].told &&
                                         std::ranges::contains(loops_of(block.begin), block.begin))
        build_.act(Op::hear, Type::none, {build_.get(Type::i64, kSp)},
                   static_cast<std::int64_t>(context_.base + context_.image.systems[*here].told));
    flags_ = block.flags_in;
    stopped_ = false;
    read_from_memory_ = 0;
    constant_ = 0;
    replaces_sp_ = false;
    moves_sp_by_ = {};
    const auto last = block.end - 4;
    for (auto here = block.begin; here < block.end; here += 4) {
        now_ = here;
        build_.read_from(context_.base + real_of(here));
        const auto word = word_of(here);
        const auto flow = flow_at(here);
        if (flow.kind == Flow::next)
            instruction(word);
        else if (here != last) {
            if (flow.kind != Flow::call)
                flags_ = {};
            if (flow.kind == Flow::call) {
                call_at(flow.target);
                if (!handed_to(target_of(context_, flow.target)))
                    flags_ = {};
            } else if (flow.kind == Flow::call_register) {
                if (!describe())
                    call_through(x(flow.reg));
            } else {
                fail("okbc itself is wrong: a branch in the middle of a block");
            }
        }
        if (stopped_) {
            build_.trap();
            break;
        }
        if (here == last)
            end_block(block, flow);
    }
}

ir::Function Lifter::lift() {
    if (const auto own = context_.function_at.find(function_.address);
        own != context_.function_at.end())
        handed_ = handed_to({own->second});
    find_resumes();
    discover();
    flags_through();
    if (context_.hears || !resumes_.empty() || !entries_.empty())
        find_loops();
    if (!resumes_.empty() || !entries_.empty())
        find_routes();
    build_.read_from(context_.base + function_.address);
    for (auto& [start, block] : blocks_)
        block.at = build_.block();
    if (!routes_.empty()) {
        told_ = build_.local(Type::i32);
        build_.set(told_, i32(0));
    }
    // The first block is where the function begins: with places to come back to, it asks which way
    // in this is.
    if (!resumes_.empty())
        enter_resumes();
    if (!entries_.empty())
        enter_anew();
    for (std::uint32_t r = 0; r < kArguments; ++r)
        build_.set(kX + r, build_.parameter(0, r));
    build_.set(kSp, build_.parameter(0, kArguments));
    for (std::uint32_t k = 0; k < 8; ++k)
        build_.set(kVector + k, build_.make(Op::slot_get, Type::v128, {}, kVectorSlot + k));
    const bool saving = context_.saving.contains(context_.function_at.at(function_.address));
    if (context_.frames || saving) {
        build_.set(kX + 29, build_.make(Op::slot_get, Type::i64, {}, kFrameSlot));
        build_.set(kX + 30, build_.make(Op::slot_get, Type::i64, {}, kLinkSlot));
    }
    // What passes arguments came as they do: one that calls it through a pointer hands it nothing.
    if (handed_)
        take_back(handed_->those.without({(1u << kArguments) - 1, 0xff}),
                  build_.parameter(0, kArguments));
    if (context_.written)
        begin_written();
    if (!resumes_.empty())
        build_.act(Op::protect, Type::none, {build_.parameter(0, kArguments)});
    // What the thread has of an image's variables is about to go: it is asked for again after this.
    for (std::uint32_t i = 0; i < context_.image.systems.size(); ++i)
        if (context_.image.systems[i].leave && context_.image.systems[i].leave == function_.address)
            build_.act(Op::slot_set, Type::i64, {i64(0)}, ir::word::areas + i);
    if (shared_) {
        dispatch_ = build_.block();
        jumped_ = build_.local(Type::i64);
    }
    build_.jump(blocks_.at(function_.address).at);
    for (const auto& [start, block] : blocks_)
        write(block);
    if (shared_ && context_.written) {
        write_ways_on();
    } else if (shared_) {
        at_.reset();
        build_.open(dispatch_);
        build_.read_from(context_.base + function_.address);
        jump_anywhere(build_.get(Type::i64, jumped_));
    }
    write_routes();
    auto function = std::move(build_).finish();
    for (const auto each : entries_)
        function.entries.push_back(context_.base + each);
    for (const auto& each : resumes_)
        function.resumes.push_back(context_.base + each.address);
    if (!resumes_.empty()) {
        // What a way back goes on with stays in variables: the registers a call keeps, and what was
        // kept of them.
        for (std::uint32_t r = 19; r < 30; ++r)
            function.kept.push_back(kX + r);
        function.kept.push_back(kSp);
        for (std::uint32_t k = 8; k < 16; ++k)
            function.kept.push_back(kVector + k);
        for (const auto& each : resumes_)
            for (const auto& [variable, kept] : each.sets)
                function.kept.push_back(kept);
    }
    return function;
}

std::expected<ir::Function, std::string> Lifter::single(std::uint32_t word) {
    now_ = function_.address;
    build_.read_from(now_);
    for (std::uint32_t r = 0; r < 32; ++r)
        build_.set(kX + r, build_.parameter(0, r));  // x0 … x30, sp
    build_.set(kNzcv, build_.parameter(0, 32));
    for (std::uint32_t k = 0; k < 32; ++k)
        build_.set(kVector + k, build_.parameter(0, 33 + k));
    flags_ = {Flags::packed};
    if (flow_of(word, now_).kind != Flow::next)
        return std::unexpected(std::string{"a branch"});
    if (!instruction(word))
        return std::unexpected(problems_.back().second);
    std::vector<Value> results;
    for (unsigned r = 0; r < 31; ++r)
        results.push_back(build_.get(Type::i64, kX + r));
    results.push_back(build_.get(Type::i64, kSp));
    results.push_back(four_bits(flags_));
    for (std::uint32_t k = 0; k < 32; ++k)
        results.push_back(v(k));
    build_.give(results);
    return std::move(build_).finish();
}

}  // namespace okbc::aarch64
