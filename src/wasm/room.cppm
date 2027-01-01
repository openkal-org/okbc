// Calls that go on elsewhere when the engine's stack runs short (docs/spec/module.md). A function
// on a cycle of calls takes what a frame of its costs from the global `okbc.room` on entry and
// gives it back on every way out; where that much is not left, its call is written to a block on
// the program's stack and handed to the runner.
module okbc.wasm:room;

import std;
import okbc.ir;
import :code;

namespace okbc::wasm {

// Where what a call handed on is, within its block: the address, the arguments, the task's words,
// then what came of it.
struct Handed {
    static constexpr std::uint32_t address = 0, arguments = 8, words = 88;
    std::uint32_t results{0}, status{0}, payload{0}, size{0};
};

// The global words of a task, as the writer numbers them: the first, how many, and which of them
// are vectors. A block has those before `ir::word::areas`, whether the module has all of them or
// not; what a thread has of the variables of an image is the module's own to know.
struct Words {
    std::uint32_t first{0}, count{0};
    static constexpr std::uint32_t handed_on = ir::word::areas;
    static constexpr bool vector(std::uint32_t word) {
        return word >= 1 && word <= 8;
    }
    bool has(std::uint32_t word) const {
        return word < count;
    }
    static constexpr Handed handed() {
        std::uint32_t at = Handed::words;
        for (std::uint32_t word = 0; word < handed_on; ++word)
            at += vector(word) ? 16 : 8;
        return {.results = at, .status = at + 16, .payload = at + 24, .size = at + 56};
    }
};

// How many each function takes and gives, by its number as a call names it, and each signature by
// its type's number.
struct Shapes {
    std::function<std::pair<std::uint32_t, std::uint32_t>(std::uint32_t)> function, type;
};

// The most values a body's code has on the engine's stack at once. None where it has an instruction
// that is not one the writer writes.
std::optional<std::uint32_t> deepest(std::span<const std::uint8_t> code, const Shapes& shapes);

// A frame as the first tier of an engine lays it out: the parameters and locals, and the deepest
// the stack goes.
struct Frame {
    std::uint32_t locals{0}, stack{0};
};

// What a function calls: functions by their numbers, and whether something through an address.
struct Calls {
    std::vector<std::uint32_t> direct;
    bool through{false};
};

// What each function of `all` takes of the room, 0 where it takes nothing. The first `guest`
// functions are the program's; `callable` says which of them a call through an address reaches;
// `taken` those whose address some code has, and `data` may hold others'; `slot` is the helper a
// call through an address asks.
std::vector<std::uint32_t> costs(const ir::Module& all, std::size_t guest,
                                 const std::map<std::uint64_t, std::uint32_t>& callable,
                                 std::span<const ir::Data> data, std::span<const Calls> calls,
                                 const std::set<std::uint32_t>& taken,
                                 std::span<const Frame> frames, std::uint32_t slot);

// Where a narrowed function's parameters and results lie among those of the module's signature:
// what the function that keeps it callable through an address says of it.
struct Places {
    std::vector<std::uint32_t> takes, gives;
};

// A body that takes `cost` of the room `room` (a global) on entry. Where it is not left, the call
// goes by the function `deeper` with the function's address, which `address` writes.
Code with_room(const Body& body, std::uint32_t parameters, const Places& places, std::uint32_t cost,
               std::uint32_t room, const Code& address, std::uint32_t deeper);

// `okbc.deeper.enter`: of the module's signature and the function's address, writes the call to its
// block, asks the import `deeper` to make it, and gives or throws what came of it: a `leave.to`
// where the module has them, a copy of the program where it makes them.
Code deeper_enter(const Words& words, std::uint32_t deeper, bool leaves, bool copies);

// `okbc.continue`: reads a block, makes the call with this instance's room and writes what came of
// it. `type` is that of the module's signature, `slot_of` the helper that gives the table's element
// for an address; `room` and `here` are the globals of the room the runner gives and of the count.
Code continued(const Words& words, std::uint32_t type, std::uint32_t slot_of, std::uint8_t table,
               bool leaves, bool copies, std::uint32_t room, std::uint32_t here);

}  // namespace okbc::wasm
