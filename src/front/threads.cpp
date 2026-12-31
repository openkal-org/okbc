// A library's thread-local variables, kept by the C library's keys. A library built as musl's
// compiler builds it reaches each through a descriptor: a function and an argument, the function
// called as no other is, keeping every register. The front end writes its own function there, which
// finds the calling thread's block by `pthread_getspecific`, and makes it at the thread's first
// use.
module okbc.front;

import std;
import :code;

namespace okbc::front {

namespace {

// The stack the function takes, past its frame: x1 … x18, the descriptor, the block, q0 … q31.
constexpr unsigned kDescriptor = 144, kMade = 152, kVectors = 160, kStack = kVectors + 32 * 16;

void pair(Code& code, std::uint32_t operation, unsigned one, unsigned two, unsigned offset,
          unsigned scale) {
    code.word(operation | (offset / scale) << 15 | two << 10 | 31u << 5 | one);
}
// x1 … x18 and q0 … q31 stored, or loaded back.
void keep(Code& code, bool back) {
    for (unsigned r = 1; r <= 17; r += 2)
        pair(code, back ? 0xa9400000 : 0xa9000000, r, r + 1, (r - 1) * 8, 8);
    for (unsigned r = 0; r < 32; r += 2)
        pair(code, back ? 0xad400000 : 0xad000000, r, r + 1, kVectors + r * 16, 16);
}
void store(Code& code, unsigned reg, unsigned offset) {
    code.word(0xf9000000 | (offset / 8) << 10 | 31u << 5 | reg);
}
void load(Code& code, unsigned reg, unsigned offset) {
    code.word(0xf9400000 | (offset / 8) << 10 | 31u << 5 | reg);
}
void constant(Code& code, unsigned reg, std::uint64_t value) {
    code.word(0xd2800000 | static_cast<std::uint32_t>(value & 0xffff) << 5 | reg);
    code.word(0xf2a00000 | static_cast<std::uint32_t>(value >> 16 & 0xffff) << 5 | reg);
}
void call(Code& code, std::uint64_t word) {
    code.load(16, word);
    code.call_register(16);
}
void key_in_w0(Code& code, std::uint64_t once) {
    code.address(16, once);
    code.word(0xb9400600);  // ldr w0, [x16, #4]
}

}  // namespace

void make_key(Code& code, const Block& block) {
    code.address(0, block.once + 4);
    code.load(1, block.free);
    code.load(16, block.pthread_key_create);
    code.word(0xd61f0200);  // br x16
    code.fill(kKeyWords);
}

void find_thread_local(Code& code, const Block& block, std::uint64_t key) {
    code.word(0xa9bf7bfd);                 // stp x29, x30, [sp, #-16]!
    code.word(0x910003fd);                 // mov x29, sp
    code.word(0xd10003ff | kStack << 10);  // sub sp, sp, #kStack
    keep(code, false);
    store(code, 0, kDescriptor);
    code.address(0, block.once);
    code.adr(1, key);
    call(code, block.pthread_once);
    key_in_w0(code, block.once);
    call(code, block.pthread_getspecific);
    // Where the thread has a block, on to what gives the offset.
    const auto found_at = code.words.size();
    code.word(0);
    code.word(0xd2800020);  // mov x0, #1
    constant(code, 1, block.size);
    call(code, block.calloc);
    code.word(0xb5000040);  // cbnz x0, over the next
    code.word(0xd4200000);  // brk: there is no memory for it
    store(code, 0, kMade);
    code.address(1, block.data);
    constant(code, 2, block.filled);
    call(code, block.memcpy);
    key_in_w0(code, block.once);
    load(code, 1, kMade);
    call(code, block.pthread_setspecific);
    load(code, 0, kMade);
    code.words[found_at] =  // cbnz x0, here
        0xb5000000 | static_cast<std::uint32_t>(code.words.size() - found_at) << 5;
    load(code, 9, kDescriptor);
    code.word(0xf9400529);  // ldr x9, [x9, #8]
    code.word(0x8b090000);  // add x0, x0, x9
    code.word(0xd53bd049);  // mrs x9, tpidr_el0
    code.word(0xcb090000);  // sub x0, x0, x9
    keep(code, true);
    code.word(0x910003ff | kStack << 10);  // add sp, sp, #kStack
    code.word(0xa8c17bfd);                 // ldp x29, x30, [sp], #16
    code.word(0xd65f03c0);                 // ret
    code.fill(kFindWords);
}

}  // namespace okbc::front
