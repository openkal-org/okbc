module okbc.wasm;

import std;
import okbc.ir;
import :code;
import :room;

namespace okbc::wasm {

namespace {

// A chain of calls that takes less than this needs no account of its own: its cost is added to what
// its callers take.
constexpr std::uint32_t kChain = 1024;
// What the engine adds to a frame's values: the return address, the instance, saved registers.
constexpr std::uint32_t kFrameExtra = 128, kSlot = 16;
// The most the check itself has on the stack: the arguments handed on and the address.
constexpr std::uint32_t kCheckStack = 12;

std::uint32_t of(Frame frame) {
    return kSlot * (frame.locals + frame.stack) + kFrameExtra;
}

struct Reader {
    std::span<const std::uint8_t> code;
    std::size_t at{0};
    bool ok{true};

    std::uint8_t byte() {
        if (at >= code.size()) {
            ok = false;
            return 0;
        }
        return code[at++];
    }
    std::uint64_t u() {
        std::uint64_t value = 0;
        for (int shift = 0; ok; shift += 7) {
            const auto each = byte();
            value |= static_cast<std::uint64_t>(each & 0x7f) << shift;
            if (!(each & 0x80))
                break;
        }
        return value;
    }
    void skip(std::size_t count) {
        at += count;
        ok = ok && at <= code.size();
    }
};

// What an instruction of the vector set takes and gives.
std::pair<std::uint32_t, std::uint32_t> vector_shape(std::uint64_t op) {
    constexpr std::array<std::uint16_t, 59> one{
        77,  83,  94,  95,  96,  97,  98,  99,  100, 103, 104, 105, 106, 116, 117,
        122, 124, 125, 126, 127, 128, 129, 131, 132, 135, 136, 137, 138, 148, 160,
        161, 163, 164, 167, 168, 169, 170, 192, 193, 195, 196, 199, 200, 201, 202,
        224, 225, 227, 236, 237, 239, 248, 249, 250, 251, 252, 253, 254, 255,
    };
    if (op == 11 || (op >= 88 && op <= 91))
        return {2, 0};
    if (op == 12)
        return {0, 1};
    if (op <= 10 || op == 92 || op == 93 || (op >= 15 && op <= 22) || op == 24 || op == 25 ||
        op == 27 || op == 29 || op == 31 || op == 33 || (op >= 257 && op <= 260) ||
        std::ranges::binary_search(one, static_cast<std::uint16_t>(op)))
        return {1, 1};
    if (op == 82 || (op >= 261 && op <= 268) || op == 275)
        return {3, 1};
    return {2, 1};
}

}  // namespace

std::optional<std::uint32_t> deepest(std::span<const std::uint8_t> code, const Shapes& shapes) {
    Reader in{code};
    std::uint32_t height = 0, most = 0;
    std::vector<std::uint32_t> blocks{0};  // the height each open block began at
    const auto take = [&](std::uint32_t count) {
        height = height >= blocks.back() + count ? height - count : blocks.back();
    };
    const auto give = [&](std::uint32_t count) { height += count, most = std::max(most, height); };
    const auto move = [&](std::pair<std::uint32_t, std::uint32_t> shape) {
        take(shape.first), give(shape.second);
    };
    const auto gone = [&] { height = blocks.back(); };  // what follows is not reached from here
    const auto memory = [&] { in.u(), in.u(); };
    while (in.ok && in.at < code.size()) {
        const auto op = in.byte();
        switch (op) {
            case 0x00:
            case 0x0f:
                gone();
                break;
            case 0x02:
            case 0x03:
            case 0x06:
                in.skip(1), blocks.push_back(height);
                break;
            case 0x04:
                in.skip(1), take(1), blocks.push_back(height);
                break;
            case 0x05:
                gone();
                break;
            case 0x07:  // catch: the words of the tag, four or one
                {
                    const auto tag = in.u();
                    gone(), give(tag == 0 ? 4 : 1);
                    break;
                }
            case 0x08:
            case 0x09:
                in.u(), gone();
                break;
            case 0x0b:
                if (blocks.size() > 1)
                    height = blocks.back(), blocks.pop_back();
                break;
            case 0x0c:
                in.u(), gone();
                break;
            case 0x0d:
                in.u(), take(1);
                break;
            case 0x0e:
                {
                    for (auto count = in.u(); in.ok && count; --count)
                        in.u();
                    in.u(), take(1), gone();
                    break;
                }
            case 0x10:
                move(shapes.function(static_cast<std::uint32_t>(in.u())));
                break;
            case 0x11:
                {
                    const auto shape = shapes.type(static_cast<std::uint32_t>(in.u()));
                    in.skip(1), take(1), move(shape);
                    break;
                }
            case 0x1a:
                take(1);
                break;
            case 0x1b:
                move({3, 1});
                break;
            case 0x20:
            case 0x23:
                in.u(), give(1);
                break;
            case 0x21:
            case 0x24:
                in.u(), take(1);
                break;
            case 0x22:
                in.u(), move({1, 1});
                break;
            case 0x41:
            case 0x42:
                in.u(), give(1);
                break;
            case 0x43:
                in.skip(4), give(1);
                break;
            case 0x44:
                in.skip(8), give(1);
                break;
            case 0xfc:
                {
                    const auto sub = in.u();
                    if (sub <= 7)
                        move({1, 1});
                    else if (sub == 8 || sub == 10)
                        in.u(), in.u(), take(3);
                    else if (sub == 11)
                        in.u(), take(3);
                    else if (sub == 9)
                        in.u();
                    else if (sub == 19 || sub == 20)
                        move({4, 2});
                    else if (sub == 21 || sub == 22)
                        move({2, 2});
                    else
                        return std::nullopt;
                    break;
                }
            case 0xfd:
                {
                    const auto sub = in.u();
                    if (sub <= 11 || sub == 92 || sub == 93)
                        memory();
                    else if (sub == 12 || sub == 13)
                        in.skip(16);
                    else if (sub >= 21 && sub <= 34)
                        in.skip(1);
                    else if (sub >= 84 && sub <= 91)
                        memory(), in.skip(1);
                    move(vector_shape(sub));
                    break;
                }
            case 0xfe:
                {
                    const auto sub = in.u();
                    if (sub == 0x03) {
                        in.skip(1);
                        break;
                    }
                    memory();
                    if (sub >= 0x10 && sub <= 0x16)
                        move({1, 1});
                    else if (sub >= 0x17 && sub <= 0x1d)
                        take(2);
                    else if (sub >= 0x48 && sub <= 0x4e)
                        move({3, 1});
                    else if (sub == 0x01 || sub == 0x02)
                        move({3, 1});
                    else
                        move({2, 1});
                    break;
                }
            default:
                if (op >= 0x28 && op <= 0x35)
                    memory(), move({1, 1});
                else if (op >= 0x36 && op <= 0x3e)
                    memory(), take(2);
                else if (op == 0x45 || op == 0x50 || (op >= 0x67 && op <= 0x69) ||
                         (op >= 0x79 && op <= 0x7b) || (op >= 0x8b && op <= 0x91) ||
                         (op >= 0x99 && op <= 0x9f) || (op >= 0xa7 && op <= 0xc4))
                    move({1, 1});
                else if (op >= 0x46 && op <= 0xa6)
                    move({2, 1});
                else
                    return std::nullopt;
                break;
        }
    }
    return in.ok ? std::optional{most} : std::nullopt;
}

std::vector<std::uint32_t> costs(const ir::Module& all, std::size_t guest,
                                 const std::map<std::uint64_t, std::uint32_t>& callable,
                                 std::span<const ir::Data> data, std::span<const Calls> made,
                                 const std::set<std::uint32_t>& in_code,
                                 std::span<const Frame> frames, std::uint32_t slot) {
    const auto count = static_cast<std::uint32_t>(all.functions.size());
    const auto through = count;  // a node for every call through an address
    // The function a call through an address reaches in place of one that was narrowed, and whether
    // a function is such.
    std::vector<std::uint32_t> thunk(count, ir::kNone);
    std::vector<bool> is_thunk(count, false), reachable(count, false);
    for (std::uint32_t f = 0; f < guest; ++f) {
        const auto found = callable.find(all.functions[f].address);
        if (found == callable.end())
            continue;
        reachable[f] = true;
        if (found->second != f)
            thunk[f] = found->second;
    }
    for (std::uint32_t f = 0; f < guest; ++f)
        if (thunk[f] != ir::kNone)
            is_thunk[thunk[f]] = true;

    // The functions whose address the program has: in its code, or in its data.
    auto taken = in_code;
    for (const auto& segment : data)
        for (std::size_t at = (8 - segment.address % 8) % 8; at + 8 <= segment.bytes.size();
             at += 8) {
            std::uint64_t word = 0;
            for (int k = 7; k >= 0; --k)
                word = word << 8 | std::to_integer<std::uint8_t>(
                                       segment.bytes[at + static_cast<std::size_t>(k)]);
            if (const auto found = callable.find(word); found != callable.end())
                taken.insert(found->second);
        }

    std::vector<std::vector<std::uint32_t>> calls(count + 1);
    for (std::uint32_t f = 0; f < count; ++f) {
        calls[f] = made[f].direct;
        if (made[f].through)
            calls[f].push_back(through), calls[f].push_back(slot);
    }
    calls[through].assign(taken.begin(), taken.end());

    // What a call through an address reaches keeps an account, as far as it can be on a cycle at
    // all (it calls on to something that calls): this cuts every cycle that goes through such a
    // call, and what is left of cycles are those of direct calls, found next.
    std::vector<bool> accounted(count, false);
    const auto calls_on = [&](std::uint32_t f) {
        return std::ranges::any_of(calls[f],
                                   [&](std::uint32_t g) { return g < guest || g == through; });
    };
    for (const auto t : taken) {
        if (is_thunk[t]) {
            for (const auto g : calls[t])
                if (g < guest && calls_on(g))
                    accounted[g] = true;
        } else if (t < guest && calls_on(t)) {
            accounted[t] = true;
        }
    }

    std::vector<std::uint32_t> cost(count, 0), chain(count + 1, 0);
    std::vector<bool> keeping(count, false);  // an account of its own
    std::vector<std::uint32_t> number(count + 1, ir::kNone), lowest(count + 1, 0),
        component(count + 1, ir::kNone), opened;
    std::vector<std::pair<std::uint32_t, std::size_t>>
        path;  // a node and the next of its calls to follow
    std::uint32_t next = 0, components = 0;
    const auto enter = [&](std::uint32_t f) {
        number[f] = lowest[f] = next++;
        opened.push_back(f);
        path.push_back({f, 0});
    };
    // The most a call from `f` takes before something takes an account of its own.
    const auto below = [&](std::uint32_t f) {
        std::uint32_t most = 0;
        for (const auto g : calls[f])
            most = std::max(most, chain[g]);
        return most;
    };
    // A component is complete, and everything it calls outside it has been looked at.
    const auto settle = [&](std::span<const std::uint32_t> members) {
        const bool cycle =
            members.size() > 1 || std::ranges::contains(calls[members.front()], members.front());
        std::vector<std::uint32_t> checked;
        const auto keeps = [&](std::uint32_t f) {
            checked.push_back(f);
            keeping[f] = true;
        };
        for (const auto f : members)
            if ((cycle || (f < count && accounted[f])) && f < guest && !is_thunk[f] && reachable[f])
                keeps(f);
        const auto is_checked = [&](std::uint32_t f) { return f < count && keeping[f]; };
        // Those that keep no account: the thunks first, since a call through an address goes by
        // them.
        for (const auto f : members)
            if (f != through && is_thunk[f])
                chain[f] = of(frames[f]) + below(f);
        if (std::ranges::contains(members, through)) {
            std::uint32_t most = 0;
            for (const auto g : calls[through])
                if (component[g] != components)
                    most = std::max(most, chain[g]);
            chain[through] = most;
        }
        for (const auto f : members)
            if (f != through && !is_thunk[f] && !is_checked(f))
                chain[f] = of(frames[f]) + below(f);
        if (!cycle && members.front() != through) {
            const auto f = members.front();
            if (f < guest && !is_thunk[f] && reachable[f] && !is_checked(f) && chain[f] > kChain)
                keeps(f), chain[f] = 0;
        }
        for (const auto f : checked) {
            chain[f] = 0;
            const Frame frame{frames[f].locals + 2, std::max(frames[f].stack + 2, kCheckStack)};
            cost[f] = of(frame) + below(f) + (thunk[f] != ir::kNone ? of(frames[thunk[f]]) : 0);
        }
    };
    std::vector<std::uint32_t> members;
    for (std::uint32_t root = 0; root <= count; ++root) {
        if (number[root] != ir::kNone)
            continue;
        enter(root);
        while (!path.empty()) {
            const auto f = path.back().first;
            if (const auto at = path.back().second++; at < calls[f].size()) {
                const auto g = calls[f][at];
                if (g < count && accounted[g])
                    continue;  // a cycle through it is cut there
                if (number[g] == ir::kNone)
                    enter(g);
                else if (component[g] == ir::kNone)
                    lowest[f] = std::min(lowest[f], number[g]);
                continue;
            }
            path.pop_back();
            if (!path.empty())
                lowest[path.back().first] = std::min(lowest[path.back().first], lowest[f]);
            if (lowest[f] != number[f])
                continue;
            members.clear();
            for (std::uint32_t g = ir::kNone; g != f;) {
                g = opened.back();
                opened.pop_back();
                component[g] = components;
                members.push_back(g);
            }
            settle(members);
            ++components;
        }
    }
    return cost;
}

Code with_room(const Body& body, std::uint32_t parameters, const Places& places, std::uint32_t cost,
               std::uint32_t room, const Code& address, std::uint32_t deeper) {
    const auto held = parameters + static_cast<std::uint32_t>(
                                       body.declared.size());  // what is left after the cost
    const bool second =
        places.gives.size() == 1 && places.gives[0] == 1;  // the second result alone is given
    auto declared = body.declared;
    declared.push_back(ir::Type::i32);
    if (second)
        declared.push_back(ir::Type::i64);

    // The local `held` keeps the room as it was: put back on the way out, and less the cost where
    // the body goes on.
    Code restore;
    restore.byte(0x20), restore.u(held), restore.byte(0x24), restore.u(room);
    Code taking;
    taking.byte(0x20), taking.u(held);
    taking.byte(0x41), taking.s(static_cast<std::int32_t>(cost));
    taking.byte(0x6b), taking.byte(0x24), taking.u(room);

    Code code;
    code.byte(0x23), code.u(room), code.byte(0x22), code.u(held);
    code.byte(0x41), code.s(static_cast<std::int32_t>(cost));
    code.op({0x48, 0x04, 0x40});  // less is left than it takes
    for (std::uint32_t place = 0; place < 10; ++place) {
        const auto found = std::ranges::find(places.takes, place);
        if (found != places.takes.end())
            code.byte(0x20), code.u(static_cast<std::uint32_t>(found - places.takes.begin()));
        else
            code.op({0x42, 0x00});
    }
    code.append(address);
    code.byte(0x10), code.u(deeper);
    if (places.gives.empty())
        code.op({0x1a, 0x1a});
    else if (places.gives.size() == 1 && !second)
        code.byte(0x1a);
    else if (second)
        code.byte(0x21), code.u(held + 1), code.byte(0x1a), code.byte(0x20), code.u(held + 1);
    code.byte(0x0f), code.byte(0x0b);
    code.append(taking);

    // The body, with the room put back before each way out and set again where an activation is
    // come back into.
    std::size_t from = 0, r = 0, c = 0;
    const auto& bytes = body.code.bytes;
    while (r < body.returns.size() || c < body.caught.size()) {
        const bool out = c == body.caught.size() ||
                         (r < body.returns.size() && body.returns[r] < body.caught[c]);
        const auto to = out ? body.returns[r++] : body.caught[c++];
        code.bytes.insert(code.bytes.end(), bytes.begin() + static_cast<std::ptrdiff_t>(from),
                          bytes.begin() + static_cast<std::ptrdiff_t>(to));
        from = to;
        code.append(out ? restore : taking);
    }
    code.bytes.insert(code.bytes.end(), bytes.begin() + static_cast<std::ptrdiff_t>(from),
                      bytes.end());

    Code whole = locals_of(declared);
    whole.append(code);
    return whole;
}

namespace {

// Writing and reading the block whose address is the local `block`: an `i64`, or a vector.
void reach(Code& code, std::uint32_t block) {
    code.byte(0x20), code.u(block), code.byte(0xa7);
}
void load(Code& code, std::uint32_t offset, bool vector = false) {
    if (vector)
        code.op({0xfd, 0x00, 0x03});
    else
        code.op({0x29, 0x03});
    code.u(offset);
}
void store(Code& code, std::uint32_t offset, bool vector = false) {
    if (vector)
        code.op({0xfd, 0x0b, 0x03});
    else
        code.op({0x37, 0x03});
    code.u(offset);
}

// The words of the task into the block, and out of it.
void save_words(Code& code, const Words& words, std::uint32_t block) {
    std::uint32_t offset = Handed::words;
    for (std::uint32_t word = 0; word < Words::handed_on; ++word) {
        const bool vector = Words::vector(word);
        reach(code, block);
        if (words.has(word))
            code.byte(0x23), code.u(words.first + word);
        else
            code.op({0x42, 0x00});
        store(code, offset, vector);
        offset += vector ? 16 : 8;
    }
}
void restore_words(Code& code, const Words& words, std::uint32_t block) {
    std::uint32_t offset = Handed::words;
    for (std::uint32_t word = 0; word < Words::handed_on; ++word) {
        const bool vector = Words::vector(word);
        if (words.has(word))
            reach(code, block), load(code, offset, vector), code.byte(0x24),
                code.u(words.first + word);
        offset += vector ? 16 : 8;
    }
}

}  // namespace

Code deeper_enter(const Words& words, std::uint32_t deeper, bool leaves, bool copies) {
    constexpr std::uint32_t kStack = 9, kAddress = 10, kBlock = 11;
    constexpr auto handed = Words::handed();
    Code code = locals_of(std::array{ir::Type::i64});
    // Below the caller's stack pointer and what may be handed on under it, aligned to 16.
    code.byte(0x20), code.u(kStack), code.byte(0x42), code.s(ir::handed_below + handed.size),
        code.byte(0x7d), code.byte(0x42), code.s(-16), code.byte(0x83);
    code.byte(0x21), code.u(kBlock);
    reach(code, kBlock), code.byte(0x20), code.u(kAddress), code.byte(0xad),
        store(code, handed.address);
    for (std::uint32_t k = 0; k < 10; ++k)
        reach(code, kBlock), code.byte(0x20), code.u(k), store(code, handed.arguments + 8 * k);
    save_words(code, words, kBlock);
    code.byte(0x20), code.u(kBlock), code.byte(0x10), code.u(deeper);
    restore_words(code, words, kBlock);
    // What passed where the call was made passes here as well: a `leave.to` (1), a copy (2).
    const auto passed = [&](std::uint8_t status, std::uint32_t tag, std::uint32_t count) {
        reach(code, kBlock), load(code, handed.status);
        code.byte(0x42), code.s(status), code.op({0x51, 0x04, 0x40});
        for (std::uint32_t k = 0; k < count; ++k)
            reach(code, kBlock), load(code, handed.payload + 8 * k);
        code.byte(0x08), code.u(tag), code.byte(0x0b);
    };
    if (leaves)
        passed(1, 0, 4);
    if (copies)
        passed(2, 1, 1);
    reach(code, kBlock), load(code, handed.results);
    reach(code, kBlock), load(code, handed.results + 8);
    code.byte(0x0b);
    return code;
}

Code continued(const Words& words, std::uint32_t type, std::uint32_t slot_of, std::uint8_t table,
               bool leaves, bool copies, std::uint32_t room, std::uint32_t here) {
    constexpr std::uint32_t kBlock = 0, kFirst = 1, kSecond = 2, kPayload = 3, kLeft = 7;
    constexpr auto handed = Words::handed();
    Code code = locals_of(std::array{ir::Type::i64, ir::Type::i64, ir::Type::i64, ir::Type::i64,
                                     ir::Type::i64, ir::Type::i64, ir::Type::i32});
    // The room of this instance, whatever it had before is put back.
    code.byte(0x23), code.u(here), code.byte(0x21), code.u(kLeft);
    code.byte(0x23), code.u(room), code.byte(0x24), code.u(here);
    // What is read of the block is read before the call, what is written is written after it: the
    // call's frames lie below the stack pointer, over the block.
    restore_words(code, words, kBlock);
    for (std::uint32_t word = ir::word::areas; word < words.count; ++word)
        code.op({0x42, 0x00, 0x24}), code.u(words.first + word);  // what this thread has: not known
    if (leaves || copies)
        code.op({0x06, 0x40});
    for (std::uint32_t k = 0; k < 10; ++k)
        reach(code, kBlock), load(code, handed.arguments + 8 * k);
    reach(code, kBlock), load(code, handed.address), code.byte(0x10), code.u(slot_of);
    code.byte(0x11), code.u(type), code.byte(table);
    code.byte(0x21), code.u(kSecond), code.byte(0x21), code.u(kFirst);
    reach(code, kBlock), code.op({0x42, 0x00}), store(code, handed.status);
    const auto caught = [&](std::uint8_t status, std::uint32_t tag, std::uint32_t count) {
        code.byte(0x07), code.u(tag);
        for (std::uint32_t k = count; k-- > 0;)
            code.byte(0x21), code.u(kPayload + k);
        reach(code, kBlock), code.byte(0x42), code.s(status), store(code, handed.status);
        for (std::uint32_t k = 0; k < count; ++k)
            reach(code, kBlock), code.byte(0x20), code.u(kPayload + k),
                store(code, handed.payload + 8 * k);
    };
    if (leaves)
        caught(1, 0, 4);
    if (copies)
        caught(2, 1, 1);
    if (leaves || copies)
        code.byte(0x0b);
    save_words(code, words, kBlock);
    reach(code, kBlock), code.byte(0x20), code.u(kFirst), store(code, handed.results);
    reach(code, kBlock), code.byte(0x20), code.u(kSecond), store(code, handed.results + 8);
    code.byte(0x20), code.u(kLeft), code.byte(0x24), code.u(here);
    code.byte(0x0b);
    return code;
}

}  // namespace okbc::wasm
