// okbc <image> --to wasm -o <out>: the file read, libokbc asked through its C interface, what it
// gives written and the report printed.
import std;
import mcpplibs.cmdline;
import okbc;

using namespace mcpplibs;

namespace {

std::optional<std::vector<std::byte>> read_file(const std::string& name) {
    std::error_code none;
    std::ifstream in{name, std::ios::binary | std::ios::ate};
    if (!in || std::filesystem::is_directory(name, none))
        return std::nullopt;
    std::vector<std::byte> bytes(static_cast<std::size_t>(in.tellg()));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        return std::nullopt;
    return bytes;
}

// What the library gives: the places as sentences, those of absent extensions apart, and the
// output.
struct Given {
    std::vector<std::string> places, extensions;
    std::vector<std::byte> output;
};

std::string sentence(const okbc_place& place) {
    std::string out = *place.function ? std::string(place.function) + " " : std::string{};
    out += std::format("at {:#x}", place.address);
    if (*place.rule)
        out += std::format(" (rule {})", place.rule);
    return out + ": " + place.what;
}
void take_place(const okbc_place* place, void* context) {
    auto& given = *static_cast<Given*>(context);
    (place->extension ? given.extensions : given.places).push_back(sentence(*place));
}
// Of the front end: the names no library has, or why the program is not made into an image.
void take_missing(const okbc_place* place, void* context) {
    static_cast<Given*>(context)->places.push_back(*place->function ? place->function
                                                                    : place->what);
}
void take_output(const void* bytes, okbc_size size, void* context) {
    const auto at = static_cast<const std::byte*>(bytes);
    static_cast<Given*>(context)->output.assign(at, at + size);
}

// Over itself, on one line that is gone at the end.
void show_progress(okbc_u32 percent, void*) {
    std::print(std::cerr, "{}",
               percent < 100 ? std::format("\rokbc: {}%", percent) : "\r          \r");
    std::cerr.flush();
}

int write_output(const std::string& output, std::span<const std::byte> bytes) {
    std::ofstream out{output, std::ios::binary};
    if (!out || !out.write(reinterpret_cast<const char*>(bytes.data()),
                           static_cast<std::streamsize>(bytes.size()))
                     .flush()) {
        std::println(std::cerr, "okbc: {} cannot be written", output);
        return 1;
    }
    return 0;
}

// The libraries given with --with, read, each named by its file's name.
struct Libraries {
    std::vector<std::vector<std::byte>> bytes;
    std::vector<std::string> names;
    std::vector<okbc_library> list;
};
std::optional<Libraries> read_libraries(const cmdline::ParsedArgs& asked) {
    Libraries out;
    for (const auto& each : asked.option_or_empty("with").values) {
        auto read = read_file(each);
        if (!read) {
            std::println(std::cerr, "okbc: {} cannot be read", each);
            return std::nullopt;
        }
        out.bytes.push_back(std::move(*read));
        out.names.push_back(std::filesystem::path{each}.filename().string());
    }
    for (std::size_t i = 0; i < out.bytes.size(); ++i)
        out.list.push_back({.name = out.names[i].c_str(),
                            .bytes = out.bytes[i].data(),
                            .size = out.bytes[i].size()});
    return out;
}

// A program of Linux made into an image, over the libraries given with --with.
int make_image(const cmdline::ParsedArgs& asked, const std::string& file,
               std::span<const std::byte> program) {
    const auto libraries = read_libraries(asked);
    if (!libraries)
        return 1;
    const okbc_program request{.program = program.data(),
                               .size = program.size(),
                               .needed = libraries->list.data(),
                               .needed_count = libraries->list.size()};
    Given given;
    const okbc_sink sink{.context = &given, .place = take_missing, .write = take_output};
    okbc_report report{};
    if (okbc_make_image(&request, &sink, &report) != OKBC_DONE) {
        std::println(std::cerr, "okbc: {} is not made into an image: {}", file,
                     given.places.empty() ? std::string{} : given.places.front());
        return 1;
    }
    if (!asked.is_flag_set("quiet")) {
        for (const auto& each : given.places)
            std::println(std::cerr, "okbc: no library has {}: it fails with ENOSYS", each);
        std::println(std::cerr,
                     "okbc: {} functions recorded, {} names no library has; image {} bytes",
                     report.functions, report.places, report.output_bytes);
    }
    return write_output(std::string(asked.value("output").value_or(file + ".oke")), given.output);
}

// Whether the bytes begin as an ELF file does; an archive of images (.okb) does not.
bool is_elf(std::span<const std::byte> bytes) {
    constexpr std::string_view kMagic = "\x7f"
                                        "ELF";
    return bytes.size() > kMagic.size() &&
           std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) == 0;
}

