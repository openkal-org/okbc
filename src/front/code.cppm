// The instructions the front end writes.
module okbc.front:code;

import std;

namespace okbc::front {

// Instructions written one after another, at the address of the next.
struct Code {
    std::uint64_t at{0};
    std::vector<std::uint32_t> words;

    void word(std::uint32_t value) {
        words.push_back(value), at += 4;
    }
    static std::uint32_t split(std::int64_t offset) {
        return static_cast<std::uint32_t>((offset & 3) << 29 | ((offset >> 2) & 0x7ffff) << 5);
    }
    void adr(unsigned to, std::uint64_t target) {
        word(0x10000000 | split(static_cast<std::int64_t>(target - at)) | to);
    }
    // The page of `target` into `to`; what is left of it is added by the instruction after.
    void page(unsigned to, std::uint64_t target) {
        word(0x90000000 |
             split((static_cast<std::int64_t>(target & ~0xfffull) -
                    static_cast<std::int64_t>(at & ~0xfffull)) >>
                   12) |
             to);
    }
    void address(unsigned to, std::uint64_t target) {
        page(to, target),
            word(0x91000000 | static_cast<std::uint32_t>(target & 0xfff) << 10 | to << 5 | to);
    }
    // The word of memory at `target` into `to`, by way of x16.
    void load(unsigned to, std::uint64_t target) {
        page(16, target);
        word(0xf9400000 | static_cast<std::uint32_t>((target & 0xfff) / 8) << 10 | 16u << 5 | to);
    }
    void branch(std::uint64_t target) {
        word(0x14000000 | static_cast<std::uint32_t>((target - at) >> 2 & 0x3ffffff));
    }
    void call_register(unsigned which) {
        word(0xd63f0000 | which << 5);
    }
    // Filled with what stops, to the number of words a piece takes.
    void fill(std::size_t count) {
        while (words.size() < count)
            word(0xd4200000);  // brk
    }
};

}  // namespace okbc::front
