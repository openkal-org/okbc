// The functions of a program linked statically (statics.cppm).
module okbc.front;

import std;
import :code;
import :system;
import :statics;

namespace okbc::front {

namespace {

// Linux's numbers.
constexpr std::uint32_t kPrint = 64, kEnd = 93, kEndAll = 94, kNameWord = 96, kFutex = 98,
                        kOwnNumber = 178, kUnmap = 215, kBegin = 220, kBeginAnew = 435;
// Of `clone`: what it shares and that the caller waits, as `vfork` and `posix_spawn` have it, and
// the numbers of the bits that say what is to be done.
constexpr std::uint32_t kSharedWaiting = 0x4100;
constexpr unsigned kIsThread = 16, kSetsPointer = 19, kTellsParent = 20, kClearsWord = 21,
                   kTellsChild = 24;

constexpr std::uint32_t is_clear(unsigned reg, unsigned bit) {  // tbz, for `Code::branches`
    return 0x36000000 | bit << 19 | reg;
}

struct Calls {
    Code& code;
    const SystemWords& words;
    std::uint64_t find, plain;

    void call_of(Named which) const {
        code.load(16, words.functions[which]);
        code.call_register(16);
    }
    void make(std::uint32_t number) const {
        code.word(0xd2800008 | number << 5);  // mov x8, #number
        code.call(plain);
    }
    void begin_frame(std::uint32_t size) const {
        code.word(0xa9807bfd | (-(size / 8) & 0x7f) << 15);  // stp x29, x30, [sp, #-size]!
        code.word(0x910003fd);                               // mov x29, sp
    }
    void end_frame(std::uint32_t size) const {
        code.word(0xa8c07bfd | (size / 8) << 15);  // ldp x29, x30, [sp], #size
    }

