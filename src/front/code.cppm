// The instructions the front end writes.
module okbc.front:code;

import std;

namespace okbc::front {

// What branches where a condition holds, for `Code::branches`; and where it does not go on.
constexpr std::uint32_t kEqual = 0x54000000, kNotEqual = 0x54000001, kHigherOrSame = 0x54000002;
constexpr std::uint32_t not_zero(unsigned reg, bool wide) {
    return (wide ? 0xb5000000 : 0x35000000) | reg;
}
constexpr std::uint32_t is_zero(unsigned reg, bool wide) {
    return (wide ? 0xb4000000 : 0x34000000) | reg;
}
constexpr std::uint32_t kStop = 0xd4200000;  // brk
constexpr std::uint32_t kReturn = 0xd65f03c0;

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
    // The word that was written at an address.
    std::uint32_t& written(std::uint64_t address) {
        return words[words.size() - (at - address) / 4];
    }
    void call(std::uint64_t target) {
        word(0x94000000 | static_cast<std::uint32_t>((target - at) >> 2 & 0x3ffffff));
    }
    void call_register(unsigned which) {
        word(0xd63f0000 | which << 5);
    }
    // A number of 32 bits, in two instructions whatever it is.
    void constant(unsigned to, std::uint64_t value) {
        word(0xd2800000 | static_cast<std::uint32_t>(value & 0xffff) << 5 | to);
        word(0xf2a00000 | static_cast<std::uint32_t>(value >> 16 & 0xffff) << 5 | to);
    }
    // An instruction that branches where its condition holds, its way not known yet; and where it
    // goes.
    std::size_t branches(std::uint32_t operation) {
        word(operation);
        return words.size() - 1;
    }
    void arrives(std::size_t from) {
        words[from] |= static_cast<std::uint32_t>(words.size() - from) << 5;
    }
    // Filled with what stops, to the number of words a piece takes.
    void fill(std::size_t count) {
        while (words.size() < count)
            word(kStop);
    }
};

}  // namespace okbc::front
