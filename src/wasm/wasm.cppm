// An okir module written as a WebAssembly module, as docs/spec/module.md describes it: what the
// runner gives, what it is asked for, and how it is entered.
export module okbc.wasm;

import std;
import okbc.ir;

export import :features;

export namespace okbc::wasm {

// A name imported weakly, and the words of memory that hold the address taken of it.
struct Weak {
    std::string name;
    std::vector<std::uint64_t> words;
};

// A library that is part of the image: its name, its address and the SHA-256 of what it was.
struct Library {
    std::string name;
    std::uint64_t at{0};
    std::array<std::uint8_t, 32> digest{};
};

// A name that another image defines, and the words its address is added to.
struct Bound {
    std::string name;
    bool weak{false};
    std::string version;               // the node it was linked with, where it has one
    std::optional<std::uint64_t> own;  // the image's own definition, which gives way to the
                                       // program's
    std::vector<std::uint64_t> words;
};

// Where the program can begin a copy of itself: the import of the runner's that begins one, by its
// number, and the address the program has of the function of the module that stands for it.
struct Copying {
    std::uint32_t number{0};
    std::uint64_t address{0};
};

// What a module is written around: where the image lies and what of it the runner is told.
struct Layout {
    std::uint64_t base{0x10000};
    std::uint64_t end{0x10000};
    std::uint64_t entry{0};
    std::array<std::uint8_t, 32> digest{};
    std::vector<Weak> weak;
    std::vector<Library> libraries;  // merged into the image
    std::string version;             // of okbc
    std::uint32_t translation{0};    // which one it is (okbc's `kTranslation`)
    Features features;
    bool names{false};  // a `name` section, so that a trap says where
    std::optional<Copying> copying;
    bool hears{false};       // it has loops in which the program is told that it is asked (M-29)
    std::uint32_t areas{0};  // the words of a task there are from `ir::word::areas` on
    // Images that come as the program runs (docs/spec/module.md, "A library that is opened").
    bool opens{false};    // a program they may come to, or that needs some to begin
    bool library{false};  // one that comes: its addresses are counted from where it is placed
    bool copies{false};   // it may come to a program that begins copies of itself
    // A library that is code the program wrote as it ran: it brings nothing to the memory, and asks
    // the runner for a function it does not have (docs/spec/module.md, "Code that a program
    // writes").
    bool written{false};
    std::vector<std::pair<std::uint64_t, std::uint64_t>> read;  // the code it was made of
    std::vector<std::uint64_t> moved;
    std::vector<Bound> bound;
    std::string soname;
    std::vector<std::string> needed;
    // The names others may bind to, and `name@version` for one that has a version.
    struct Definition {
        std::uint64_t address{0};
        bool weak{false};
    };
    std::map<std::string, Definition> defined;
};

// A module written function by function, so that no more than one function of it need be held: what
// is kept of each is its code and what the account of the engine's stack asks of it. The module's
// exports become `okbc.export.<name>`; its data, the memory's first contents. `signature` 0 of the
// module is that of a function of the image: what `okbc.enter` calls.
class Writing {
public:
    // `declared`: the module without its bodies: every function's name, address and signature, the
    // imports, the signatures, the exports, the addresses a call may go to, and all of its data.
    Writing(ir::Module declared, Layout layout);
    // A function written and not yet part of the module.
    struct Made;
    // Function `f` of the declared order, written. Functions may be written in any order, and
    // several at once.
    std::expected<std::shared_ptr<Made>, ir::Problem> make(std::uint32_t f,
                                                           ir::Function function) const;
    // What was written of the next function in the declared order, taken into the module.
    std::expected<void, ir::Problem> take(std::shared_ptr<Made> made);
    std::expected<void, ir::Problem>
    function(ir::Function function);  // the next: written and taken
    std::expected<std::vector<std::byte>, ir::Problem> finish();
private:
    struct State;
    std::shared_ptr<State> state_;
};

// All of a module at once.
std::expected<std::vector<std::byte>, ir::Problem> write(const ir::Module& program,
                                                         const Layout& layout);

}  // namespace okbc::wasm
