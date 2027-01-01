// The instructions of aarch64 read into okir: a module of the image's functions, one for one, and
// what calls between them and out of them needs. A function that cannot be read is a body that
// traps, and is said why in `gaps`.
export module okbc.aarch64;

import std;
import okbc.image;
import okbc.ir;
import okbc.parallel;

export namespace okbc::aarch64 {

// A function that could not be translated: which, where, and why. `rule` names the rule of
// docs/spec/images.md that it breaks, where one does.
struct Gap {
    std::string function;
    std::uint64_t address{0};  // of the image
    std::string rule;
    std::string what;
    // An instruction of an extension the translated program does not report having: code that asks
    // first does not come to it.
    bool extension{false};
};

// A name the image imports weakly, and the words of its memory that hold the address it takes of
// it.
struct Weak {
    std::string name;
    std::vector<std::uint64_t> words;
};

// A name that another image defines, and the words of the memory that the address of it is added to
// once it is found. `weak`: the image does without it.
struct Bound {
    std::string name;
    bool weak{false};
    std::string version;               // the node it was linked with, where it has one
    std::optional<std::uint64_t> own;  // the image's own definition, which gives way to the
                                       // program's
    std::vector<std::uint64_t> words;
};

struct Options {
    std::uint64_t base{0x10000};  // where the image lies in the memory: a multiple of 65536, not 0
    bool placed{false};           // counted from where the runner places it, as a library is that a
                                  // program opens (docs/spec/module.md, "A library that is opened")
    bool binds{false};    // the names of other images are bound by the runner, and not asked of it
    bool copies{true};    // whether the program can begin a copy of itself (`kal_space_start`)
    bool written{false};  // code that a program wrote as it ran (`written`): it is entered from
                          // anywhere, goes anywhere by addresses, and is in the memory already
    Pool* pool{nullptr};  // whose threads it works on; none: the caller's alone
    // Told, as the functions' conventions are found, of how many of how many they are.
    std::function<void(std::uint32_t done, std::uint32_t all)> found{};
};

// How a copy of the program is begun, where the image can begin one: the import that does, by its
// number among the module's, and the address the program has of it.
struct Copying {
    std::uint32_t number{0};
    std::uint64_t address{0};
};

struct Lifted {
    ir::Module program;  // its exports: each function the image exports, by name
    std::vector<Gap> gaps;
    std::uint64_t base{0};
    std::uint64_t end{0};    // the first address past the image and what lies with it
    std::uint64_t entry{0};  // 0: it has none
    std::vector<Weak> weak;
    std::vector<std::uint64_t> moved;
    std::vector<Bound> bound;
    std::uint32_t functions{0};  // of the image, the module's first
    std::uint32_t untold{0};     // of them, those taken to keep the convention without proof
    std::uint64_t code_bytes{0};
    std::optional<Copying> copying;  // it can begin a copy of itself: `ir::Function::entries`
};

// One function of the module as it is read: what it is, what it keeps in the memory, what of it
// could not be read and which of the image's instructions were.
struct Read {
    ir::Function function;
    std::vector<std::byte> kept;  // to lie at the address it was read for
    std::vector<Gap> gaps;
    std::vector<image::Range> instructions;
};

// What lies in the memory, once every function was read.
struct Memory {
    std::vector<ir::Data> data;
    std::uint64_t end{0};
    std::vector<Weak> weak;
    // Of an image that is placed: the words that hold an address of its own, and what it takes of
    // other images.
    std::vector<std::uint64_t> moved;
    std::vector<Bound> bound;
};

// An image whose functions are read one at a time, so that only those at hand are held. What it
// says of the whole is worked out once and then only read: functions may be read in any order, and
// several at once. The image is kept by the caller while this is used.
class Lifting {
public:
    static std::expected<Lifting, Gap> of(const image::Image& image, const Options& options = {});

    // The module without its bodies: every function's name, address and signature, the imports, the
    // exports, and the addresses a call may go to. The image's functions come first, then a thunk
    // of each import, then one of each name of another image, then the exports', then what makes
    // activations anew in a copy.
    const ir::Module& declared() const;
    std::uint32_t functions() const;  // of the image
    std::uint32_t untold() const;     // of them, those taken to keep the convention without proof
    std::uint64_t base() const;
    std::uint64_t entry() const;
    std::optional<Copying> copying() const;
    std::uint64_t code_bytes() const;
    // Where what the first function keeps in the memory may lie; the next's lies after it, 8
    // aligned.
    std::uint64_t free() const;
    Read function(std::uint32_t at, std::uint64_t free) const;
    Memory memory(std::span<const image::Range> instructions, std::vector<ir::Data> kept,
                  std::uint64_t free) const;
private:
    struct State;
    std::shared_ptr<const State> state_;
};

// Every function at once.
std::expected<Lifted, Gap> lift(const image::Image& image, const Options& options = {});

// Where the functions of an image begin, found from the code where the image records too few (a
// front end's, for a program built without tables of its frames): what the image records, what data
// points to, where direct calls and branches out of a function go, and what addresses of code the
// instructions make. Sorted.
std::vector<std::uint64_t> functions_by_descent(const image::Image& image);

// Code that a program wrote into its memory at `at` as it ran, as an image that lies at the
// multiple of 65536 below: one function, what `entry`, an address of the memory, leads to; or none.
std::expected<image::Image, Gap> written(std::span<const std::byte> bytes, std::uint64_t at,
                                         std::optional<std::uint64_t> entry);

// One instruction as a function that takes and gives every register: x0 … x30 and sp (i64), the
// flags as the four bits NZCV (i32), v0 … v31 (v128). It is what a test holds to a processor. A
// branch is not one.
std::expected<ir::Module, std::string> lift_one(std::uint32_t word, std::uint64_t address);

}  // namespace okbc::aarch64