int translate(const cmdline::ParsedArgs& asked) {
    const auto file = std::string(asked.positional(0));
    const auto to = asked.value("to").value_or("wasm");
    const auto bytes = read_file(file);
    if (!bytes) {
        std::println(std::cerr, "okbc: {} cannot be read", file);
        return 1;
    }
    if (to == "oke")
        return make_image(asked, file, *bytes);
    okbc_request request{.image = bytes->data(),
                         .size = bytes->size(),
                         .target = to == "okir" ? static_cast<okbc_u32>(OKBC_OKIR)
                                                : static_cast<okbc_u32>(OKBC_WASM),
                         .features = 0,
                         .flags = 0,
                         .base = 0,
                         .needed = nullptr,
                         .needed_count = 0,
                         .threads = 0,
                         .written = 0,
                         .entries = nullptr,
                         .entry_count = 0};
    const auto libraries = read_libraries(asked);
    if (!libraries)
        return 1;
    request.needed = libraries->list.data(), request.needed_count = libraries->list.size();
    if (asked.is_flag_set("key")) {
        if (!is_elf(*bytes)) {
            std::println(std::cerr, "okbc: {} is not an image", file);
            return 1;
        }
        std::array<char, OKBC_KEY_SIZE> key{};
        okbc_key(&request, key.data());
        std::println("{}", key.data());
        return 0;
    }
    for (const auto& feature : asked.option_or_empty("feature").values) {
        if (feature == "relaxed-simd")
            request.features |= OKBC_RELAXED_SIMD;
        else if (feature == "wide-arithmetic")
            request.features |= OKBC_WIDE_ARITHMETIC;
    }
    if (asked.is_flag_set("names"))
        request.flags |= OKBC_NAMES;
    if (asked.is_flag_set("partial"))
        request.flags |= OKBC_PARTIAL;
    if (asked.is_flag_set("no-copies"))
        request.flags |= OKBC_NO_COPIES;
    if (const auto threads = asked.value("threads")) {
        const auto [end, error] =
            std::from_chars(threads->data(), threads->data() + threads->size(), request.threads);
        if (error != std::errc{} || end != threads->data() + threads->size()) {
            std::println(std::cerr, "okbc: --threads takes a number, not {}", *threads);
            return 1;
        }
    }

    std::vector<okbc_u64> entries;
    if (const auto at = asked.value("written-at")) {
        request.written = 1;
        const auto read = [](std::string_view text, okbc_u64& into) {
            const bool hexadecimal = text.starts_with("0x");
            text.remove_prefix(hexadecimal ? 2 : 0);
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), into,
                                                      hexadecimal ? 16 : 10);
            return error == std::errc{} && end == text.data() + text.size();
        };
        bool all = read(*at, request.base);
        for (const auto& each : asked.option_or_empty("entry").values)
            all = read(each, entries.emplace_back()) && all;
        if (!all) {
            std::println(std::cerr, "okbc: --written-at and --entry take an address");
            return 1;
        }
        request.entries = entries.data(), request.entry_count = entries.size();
    }

    Given given;
    const okbc_sink sink{.context = &given,
                         .place = take_place,
                         .write = take_output,
                         .progress = asked.is_flag_set("progress") ? show_progress : nullptr};
    okbc_report report{};
    const auto came = okbc_translate(&request, &sink, &report);
    if (came == OKBC_REFUSED) {
        std::println(std::cerr, "okbc: {} is not translated: {}", file,
                     given.places.empty() ? std::string{} : given.places.front());
        return 1;
    }
    const bool quiet =
        asked.is_flag_set("quiet") && came == OKBC_DONE;  // what stops the output is said always
    if (!quiet) {
        for (const auto& each : given.places)
            std::println(std::cerr, "okbc: not translated: {}", each);
        if (asked.is_flag_set("places"))
            for (const auto& each : given.extensions)
                std::println(std::cerr,
                             "okbc: a trap, reached only with an extension that is absent: {}",
                             each);
        std::println(std::cerr,
                     "okbc: {} functions, {} places not translated, {} more of extensions that are "
                     "absent; code {} bytes, output {} bytes",
                     report.functions, report.places, report.extensions, report.code_bytes,
                     report.output_bytes);
        if (report.untold)
            std::
                println(std::cerr,
                        "okbc: {} functions are taken to keep the calling convention without proof",
                        report.untold);
    }
    if (came == OKBC_INCOMPLETE) {
        std::println(std::cerr, "okbc: nothing written; --partial writes it with a trap at each of "
                                "these places");
        return 1;
    }
    return write_output(std::string(asked.value("output").value_or(to == "okir" ? file + ".okir"
                                                                                : file + ".wasm")),
                        given.output);
}

}  // namespace

