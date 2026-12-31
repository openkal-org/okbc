// The instructions the front end writes, and the pieces of them that keep a library's
// thread-local variables.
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

// What a library's thread-local variables are kept by: the block a thread makes at its first use,
// the data it begins with, and where the program keeps the addresses of the C library's functions
// and two words of the front end's own, a `pthread_once_t` and a `pthread_key_t`.
struct Block {
    std::uint64_t data{0}, filled{0}, size{0};  // the data and its bytes; the bytes of a block
    std::uint64_t once{0};                      // the word of the two
    std::uint64_t pthread_once{0}, pthread_key_create{0}, pthread_getspecific{0},
        pthread_setspecific{0}, calloc{0}, memcpy{0}, free{0};  // words that hold them
};
constexpr std::uint32_t kKeyWords = 8, kFindWords = 112;

// Makes the key, with `free` for what a thread that ends leaves of it: run once, by
// `pthread_once`.
void make_key(Code& code, const Block& block);
// What a descriptor of `R_AARCH64_TLSDESC` is made to call, at `key` the piece above: it takes the
// descriptor's address in x0, whose second word is the variable's offset in the block, and gives
// the offset of the calling thread's variable from its thread pointer. Every other register is left
// as it was, but the flags and x30.
void find_thread_local(Code& code, const Block& block, std::uint64_t key);

}  // namespace okbc::front
