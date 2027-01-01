// The headers of a program that lies at one address, counted from the lowest (fixed.cppm).
module okbc.front;

import std;
import :file;
import :fixed;

namespace okbc::front {

std::expected<Lies, std::string> count_from_lowest(File& file) {
    constexpr std::uint32_t kAtOne = 2, kAtAny = 3;  // ET_EXEC, ET_DYN
    constexpr std::uint64_t kAlign = 65536, kMostAddress = std::uint64_t{1} << 31;
    Lies out{.base = 0,
             .headers = file.get(32, 8),
             .count = static_cast<std::uint32_t>(file.get(56, 2))};
    if (file.get(16, 2) != kAtOne)
        return out;
    if (file.get(54, 2) != kHeaderSize ||
        !file.holds(out.headers, std::uint64_t{out.count} * kHeaderSize))
        return std::unexpected("its program headers cannot be read");
    std::vector<Segment> segments;
    for (std::uint32_t i = 0; i < out.count; ++i)
        segments.push_back(segment_at(file, out.headers + std::uint64_t{i} * kHeaderSize));
    std::uint64_t lowest = kMostAddress, highest = 0;
    for (const auto& each : segments) {
        if (each.type == kInterp || each.type == kDynamic)
            return std::unexpected("it lies at one address and is linked with libraries: of such, "
                                   "only what is linked statically is made an image");
        if (each.type == kLoad && each.size)
            lowest = std::min(lowest, each.address),
            highest = std::max(highest, each.address + each.size);
    }
    lowest = lowest / kAlign * kAlign;
    if (!lowest || highest <= lowest || highest > kMostAddress)
        return std::unexpected("it lies at an address where a translation cannot have it");
    for (auto& each : segments)
        if (each.address >= lowest)
            each.address -= lowest;

    const auto sections = file.get(40, 8), section_count = file.get(60, 2);
    if (!file.holds(sections, section_count * kSectionSize))
        return std::unexpected("its section headers cannot be read");
    for (std::uint64_t i = 0; i < section_count; ++i)
        if (const auto at = sections + i * kSectionSize + 16; file.get(at, 8) >= lowest)
            file.put(at, file.get(at, 8) - lowest, 8);

    // What is added lies at one number in the file and in the memory, as the front end's tables do:
    // the headers, no name, and the dynamic section that says so.
    const auto begin = (std::max<std::uint64_t>(highest - lowest, file.bytes.size()) + kAlign - 1) /
                       kAlign * kAlign;
    const std::uint64_t names = begin + (std::uint64_t{out.count} + 2) * kHeaderSize,
                        strings = names + kSymbolSize, hash = strings + 8, dynamic = hash + 16;
    const std::array<std::pair<std::int64_t, std::uint64_t>, 6> entries{
        {{kHash, hash},
         {kStrtab, strings},
         {kSymtab, names},
         {kStrSize, 1},
         {kSymbolEntrySize, kSymbolSize},
         {0, 0}}};
    const auto end = dynamic + entries.size() * 16;
    segments.push_back({kLoad, kRead | kWrite, begin, begin, end - begin, end - begin, kAlign});
    segments.push_back(
        {kDynamic, kRead | kWrite, dynamic, dynamic, end - dynamic, end - dynamic, 8});
    file.bytes.resize(end);
    for (std::size_t i = 0; i < segments.size(); ++i)
        put_segment(file, begin + i * kHeaderSize, segments[i]);
    file.put(hash, 1, 4), file.put(hash + 4, 1, 4);  // one way in, and the name that is none
    for (std::size_t i = 0; i < entries.size(); ++i)
        file.put(dynamic + i * 16, static_cast<std::uint64_t>(entries[i].first), 8),
            file.put(dynamic + i * 16 + 8, entries[i].second, 8);
    file.put(16, kAtAny, 2);
    file.put(24, file.get(24, 8) - lowest, 8);
    file.put(32, begin, 8);
    file.put(56, segments.size(), 2);
    out.base = lowest;
    return out;
}

}  // namespace okbc::front
