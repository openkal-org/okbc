// libokbc: a program that is already built, made into the same program for another target. The
// bytes of an image and a target go in; the output's bytes and a report come out. It reads no file,
// starts no process, asks the platform for nothing, and keeps nothing between calls, so that
// several translations may run at once in one process.
module;

#include <okbc.h>

export module okbc;

export import okbc.ir;
export import okbc.image;
export import okbc.aarch64;
export import okbc.pass;
export import okbc.wasm;
export import okbc.front;

import std;

// The C interface, include/okbc.h.
export using ::okbc_u64;
export using ::okbc_u32;
export using ::okbc_size;
export using ::okbc_request;
export using ::okbc_place;
export using ::okbc_report;
export using ::okbc_sink;
export using ::okbc_translate;
export using ::okbc_library;
export using ::okbc_program;
export using ::okbc_make_image;
export using ::okbc_key;
export using ::okbc_version;
export using ::OKBC_WASM;
export using ::OKBC_OKIR;
export using ::OKBC_RELAXED_SIMD;
export using ::OKBC_WIDE_ARITHMETIC;
export using ::OKBC_NAMES;
export using ::OKBC_PARTIAL;
export using ::OKBC_NO_COPIES;
export using ::OKBC_KEY_SIZE;
export using ::OKBC_DONE;
export using ::OKBC_REFUSED;
export using ::OKBC_INCOMPLETE;

export namespace okbc {

inline constexpr std::string_view kVersion = "0.1.0";

// Which translation this is: one more with each change after which an image comes out as other
// bytes. A module says it, and the name a module is kept under ends with it (`key`).
inline constexpr std::uint32_t kTranslation = 5;

enum class Target : std::uint8_t {
    wasm,  // a module as docs/spec/module.md describes it
    okir,  // the form between, as text
};

// Code that a program wrote into its memory as it ran: where its bytes lie, and the address at
// which it is entered. What that leads to is translated, as a module that comes to the program
// (docs/spec/module.md, "Code that a program writes"); of no entry, a module that has nothing.
struct Written {
    std::uint64_t at{0};
    std::optional<std::uint64_t> entry;
};

// A library the image needs, by the name it is needed by where it states none of its own.
struct Needed {
    std::string name;
    std::span<const std::byte> bytes;
};

struct Request {
    std::span<const std::byte> image;
    std::optional<Written> written;  // what is given is no image but such code
    std::vector<Needed> needed;      // merged with the image into one module
    Target target{Target::wasm};
    wasm::Features features{};
    std::uint64_t base{0x10000};  // where the image lies in the module's memory
    bool names{false};            // the image's names of its functions in the module
    // Whether a program that imports `kal_space_start` can begin a copy of itself. Where not, the
    // module answers that call with `kal_err_not_supported` and is made as of a program that does
    // not import it.
    bool copies{true};
    // An image without an entry is a library that a program opens as it runs, placed then. Alone,
    // it lies at `base' as a program does, and the runner has every name it asks for.
    bool alone{false};
    // The threads it works on, 0: as many as suit the image and the machine. What is made is the
    // same whatever their number.
    std::uint32_t threads{0};
    // Told how much of the work is done, in percent, each time it is more, on the thread that
    // asked. Only a module of WebAssembly is long enough in the making to say so.
    std::function<void(std::uint32_t percent)> progress;
};

// Why nothing was made: the rule of docs/spec/images.md broken, where there is one, the place and
// the reason.
using Refusal = aarch64::Gap;
// A function that could not be translated, and why; its body in the output traps.
using Gap = aarch64::Gap;

struct Report {
    std::vector<Gap> gaps;
    std::uint32_t functions{0};   // of the image
    std::uint32_t untold{0};      // of them, those taken to keep the convention without proof
    std::uint64_t code_bytes{0};  // of its functions
    std::uint64_t output_bytes{0};
    std::uint64_t base{0}, end{0}, entry{0};
};

struct Translation {
    std::vector<std::byte> output;
    Report report;
};

std::expected<Translation, Refusal> translate(const Request& request);

// The name under which the module made of an image is kept, for whoever looks for it before the
// image is translated (docs/spec/module.md, "Where a module is kept"). Nothing is read but the
// bytes.
std::string key(std::span<const std::byte> image, std::span<const Needed> needed = {});

}  // namespace okbc
