// What a program or a library has of its system by its own instructions, and an image has not: the
// storage of its threads and the thread pointer, and system calls.
//
// The variables of threads are kept by the C library's keys, and the front end writes the
// functions that find them.
//
// What a thread has of one image's variables is its area: 16 bytes, which the processor's ABI
// leaves to a system, then the variables as the linker laid them out. An area is made where its
// thread first asks for it. The image's code comes to a variable in one of three ways:
//
// - at an offset from the thread pointer that stands in the code or in a word of the image (the
//   local-exec and initial-exec forms). The thread pointer such an image reads is then the
//   beginning of the area: each instruction that reads it is made a branch to a few instructions
//   that find the area and go back.
// - through a descriptor: a function and a word, the function called as no other is, keeping every
//   register, which gives the variable's offset from the thread pointer.
// - a variable of another image, by the function of that image that gives its address, which is
//   offered under a name made from the variable's.
//
// A system call is the C library's `syscall` instead, called by a function that gives what the
// system would.
//
// A program linked statically has the thread pointer to itself, and its threads by system calls
// (statics.cppm).
module okbc.front:system;

import std;
import :code;
import :file;

namespace okbc::front {

// The name of the function that gives the address of a thread's variable.
inline std::string name_of_variable(std::string_view variable) {
    return std::format("okbc.thread.{}", variable);
}

struct System {
    // A word, or two, by which code comes to a variable.
    struct Place {
        std::uint64_t entry{0};    // of its relocation, in the file
        std::uint64_t address{0};  // of the word
        bool among_calls{false};
        bool fixed{false};                // an offset from the thread pointer; else a descriptor
        std::uint64_t offset{0};          // of the variable in the area
        std::optional<std::size_t> pair;  // of `pairs`, where it is found by a name instead
    };
    // A variable that is found by a name, and how far into it.
    struct Pair {
        std::uint32_t symbol{0};
        std::uint64_t addend{0};
        auto operator<=>(const Pair&) const = default;
    };
    // A variable that others find by its name, at `offset` in the area.
    struct Offer {
        std::uint32_t symbol{0};
        std::uint64_t offset{0}, size{0};
        bool weak{false};
    };
    std::vector<Place> places;
    std::vector<Pair> pairs;
    std::vector<Offer> offers;
    // The area: the data it begins with, in the image, `lead` bytes into it, and then zeros.
    bool has_area{false};
    std::uint64_t data{0}, filled{0}, lead{0}, size{0}, align{16};
    // Whether the thread pointer its code reads is the area's beginning, and where it reads it.
    struct Read {
        std::uint64_t at{0};
        unsigned which{0};  // the register
    };
    bool own_pointer{false};
    std::vector<Read> reads;
    std::vector<std::uint64_t> calls;  // where it makes a system call
    // Of a program linked statically: where it sets the thread pointer, and from which register.
    bool is_static{false};
    std::vector<Read> sets;

    bool any() const {
        return has_area || !places.empty() || !calls.empty();
    }
};

// What the front end knows of a program when it looks for its threads' variables.
struct Program {
    const File& file;
    std::span<const Segment> segments;
    std::span<const Symbol> symbols;
    std::span<const Relocations> relocations;
    const std::function<std::string(std::uint32_t)>& name_of;
    const std::map<std::string, Offered>& offered;  // by the libraries it is to run over
    bool is_library{false}, is_static{false};
};
// How the program comes to its threads' variables, or why it cannot.
std::expected<System, std::string> system_of(const Program& program);

// The names the functions below go by, and which programs need them: those with variables of
// threads, those that make system calls, those linked statically. `told` is called by a
// translation, where the program is asked for something as it computes: a C library runs the
// handlers of signals at a system call, and this is one that does nothing else.
enum class NeededBy { threads, calls, statics, translation };
struct NamedFunction {
    std::string_view name;
    NeededBy whom;
};
constexpr std::array<NamedFunction, 13> kSystemNames{{{"pthread_once", NeededBy::threads},
                                                      {"pthread_key_create", NeededBy::threads},
                                                      {"pthread_getspecific", NeededBy::threads},
                                                      {"pthread_setspecific", NeededBy::threads},
                                                      {"kal_alloc", NeededBy::threads},
                                                      {"kal_free", NeededBy::threads},
                                                      {"syscall", NeededBy::calls},
                                                      {"__errno_location", NeededBy::calls},
                                                      {"pthread_create", NeededBy::statics},
                                                      {"pthread_detach", NeededBy::statics},
                                                      {"pthread_exit", NeededBy::statics},
                                                      {"getauxval", NeededBy::statics},
                                                      {"getppid", NeededBy::translation}}};
enum Named : std::size_t {
    once,
    create_key,
    get_kept,
    set_kept,
    allocate,
    release,
    ask,
    error,
    begin_thread,
    leave_thread,
    end_thread,
    told_by_system,
    told
};

// Where the words lie that the functions go by.
struct SystemWords {
    std::uint64_t once{0};  // a `pthread_once_t`, and the key once there is one, more 1
    std::array<std::uint64_t, kSystemNames.size()> functions{};
    std::uint64_t pairs{0};  // for each of `System::pairs` a function's address and the addend
};
// The functions, where each begins.
struct SystemCode {
    std::vector<std::uint64_t> functions;  // all of them
    std::uint64_t find{0}, leave{0};
    std::uint64_t own{0}, named{0};      // what descriptors call: for the image's own, by a name
    std::vector<std::uint64_t> offered;  // of each of `System::offers`
    std::uint64_t call{0};  // a system call, as a function: x0 … x5, and its number in x8
    // What only a processor goes through: from `places` on what each of `System::reads`, then of
    // `System::calls` and of `System::sets` branches to, and before it the functions that those go
    // by.
    std::uint64_t apart{0}, places{0}, end{0};
};
SystemCode write_system(Code& code, const System& system, const SystemWords& words);
// The instruction that stands in the place of one at `at`: a branch to `to`; nothing where that is
// too far.
std::optional<std::uint32_t> branch_from(std::uint64_t at, std::uint64_t to);
constexpr std::uint32_t kPlaceWords = 5;

}  // namespace okbc::front
