// Bytes of wasm, and what the files of the writer share.
module okbc.wasm:code;

import std;
import okbc.ir;
import :features;

namespace okbc::wasm {

inline constexpr std::uint8_t kStop = static_cast<std::uint8_t>(ir::low::stop),
                              kAsked = static_cast<std::uint8_t>(ir::low::asked);

class Code {
public:
    std::vector<std::uint8_t> bytes;

    void op(std::initializer_list<std::uint8_t> these) {
        bytes.insert(bytes.end(), these.begin(), these.end());
    }
    void byte(std::uint8_t value) {
        bytes.push_back(value);
    }
    void u(std::uint64_t value) {  // unsigned LEB128
        do {
            std::uint8_t out = value & 0x7f;
            value >>= 7;
            bytes.push_back(value ? out | 0x80 : out);
        } while (value);
    }
    void s(std::int64_t value) {  // signed LEB128
        for (;;) {
            const std::uint8_t out = value & 0x7f;
            value >>= 7;
            const bool done = (value == 0 && !(out & 0x40)) || (value == -1 && (out & 0x40));
            bytes.push_back(done ? out : out | 0x80);
            if (done)
                return;
        }
    }
    // At the head of a loop: whoever computes there goes no further once the program is stopped.
    void stops() {
        op({0x41, 0, 0x28, 2, kStop, 0x04, 0x40, 0x00, 0x0b});
    }
    // An address of the image as an i32, which lies where the global `placed' says, where there is
    // one.
    void address(std::uint64_t at, std::optional<std::uint32_t> placed) {
        byte(0x41), s(static_cast<std::int32_t>(at));
        if (placed)
            byte(0x23), u(*placed), op({0xa7, 0x6a});
    }
    // The same as an i64.
    void address_wide(std::uint64_t at, std::optional<std::uint32_t> placed) {
        byte(0x42), s(static_cast<std::int64_t>(at));
        if (placed)
            byte(0x23), u(*placed), byte(0x7c);
    }
    void name(std::string_view text) {
        u(text.size());
        bytes.insert(bytes.end(), text.begin(), text.end());
    }
    void append(const Code& other) {
        bytes.insert(bytes.end(), other.bytes.begin(), other.bytes.end());
    }
    void sized(const Code& other) {
        u(other.bytes.size());
        append(other);
    }
};

inline std::uint8_t type_byte(ir::Type type) {
    switch (type) {
        case ir::Type::i32:
            return 0x7f;
        case ir::Type::i64:
            return 0x7e;
        case ir::Type::f32:
            return 0x7d;
        case ir::Type::f64:
            return 0x7c;
        case ir::Type::v128:
            return 0x7b;
        case ir::Type::none:
            break;
    }
    return 0x40;
}

// Where the globals that are words of a task begin, and what follows.
struct Indices {
    std::uint32_t first_slot{0};  // the global of word 0
    std::uint32_t imports{0};     // functions imported
    std::uint32_t slot_of{0};     // the function that gives the table's element for an address
    std::uint32_t record{0};      // the first of those that write a record (`record_index`)
    std::uint32_t hear{0};        // what is called where the program is asked for something
    std::uint8_t table{0};        // of the functions a call through an address goes to
    // The global that says where the image is placed; none for one that is where it says.
    std::optional<std::uint32_t> placed;
};

// The functions a module that makes copies has for its records, after `Indices::record`: those that
// write one of 1 to `kMostHeld` values of which the first says which call, those that write one of
// 0 to `kMostHeld` values, and those that read the first 1 to `kMostHeld` of one.
inline constexpr std::uint32_t kMostHeld = 21;  // the site, x19 … x28, x29, sp, v8 … v15
inline constexpr std::uint32_t kRecordFunctions = 3 * kMostHeld + 1;
inline std::uint32_t writes_record(std::uint32_t values, bool with_site) {
    return with_site ? values - 1 : kMostHeld + values;
}
inline std::uint32_t reads_record(std::uint32_t values) {
    return 2 * kMostHeld + values;
}

// The operations of okir that wasm has none of, written with those it has, and calls to the helpers
// where that is long. The callees of `function` are renumbered for a module with `helpers` more
// functions.
struct Helpers {
    std::map<std::string, std::uint32_t, std::less<>> index;  // of each helper, by name
    std::uint32_t functions{0};                               // of the module without them
    Features features;
};
// The helpers, as functions of okir; their calls to one another are by their places among them.
ir::Module helper_module();
ir::Function lower(const ir::Module& program, const ir::Function& function, const Helpers& helpers);

// The body of a function: the locals past its parameters, its code, and the places in it where what
// is taken on entry is put back (before each `return`) and set again (where a `catch` has taken
// what it caught).
struct Body {
    std::vector<ir::Type> declared;
    Code code;
    std::vector<std::size_t> returns, caught;
    std::vector<std::uint32_t> records;  // the functions for records that it calls
};
std::expected<Body, ir::Problem>
body_of(const ir::Module& program, const ir::Function& function, const Indices& indices,
        const Features& features,
        const std::function<std::uint32_t(const ir::Signature&)>& type_of);

// The declarations of locals, as a body of the code section begins: runs of one type.
inline Code locals_of(std::span<const ir::Type> declared) {
    std::vector<std::pair<std::uint32_t, ir::Type>> runs;
    for (const auto type : declared) {
        if (runs.empty() || runs.back().second != type)
            runs.push_back({1, type});
        else
            ++runs.back().first;
    }
    Code out;
    out.u(runs.size());
    for (const auto& [count, type] : runs)
        out.u(count), out.byte(type_byte(type));
    return out;
}

}  // namespace okbc::wasm
