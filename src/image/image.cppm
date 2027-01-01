// What okbc takes from the bytes of an image, flat: its memory as loaded at 0, where its code lies,
// where its functions begin, and which words hold addresses. Names, relocations and the note are
// read by libokld; the program headers, the dynamic table and the search table of `.eh_frame_hdr`
// are read here. docs/spec/images.md states what an image must keep; what is known from these alone
// is looked at here (T-1, T-2), the rest where the instructions are.
export module okbc.image;

import std;

export namespace okbc::image {

inline constexpr std::uint32_t kNone = 0xffff'ffff;

// Why an image cannot be translated: the rule of docs/spec/images.md it breaks (empty: it is no
// image at all), where, and what was found.
struct Refusal {
    std::string rule;
    std::uint64_t address{0};
    std::string what;
};

struct Range {
    std::uint64_t begin{0}, end{0};
    constexpr bool holds(std::uint64_t address) const {
        return address >= begin && address < end;
    }
};

// A stretch of a function's code whose calls, when an exception passes, go on at `pad`.
struct CallSite {
    std::uint64_t begin{0}, end{0}, pad{0};
};

struct Function {
    std::uint64_t address{0};
    std::uint64_t size{0};  // as the search table records it; 0 where it does not
    std::string name;       // empty where no symbol names it
    bool unwinds{false};    // has code of its own to run while an exception passes (an LSDA)
    std::vector<std::uint64_t> pads;  // where that code begins, as its LSDA says: sorted, each once
    std::vector<CallSite> sites;      // the LSDA's call sites that have a pad, in its order
};

struct Import {
    std::string name;
    bool weak{false};
    bool object{false};   // a datum, not a function
    std::string version;  // the node it was linked with, of an image whose names have versions
    // The image's own definition, which gives way to the program's (`give_way`).
    std::optional<std::uint64_t> own;
};

// What an image defines under a name that others may bind to.
struct Definition {
    std::uint64_t address{0};
    bool weak{false};
};

// A word of the image that holds an address: at `at`, `value` as an address of the image, or
// `value` more than what the import numbered `import` names, or `value` itself where `absolute`.
struct Pointer {
    std::uint64_t at{0};
    std::uint64_t value{0};
    std::uint32_t import_index{kNone};
    bool absolute{false};
    // Of an address that is the image's own definition of a name, and a weak one: its number among
    // `Image::weak`.
    std::uint32_t weak{kNone};
};

struct Export {
    std::string name;
    std::uint64_t address{0};
};

// A library merged into an image: its name, where it lies and the SHA-256 of its bytes.
struct Library {
    std::string name;
    std::uint64_t at{0};
    std::array<std::uint8_t, 32> digest{};
};

// The functions that stand for the system in one image, as its front end noted them
// (docs/spec/images.md, "What stands for the system"); 0 where there is none. What a thread has of
// the image's variables is its area.
struct System {
    Range image;
    std::uint64_t find{0};   // gives the calling thread's area
    std::uint64_t leave{0};  // is called with it as the thread ends
    std::uint64_t own{0};    // what the descriptors of the image's own variables call,
    std::uint64_t named{0};  // and those of variables that are found by a name
    std::uint64_t call{0};   // makes a system call: x0 … x5, and its number in x8
    // The thread pointer its code reads is the beginning of the area.
    bool pointed{false};
    // Where the address is of a function that hears what the program is asked for: one of the C
    // library's, which runs the handlers of signals as it is called.
    std::uint64_t told{0};
};

struct Image {
    std::array<std::uint8_t, 32> digest{};  // SHA-256 of the bytes it was read from
    bool openkal{false};                    // carries the note of the ok format
    std::uint64_t only_at{0};               // the one address it holds at; 0: it holds at any
    std::vector<std::byte> memory;          // the image as it is loaded at 0, before any relocation
    std::vector<Range> code;                // its executable segments
    std::uint64_t entry{0};                 // 0: none
    std::vector<Function> functions;        // sorted by address, each in the code
    std::vector<Import> imports;
    std::vector<Pointer> pointers;
    std::vector<Export> exports;  // the functions it offers by name
    std::unordered_map<std::uint64_t, std::string>
        names;  // what the symbols call addresses of the code
    // The names others may bind to; one of a version is there as `name@version` as well, or alone
    // where a new link does not find it.
    std::unordered_map<std::string, Definition> defined;
    std::vector<std::string> weak;  // the names it defines weakly and reaches by a relocation
    std::string soname;
    std::vector<std::string> needed;
    std::uint64_t dynamic{0}, dynamic_size{0};  // its dynamic section
    std::vector<Library> libraries;             // those merged into it
    std::vector<System> systems;                // the image's own, and those of its libraries

    bool in_code(std::uint64_t address) const {
        for (const auto& each : code)
            if (each.holds(address))
                return true;
        return false;
    }
    const Function* function_at(std::uint64_t address) const;  // the one that begins there
};

std::array<std::uint8_t, 32> digest_of(std::span<const std::byte> bytes);  // SHA-256

// `recorded_only`: whether the image must record its functions (T-1), as one that is translated
// must; a front end reads a program that records none, to find them itself.
std::expected<Image, Refusal> read(std::span<const std::byte> bytes, bool recorded_only = true,
                                   std::uint64_t only_at = 0);

// `program` and the libraries it needs, each read by `read`, as one image (merge.cpp).
std::expected<Image, Refusal> merge(Image program, std::vector<Image> libraries);

// Where an image finds `name` among what another defines, or nothing. One that was linked with a
// version is bound to the definition of it; where the other has no versions, to the name.
const Definition* find(const std::unordered_map<std::string, Definition>& defined,
                       const std::string& name, const std::string& version);

// Has an image ask for the names that it defines weakly itself, each with its own definition: what
// an image that comes to a program does, which may have one of its own.
void give_way(Image& image);

}  // namespace okbc::image

namespace okbc::image {

const Definition* find(const std::unordered_map<std::string, Definition>& defined,
                       const std::string& name, const std::string& version) {
    if (!version.empty())
        if (const auto found = defined.find(name + "@" + version); found != defined.end())
            return &found->second;
    const auto found = defined.find(name);
    return found != defined.end() ? &found->second : nullptr;
}

void give_way(Image& image) {
    std::unordered_map<std::uint32_t, std::uint32_t> numbers;
    for (auto& each : image.pointers) {
        if (each.weak == kNone)
            continue;
        const auto& name = image.weak[each.weak];
        const auto [at, is_new] =
            numbers.try_emplace(each.weak, static_cast<std::uint32_t>(image.imports.size()));
        const auto own = image.defined.at(name).address;
        if (is_new)
            image.imports.push_back({.name = name,
                                     .weak = false,
                                     .object = !image.in_code(own),
                                     .version = {},
                                     .own = own});
        each.value -= own, each.import_index = at->second, each.weak = kNone;
    }
}

const Function* Image::function_at(std::uint64_t address) const {
    const auto found = std::ranges::lower_bound(functions, address, {}, &Function::address);
    return found != functions.end() && found->address == address ? &*found : nullptr;
}

}  // namespace okbc::image
