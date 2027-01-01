// Code that a program wrote into its memory as it ran, as an image: nothing records its functions,
// so they are what the places it is entered at lead to: none of them is a module that has nothing,
// and asks for all. What else lies there, which may be older code, other code or none, is not
// looked at.
module;

module okbc.aarch64;

import std;
import okbc.image;
import :lifter;

namespace okbc::aarch64 {

std::expected<image::Image, Gap> written(std::span<const std::byte> bytes, std::uint64_t at,
                                         std::span<const std::uint64_t> entries) {
    const auto refuse = [](std::uint64_t address, std::string what) {
        return std::unexpected(Gap{{}, address, "", std::move(what)});
    };
    constexpr std::uint64_t kUnit = 65536, kMost = std::uint64_t{1} << 31;
    if (at % 4 || at < kUnit || at > kMost || bytes.size() > kMost - at)
        return refuse(at, "code does not lie at this address in a program's memory");
    // The image begins with the unit of memory the code begins in; what lies before the code there
    // is not the code's.
    const auto base = at / kUnit * kUnit, begin = at - base, end = begin + bytes.size() / 4 * 4;
    image::Image out;
    out.memory.assign(begin, std::byte{0});
    out.memory.append_range(bytes);
    out.code.push_back({begin, end});
    const auto word = [&](std::uint64_t address) {
        std::uint32_t read = 0;
        std::memcpy(&read, out.memory.data() + address, 4);
        return read;
    };
    std::set<std::uint64_t> starts;
    for (const auto entry : entries) {
        if (entry % 4 || entry < at || entry - base >= end)
            return refuse(entry, "no instruction of the code lies at this address");
        starts.insert(entry - base);
    }

    // Each function goes as far as its instructions do, up to where another begins. A call, and a
    // branch to what lies before a function or behind the next, shows where another begins.
    std::map<std::uint64_t, std::uint64_t> ends;
    for (bool more = true; more;) {
        more = false;
        ends.clear();
        for (auto each = starts.begin(); each != starts.end(); ++each) {
            const auto start = *each;
            const auto next = std::next(each) == starts.end() ? end : *std::next(each);
            std::set<std::uint64_t> seen;
            std::vector<std::uint64_t> work{start};
            bool anywhere = false;
            const auto go = [&](std::uint64_t target) {
                if (target >= start && target < next)
                    work.push_back(target);
                else if (target >= begin && target < end && target % 4 == 0)
                    more = starts.insert(target).second || more;
            };
            while (!work.empty()) {
                auto here = work.back();
                work.pop_back();
                for (bool on = true; on && here < next && seen.insert(here).second; here += 4) {
                    const auto flow = flow_of(word(here), here);
                    if (flow.kind == Flow::jump || flow.kind == Flow::conditional)
                        go(flow.target);
                    if (flow.kind == Flow::call && flow.target >= begin && flow.target < end)
                        more = starts.insert(flow.target).second || more;
                    anywhere = anywhere || flow.kind == Flow::jump_register;
                    on = flow.kind != Flow::jump && flow.kind != Flow::leave &&
                         flow.kind != Flow::stop && flow.kind != Flow::jump_register;
                }
            }
            // A jump through a register may go to instructions that nothing else leads to.
            ends[start] = anywhere ? next : *seen.rbegin() + 4;
            if (more)
                break;
        }
    }
    for (const auto& [start, stop] : ends)
        out.functions.push_back({.address = start, .size = stop - start, .name = {}});
    return out;
}

}  // namespace okbc::aarch64