    // The word that is made 0 as the thread ends.
    void name_word() const {
        begin_frame(32);
        code.word(0xf9000be0);  // str x0, [sp, #16]
        code.call(find);
        code.word(0xf9400be9);                        // ldr x9, [sp, #16]
        code.word(0xf9000009 | kWordKept / 8 << 10);  // str x9, [x0, #kWordKept]
        code.word(0xd2800008 | kNameWord << 5);
        end_frame(32);
        code.branch(plain);
    }
    // Memory given up: where the caller stands on it, as a thread does that frees its stack before
    // it ends, it is given up as the thread ends.
    void unmap() const {
        code.word(0xcb2063e9);  // sub x9, sp, x0
        code.word(0xeb01013f);  // cmp x9, x1
        const auto is_elsewhere = code.branches(kHigherOrSame);
        begin_frame(32);
        code.word(0xa90107e0);  // stp x0, x1, [sp, #16]
        code.call(find);
        code.word(0xa9412be9);                          // ldp x9, x10, [sp, #16]
        code.word(0xa9002809 | kMemoryKept / 8 << 15);  // stp x9, x10, [x0, #kMemoryKept]
        code.word(0xd2800000);                          // mov x0, #0
        end_frame(32);
        code.word(kReturn);
        code.arrives(is_elsewhere);
        code.branch(plain);
    }
    // The end of a thread. It does not come back.
    void end() const {
        code.call(find);
        code.word(0xaa0003f3);                         // mov x19, x0
        code.word(0xf9400269 | kStackKept / 8 << 10);  // ldr x9, [x19, #kStackKept]
        const auto is_first = code.branches(is_zero(9, true));
        code.word(0x9100013f);  // mov sp, x9
        code.arrives(is_first);
        code.word(0xa9400660 | kMemoryKept / 8 << 15);  // ldp x0, x1, [x19, #kMemoryKept]
        const auto keeps_memory = code.branches(is_zero(1, true));
        make(kUnmap);
        code.arrives(keeps_memory);
        code.word(0xf9400274 | kWordKept / 8 << 10);  // ldr x20, [x19, #kWordKept]
        const auto has_no_word = code.branches(is_zero(20, true));
        code.word(0x889ffe9f);  // stlr wzr, [x20]
        code.word(0xaa1403e0);  // mov x0, x20
        code.word(0xd2800021);  // mov x1, #1: FUTEX_WAKE
        code.word(0xd2800022);  // mov x2, #1
        make(kFutex);
        code.arrives(has_no_word);
        code.word(0xd2800000);  // mov x0, #0
        call_of(Named::end_thread);
        code.word(kStop);
    }
    // What a thread of the library is begun with, given what `begin` wrote of the call (x0 … x4 of
    // it, and its own number, 0 until the thread says it). Gives `StaticCalls::sets`.
    System::Read thread(std::uint64_t end) const {
        begin_frame(16);
        code.word(0xaa0003f3);  // mov x19, x0
        code.call(find);
        code.word(0xaa0003f4);                         // mov x20, x0
        code.word(0x910003e9);                         // mov x9, sp
        code.word(0xf9000289 | kStackKept / 8 << 10);  // str x9, [x20, #kStackKept]
        code.word(0xa9405a75);                         // ldp x21, x22, [x19]: the flags, the stack
        code.word(0xa9416277);  // ldp x23, x24, [x19, #16]: where its number goes, the pointer
        code.word(0xf9401279);  // ldr x25, [x19, #32]: the word
        const auto keeps_pointer = code.branches(is_clear(21, kSetsPointer));
        const System::Read sets{code.at, 24};
        code.word(kStop);
        code.arrives(keeps_pointer);
        make(kOwnNumber);
        code.word(0x2a0003fa);  // mov w26, w0
        const auto tells_no_parent = code.branches(is_clear(21, kTellsParent));
        code.word(0xb90002fa);  // str w26, [x23]
        code.arrives(tells_no_parent);
        const auto tells_no_child = code.branches(is_clear(21, kTellsChild));
        code.word(0xb900033a);  // str w26, [x25]
        code.arrives(tells_no_child);
        const auto clears_none = code.branches(is_clear(21, kClearsWord));
        code.word(0xf9000299 | kWordKept / 8 << 10);  // str x25, [x20, #kWordKept]
        code.arrives(clears_none);
        code.word(0x9100a260);  // add x0, x19, #40
        code.word(0x889ffc1a);  // stlr w26, [x0]: from here on the caller goes on
        code.word(0xd2800021);  // mov x1, #1: FUTEX_WAKE
        code.word(0xd2800022);  // mov x2, #1
        make(kFutex);
        code.word(0xa8c102c9);  // ldp x9, x0, [x22], #16: the function, its argument
        code.word(0x910002df);  // mov sp, x22
        code.word(0xd280001d);  // mov x29, #0
        code.word(0xd63f0120);  // blr x9
        code.branch(end);
        return sets;
    }
    // `clone`. Without a stack it is a copy of the process, which the library makes: one that
    // shares the memory while the caller waits for it may have a copy as well. With a stack it is
    // a thread, or such a process that calls what lies on the stack. The process stays on the stack
    // it has: the other may be too small for the library, whose calls take none of Linux's.
    void begin(std::uint64_t thread) const {
        code.word(0x52800009 | kSharedWaiting << 5);  // mov w9, #kSharedWaiting
        code.word(0x8a20012a);                        // bic x10, x9, x0
        const auto is_not_both = code.branches(not_zero(10, true));
        code.word(0xca090000);  // eor x0, x0, x9
        code.arrives(is_not_both);
        const auto has_stack = code.branches(not_zero(1, true));
        code.branch(plain);
        code.arrives(has_stack);
        const auto is_process = code.branches(is_clear(0, kIsThread));

        begin_frame(80);
        code.word(0xa90107e0);  // stp x0, x1, [sp, #16]
        code.word(0xa9020fe2);  // stp x2, x3, [sp, #32]
        code.word(0xa9037fe4);  // stp x4, xzr, [sp, #48]: the last is its number
        code.word(0x910103e0);  // add x0, sp, #64
        code.word(0xd2800001);  // mov x1, #0
        code.adr(2, thread);
        code.word(0x910043e3);  // add x3, sp, #16
        call_of(Named::begin_thread);
        const auto is_begun = code.branches(is_zero(0, false));
        code.word(0x92800140);  // mov x0, #-11: EAGAIN
        end_frame(80);
        code.word(kReturn);
        code.arrives(is_begun);
        code.word(0xf94023e0);  // ldr x0, [sp, #64]
        call_of(Named::leave_thread);
        const auto again = code.at;
        code.word(0x9100e3e9);  // add x9, sp, #56
        code.word(0x88dffd20);  // ldar w0, [x9]
        const auto is_told = code.branches(not_zero(0, false));
        code.word(0xaa0903e0);  // mov x0, x9
        code.word(0xd2800001);  // mov x1, #0: FUTEX_WAIT
        code.word(0xd2800002);  // mov x2, #0
        code.word(0xd2800003);  // mov x3, #0
        make(kFutex);
        code.branch(again);
        code.arrives(is_told);
        end_frame(80);
        code.word(kReturn);

        code.arrives(is_process);
        begin_frame(32);
        code.word(0xf9000be1);  // str x1, [sp, #16]
        code.word(0xd2800001);  // mov x1, #0
        make(kBegin);
        const auto is_child = code.branches(is_zero(0, true));
        end_frame(32);
        code.word(kReturn);
        code.arrives(is_child);
        code.word(0xf9400be9);  // ldr x9, [sp, #16]
        code.word(0xa940012a);  // ldp x10, x0, [x9]
        code.word(0xd63f0140);  // blr x10
        make(kEndAll);
        code.word(kStop);
    }
};

}  // namespace

StaticCalls write_static_calls(Code& code, const SystemWords& words, std::uint64_t find,
                               std::uint64_t plain, std::vector<std::uint64_t>& functions) {
    const Calls calls{code, words, find, plain};
    const auto begins = [&] {
        functions.push_back(code.at);
        return code.at;
    };
    StaticCalls out;
    const auto name_word = begins();
    calls.name_word();
    const auto unmap = begins();
    calls.unmap();
    const auto end = begins();
    calls.end();
    const auto thread = begins();
    out.sets = calls.thread(end);
    const auto begin = begins();
    calls.begin(thread);
    out.call = begins();
    for (const auto& [number, function] :
         {std::pair{kNameWord, name_word}, {kUnmap, unmap}, {kEnd, end}, {kBegin, begin}}) {
        code.word(0xf100011f | number << 10);  // cmp x8, #number
        const auto is_other = code.branches(kNotEqual);
        code.branch(function);
        code.arrives(is_other);
    }
    code.branch(plain);
    return out;
}

void write_way_in(Code& code, const SystemWords& words, std::uint64_t pairs, std::uint64_t start,
                  std::uint64_t only_at) {
    constexpr std::string_view kSays =
        "this program holds only at the address it was linked for, and lies elsewhere: okbc "
        "translates it, and a loader cannot run it\n";
    std::uint64_t says = 0;  // where its address is made
    if (only_at) {
        const auto here = code.at;
        code.adr(9, here);
        code.constant(10, only_at + here);
        code.word(0xeb0a013f);  // cmp x9, x10
        const auto lies_there = code.branches(kEqual);
        code.word(0xd2800000 | kPrint << 5);  // mov x0, #kPrint
        code.word(0xd2800041);                // mov x1, #2
        says = code.at;
        code.word(kStop);
        code.word(0xd2800003 | static_cast<std::uint32_t>(kSays.size()) << 5);  // mov x3, #…
        code.load(16, words.functions[Named::ask]);
        code.call_register(16);
        code.word(0xd2800000 | kEndAll << 5);  // mov x0, #kEndAll
        code.word(0xd2800fc1);                 // mov x1, #126
        code.load(16, words.functions[Named::ask]);
        code.call_register(16);
        code.word(kStop);
        code.arrives(lies_there);
    }
    code.word(0xaa0003f3);  // mov x19, x0
    code.word(0xaa0103f4);  // mov x20, x1
    code.word(0xaa0203f5);  // mov x21, x2
    code.address(22, pairs);
    for (std::uint32_t i = 0; i < 2; ++i) {
        code.word(0x52800000 | static_cast<std::uint32_t>(kTags[i]) << 5);  // mov w0, #tag
        code.load(16, words.functions[Named::told_by_system]);
        code.call_register(16);
        code.word(0xf9000000 | (2 * i + 1) << 10 | 22u << 5);  // str x0, [x22, …]
    }
    // x9: the words of the environment, with the 0 that ends it; x10: all of them, an even number.
    code.word(0xd2800009);  // mov x9, #0
    code.word(0xf8697aaa);  // ldr x10, [x21, x9, lsl #3]
    code.word(0x91000529);  // add x9, x9, #1
    code.word(0xb5ffffca);  // cbnz x10, to the load
    constexpr std::uint32_t kPairWords = 2 * kTags.size();
    code.word(0x8b09026a);                               // add x10, x19, x9
    code.word(0x9100014a | (2 + kPairWords + 1) << 10);  // add x10, x10, #…
    code.word(0x927ff94a);                               // and x10, x10, #~1
    code.word(0xcb2a6feb);                               // sub x11, sp, x10, lsl #3
    code.word(0x9100017f);                               // mov sp, x11
    code.word(0xf8008573);                               // str x19, [x11], #8
    code.word(0x91000673);                               // add x19, x19, #1
    const auto copy = [&](unsigned from, unsigned count) {
        code.word(0xf840840c | from << 5);           // ldr x12, [from], #8
        code.word(0xf800856c);                       // str x12, [x11], #8
        code.word(0xf1000400 | count << 5 | count);  // subs count, count, #1
        code.word(0x54ffffa1);                       // b.ne, to the load
    };
    copy(20, 19);
    copy(21, 9);
    code.word(0xd2800009 | kPairWords << 5);  // mov x9, #kPairWords
    copy(22, 9);
    code.word(0xd2800000);  // mov x0, #0
    code.branch(start);
    if (!only_at)
        return;
    code.written(says) = 0x10000002 | Code::split(static_cast<std::int64_t>(code.at - says));
    for (std::size_t i = 0; i < kSays.size(); i += 4) {
        std::uint32_t word = 0;
        for (std::size_t k = 0; k < 4 && i + k < kSays.size(); ++k)
            word |= std::uint32_t{static_cast<std::uint8_t>(kSays[i + k])} << (8 * k);
        code.word(word);
    }
}

bool begins_otherwise(const std::function<std::uint32_t(std::uint64_t)>& word, std::uint64_t at) {
    constexpr unsigned kNear = 8;
    const auto before = [&](auto&& is) -> std::optional<std::uint32_t> {
        for (unsigned i = 1; i <= kNear; ++i)
            if (const auto each = word(at - 4 * i); is(each))
                return each;
        return std::nullopt;
    };
    // mov x8, #number, or w8.
    const auto number =
        before([](std::uint32_t each) { return (each & 0x7fe0001f) == 0x52800008; });
    if (!number)
        return false;
    const auto which = *number >> 5 & 0xffff;
    if (which == kBeginAnew)
        return true;
    if (which != kBegin)
        return false;
    // mov x1, #0, or from the register that is 0: no stack.
    if (before([](std::uint32_t each) {
            return (each & 0x7fffffff) == 0x52800001 || (each & 0x7fffffff) == 0x2a1f03e1;
        }))
        return false;
    const auto zero = word(at + 4);  // cbz x0, to what the thread does
    if (zero >> 24 != 0xb4 || (zero & 0x1f) != 0)
        return true;
    const auto there = at + 4 + (zero >> 5 & 0x7ffff) * 4;
    for (unsigned i = 0; i < 4; ++i)
        if (word(there + 4 * i) == 0xa8c103e1 &&    // ldp x1, x0, [sp], #16
            word(there + 4 * i + 4) == 0xd63f0020)  // blr x1
            return false;
    return true;
}

}  // namespace okbc::front
