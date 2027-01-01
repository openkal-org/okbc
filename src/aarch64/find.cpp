// Where the functions of an image that does not record them begin. The front end of a program built
// without tables of its frames asks it, and records what it finds in the image it writes; the
// decoder itself does not guess.
module;

module okbc.aarch64;

import std;
import okbc.image;
import :lifter;

namespace okbc::aarch64 {

namespace {

struct Text {
    const image::Image& image;

    bool holds(std::uint64_t address) const {
        return address % 4 == 0 && image.in_code(address) && address + 4 <= image.memory.size();
    }
    std::uint32_t word(std::uint64_t address) const {
        std::uint32_t out = 0;
        if (address + 4 <= image.memory.size())
            std::memcpy(&out, image.memory.data() + address, 4);
        return out;
    }
    // A stub of the procedure linkage table is no function: a call to it is a call of what it
    // stands for.
    bool stub(std::uint64_t address) const {
        if (word(address) == 0xd503245f)
            address += 4;  // BTI c
        return (word(address) & 0x9f00001f) == 0x90000010 &&
               (word(address + 4) & 0xffc003ff) == 0xf9400211;
    }
    std::uint64_t end_of(std::uint64_t address) const {
        for (const auto& range : image.code)
            if (range.holds(address))
                return range.end;
        return address;
    }
};

// The address an ADR, or an ADRP and the ADD after it, make; nothing for another word.
std::optional<std::uint64_t> made_address(const Text& text, std::uint64_t at) {
    const auto word = text.word(at);
    const auto offset = sign_extend(field(word, 23, 5) << 2 | field(word, 30, 29), 21);
    if ((word & 0x9f000000) == 0x10000000)
        return at + static_cast<std::uint64_t>(offset);  // ADR
    if ((word & 0x9f000000) != 0x90000000)
        return std::nullopt;  // ADRP
    const auto page = (at & ~std::uint64_t{0xfff}) + static_cast<std::uint64_t>(offset * 4096);
    const auto rd = field(word, 4, 0);
    for (std::uint64_t next = at + 4; next <= at + 16; next += 4) {
        const auto add = text.word(next);
        if ((add & 0xffc00000) == 0x91000000 && field(add, 9, 5) == rd)
            return page + field(add, 21, 10);
        if (field(add, 4, 0) == rd)
            break;
    }
    return std::nullopt;
}

// Whether what an ADR makes is the place a switch counts its cases from: the word after the branch
// that goes there.
bool switch_base(const Text& text, std::uint64_t at, std::uint64_t target) {
    for (std::uint64_t next = at + 4; next <= at + 24; next += 4)
        if (flow_of(text.word(next), next).kind == Flow::jump_register)
            return target == next + 4;
    return false;
}

}  // namespace

// Whether instructions stand around an address: constants may lie among them, whose addresses are
// made as those of functions are, and which read as branches here and there. What is looked at goes
// from the last way out before it, or from `begin`, to the next one.
bool is_code(const image::Image& image, std::uint64_t begin, std::uint64_t address) {
    const Text text{image};
    constexpr std::uint64_t kLooked = 64 * 4;
    const auto goes_away = [&](std::uint64_t at) {
        const auto kind = flow_of(text.word(at), at).kind;
        return kind == Flow::jump || kind == Flow::leave || kind == Flow::stop ||
               kind == Flow::jump_register;
    };
    auto from = address;
    while (from > begin && address - from < kLooked && !goes_away(from - 4))
        from -= 4;
    for (auto at = from; text.holds(at) && at < address + kLooked; at += 4) {
        if (const auto read = lift_one(text.word(at), at); !read && read.error().starts_with("T-3"))
            return false;
        if (at >= address && goes_away(at))
            break;
    }
    return true;
}

std::vector<std::uint64_t> functions_by_descent(const image::Image& image) {
    const Text text{image};
    std::set<std::uint64_t> starts;
    // Where the program records a function with its extent, what lies within is a place of that
    // function and no function: a table of its labels points there. The descent is for what no
    // extent covers, and for where a function is entered from outside: by a call, or by a branch
    // of another.
    const auto recorded = [&](std::uint64_t address) -> const image::Function* {
        const auto after =
            std::ranges::upper_bound(image.functions, address, {}, &image::Function::address);
        if (after == image.functions.begin())
            return nullptr;
        const auto& function = *std::prev(after);
        return address == function.address || address - function.address < function.size ? &function
                                                                                         : nullptr;
    };
    const auto within = [&](std::uint64_t address) {
        const auto* function = recorded(address);
        return function && address != function->address;
    };
    const auto add = [&](std::uint64_t address) {
        if (text.holds(address) && !text.stub(address) && !starts.contains(address) &&
            !within(address) && (recorded(address) || is_code(image, address, address)))
            starts.insert(address);
    };
    for (const auto& function : image.functions)
        add(function.address);
    // Where a program begins, a few instructions take the stack as the system left it, and go to a
    // function, which may lie right behind them.
    constexpr unsigned kMostBefore = 16;
    for (unsigned i = 0; image.entry && i < kMostBefore && text.holds(image.entry + 4 * i); ++i)
        if (const auto at = image.entry + 4 * i; text.word(at) >> 26 == 5) {  // B
            add(flow_of(text.word(at), at).target);
            break;
        }
    // The pointers of an image that holds at one address are words that read as addresses of it,
    // and a few are none: the end of a name, two small numbers. One of code is a function's only
    // where no other function goes on into it, which is asked when the others are known.
    std::vector<std::uint64_t> doubtful;
    for (const auto& pointer : image.pointers)
        if (pointer.import_index != image::kNone || pointer.absolute)
            continue;
        else if (image.only_at)
            doubtful.push_back(pointer.value);
        else
            add(pointer.value);
    for (const auto& range : image.code)
        for (auto at = range.begin; at + 4 <= range.end && at + 4 <= image.memory.size(); at += 4) {
            const auto word = text.word(at);
            const auto flow = flow_of(word, at);
            // What is called is a function, wherever it lies.
            if (flow.kind == Flow::call && text.holds(flow.target) && !text.stub(flow.target) &&
                !starts.contains(flow.target) && is_code(image, range.begin, at))
                starts.insert(flow.target);
            if (word == 0xa9bf7bf0)
                starts.insert(at);  // the head of the procedure linkage table
            if (const auto made = made_address(text, at); made && !switch_base(text, at, *made))
                add(*made);
        }
    // A branch out of the function it is in goes to where one begins, which may show more.
    const auto follow = [&] {
        for (bool more = true; more;) {
            more = false;
            std::vector<std::uint64_t> found;
            for (auto each = starts.begin(); each != starts.end(); ++each) {
                const auto after = std::next(each);
                const auto end =
                    std::min(text.end_of(*each), after == starts.end()
                                                     ? std::numeric_limits<std::uint64_t>::max()
                                                     : *after);
                for (auto at = *each; at < end; at += 4) {
                    const auto flow = flow_of(text.word(at), at);
                    if (flow.kind != Flow::jump && flow.kind != Flow::conditional)
                        continue;
                    if (flow.target >= *each && flow.target < end)
                        continue;
                    if (text.holds(flow.target) && !text.stub(flow.target) &&
                        !starts.contains(flow.target) &&
                        !(within(flow.target) && recorded(flow.target) == recorded(at)) &&
                        is_code(image, *each, at) && is_code(image, flow.target, flow.target))
                        found.push_back(flow.target);
                }
            }
            for (const auto address : found)
                more = starts.insert(address).second || more;
        }
    };
    follow();
    std::unordered_set<std::uint64_t> walked, gone_on_to;
    const auto walk = [&](std::uint64_t start) {
        const auto after = starts.upper_bound(start);
        const auto end =
            after == starts.end() ? text.end_of(start) : std::min(text.end_of(start), *after);
        std::vector<std::uint64_t> work{start};
        while (!work.empty()) {
            auto at = work.back();
            work.pop_back();
            for (bool on = true; on && at < end && walked.insert(at).second; at += 4) {
                const auto flow = flow_of(text.word(at), at);
                const bool branches = flow.kind == Flow::jump || flow.kind == Flow::conditional;
                if (branches && flow.target > start && flow.target < end)
                    gone_on_to.insert(flow.target), work.push_back(flow.target);
                // What is called may not come back, and then another function may stand here.
                on = flow.kind == Flow::next || flow.kind == Flow::conditional ||
                     flow.kind == Flow::call || flow.kind == Flow::call_register;
                if (flow.kind == Flow::next || flow.kind == Flow::conditional)
                    gone_on_to.insert(at + 4);
            }
        }
    };
    if (!doubtful.empty()) {
        for (const auto start : starts)
            walk(start);
        std::ranges::sort(doubtful);
        for (const auto address : doubtful) {
            const auto before = starts.size();
            if (!gone_on_to.contains(address))
                add(address);
            if (starts.size() != before)
                walk(address);
        }
        follow();
    }
    return {starts.begin(), starts.end()};
}

}  // namespace okbc::aarch64