int main(int argc, char* argv[]) {
    return cmdline::App("okbc")
        .version(okbc_version())
        .description(
            "A program that is already built, made into the same program for another target")
        .arg(cmdline::Arg("image").required().help(
            "an ok image (.oke), or a shared library of aarch64"))
        .option(cmdline::Option("to")
                    .takes_value()
                    .values({"wasm", "okir", "oke"})
                    .help("what to write (wasm); oke makes an image of a program of Linux"))
        .option(cmdline::Option("with").takes_value().multiple(true).value_name("LIBRARY").help(
            "a library the image needs, or the program of Linux is to run over (libokrt.okso)"))
        .option(cmdline::Option("output").short_name('o').takes_value().value_name("FILE").help(
            "where to write it (<image>.wasm)"))
        .option(
            cmdline::Option("written-at")
                .takes_value()
                .value_name("ADDRESS")
                .help("the file is code that a program wrote at ADDRESS of its memory as it ran"))
        .option(cmdline::Option("entry").takes_value().multiple(true).value_name("ADDRESS").help(
            "where such code is gone to; what this leads to is translated"))
        .option(cmdline::Option("partial").help(
            "write it even where some places are not translated: they trap"))
        .option(cmdline::Option("names").help("name the module's functions by the image's symbols"))
        .option(cmdline::Option("no-copies")
                    .help("for a program that never copies itself (fork): smaller and faster, and "
                          "kal_space_start fails"))
        .option(cmdline::Option("threads").takes_value().value_name("N").help(
            "the threads to work on; what is written does not depend on it (as many as suit)"))
        .option(cmdline::Option("places").help(
            "list also the places that trap because only an absent extension reaches them"))
        .option(cmdline::Option("progress").help("show how much of the work is done, in percent"))
        .option(cmdline::Option("key").help(
            "print the name a cache keeps the module under, and translate nothing"))
        .option(cmdline::Option("quiet").help("say nothing where the output is written"))
        .option(cmdline::Option("feature")
                    .takes_value()
                    .multiple(true)
                    .values({"relaxed-simd", "wide-arithmetic"})
                    .help("a feature the engine has"))
        .action([](const cmdline::ParsedArgs& asked) { return translate(asked); })
        .run(argc, argv);
}
