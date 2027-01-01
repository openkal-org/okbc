// A program linked statically with musl. It holds its C library, which knows nothing beneath it
// but Linux: it begins with what Linux leaves on a program's stack, and has its thread pointer, its
// threads and their ends by system calls. Every other call is answered by `syscall` of the C
// library the program is to run over.
//
// What a thread has in its area (system.cppm) is then none of the program's variables but what the
// functions here keep of it. The thread pointer is the program's own: a processor keeps it in the
// area, for the register is the system's there, and a translation has a register for it.
//
// A thread is one of the library's. musl begins a thread by `clone` in a function that leaves, on
// the new stack, what the thread is to call; the library's thread takes it from there, goes to that
// stack and calls it. Where a thread ends it goes back to the library's stack, gives up the other,
// and does what Linux does for it: a word that the program named is made 0 and who waits for it is
// woken.
module okbc.front:statics;

import std;
import :code;
import :system;

namespace okbc::front {

// The bytes of an area: after the word of the keys', the thread pointer, the library's stack, the
// word that is made 0, and the memory given up, its beginning and size.
constexpr std::uint32_t kPointerKept = 8, kStackKept = 16, kWordKept = 24, kMemoryKept = 32,
                        kStaticArea = 48;

// What Linux tells a program past its environment: pairs of a tag and a value. The first two are
// the library's to say, the third and the last address the image.
enum Told : std::uint64_t {
    at_page_size = 6,
    at_random = 25,
    at_headers = 3,
    at_header_size = 4,
    at_header_count = 5,
    at_entry = 9
};
constexpr std::array<std::uint64_t, 7> kTags{at_page_size,    at_random, at_headers, at_header_size,
                                             at_header_count, at_entry,  0};

// The program's way in as `okrt_main` calls it, with the arguments and the environment: they and
// the pairs, which lie at `pairs`, are laid on the stack as Linux lays them, and `start` is gone
// to. `only_at`: the one address the image holds at, or 0. Where a loader has placed it elsewhere
// it says so and ends.
void write_way_in(Code& code, const SystemWords& words, std::uint64_t pairs, std::uint64_t start,
                  std::uint64_t only_at);

// The system calls of such a program, over `plain`, a function that makes one by the library.
struct StaticCalls {
    std::uint64_t call{0};  // as `plain` is called
    System::Read sets;      // where a thread it begins is to set its pointer
};
StaticCalls write_static_calls(Code& code, const SystemWords& words, std::uint64_t find,
                               std::uint64_t plain, std::vector<std::uint64_t>& functions);

// Whether the program begins a thread or a process at the system call at `at` in a way that the
// functions above do not follow. `word` gives its instructions.
bool begins_otherwise(const std::function<std::uint32_t(std::uint64_t)>& word, std::uint64_t at);

}  // namespace okbc::front
