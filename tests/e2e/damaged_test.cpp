// Images are somebody else's bytes. What reads them is held to damaged ones: a small image of its
// own, one the front end makes and the library that one needs, changed at random from fixed
// beginnings, several thousand times over. So is the code a program writes. Each gives either a
// refusal or what was asked for: no fault, no loop without an end, not much memory. OKBC_DAMAGE
// names one beginning to run alone, or some of them: FIRST-PAST.
import std;
import mcpplibs.mtest;
import mcpplibs.mtest.e2e;
import okbc;

using namespace mcpplibs::mtest;

namespace {

const capability clang_compiler{"clang", {.program = {"clang"}}};
const capability lld{"ld.lld", {.program = {"ld.lld"}}};

using Bytes = std::vector<std::byte>;
using Places = std::vector<std::pair<std::size_t, std::size_t>>;  // [from, to)

std::uint64_t number(const Bytes& file, std::size_t at, int count) {
    std::uint64_t out = 0;
    for (int i = count - 1; i >= 0; --i)
        if (at + static_cast<std::size_t>(i) < file.size())
            out = out << 8 | std::to_integer<std::uint8_t>(file[at + static_cast<std::size_t>(i)]);
    return out;
}

// What the readers go by, for a byte taken at random mostly hits code: the headers, the dynamic
// section, the names, the symbols, the relocations, the notes and the search table of the frames.
Places read_by(const Bytes& file) {
    Places out;
    const auto add = [&](std::uint64_t from, std::uint64_t count) {
        if (from < file.size() && count)
            out.push_back({from, from + std::min<std::uint64_t>(count, file.size() - from)});
    };
    add(0, 64);
    const auto headers = number(file, 32, 8), count = number(file, 56, 2);
    add(headers, count * 56);
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto at = headers + 56 * i;
        const auto type = number(file, at, 4);
        if (type == 2 || type == 4 || type == 0x6474e550)  // PT_DYNAMIC, PT_NOTE, PT_GNU_EH_FRAME
            add(number(file, at + 8, 8), number(file, at + 32, 8));
    }
    const auto sections = number(file, 40, 8), most = number(file, 60, 2);
    add(sections, most * 64);
    for (std::uint64_t i = 0; i < most; ++i) {
        const auto at = sections + 64 * i;
        const auto type = number(file, at + 4, 4);
        if (type == 3 || type == 4 || type == 6 || type == 7 || type == 11)
            add(number(file, at + 24, 8), number(file, at + 32, 8));
    }
    return out;
}

// One to four changes: a byte; a word of 4 or 8 bytes set to 0, all ones, or a number near the
// file's size or near 2^64; the end cut off; two parts exchanged.
Bytes damaged(const Bytes& whole, const Places& places, std::uint64_t beginning) {
    std::mt19937_64 random{beginning};
    const auto below = [&](std::uint64_t bound) { return bound ? random() % bound : 0; };
    Bytes file = whole;
    const auto where = [&]() -> std::size_t {
        if (!places.empty() && below(5) != 0) {
            const auto& [from, to] = places[below(places.size())];
            return std::min<std::size_t>(from + below(to - from), file.size() - 1);
        }
        return below(file.size());
    };
    for (auto changes = 1 + below(4); changes && !file.empty(); --changes) {
        switch (below(8)) {
            case 0:
                file[where()] = static_cast<std::byte>(random());
                break;
            case 1:
                file.resize(below(4) ? file.size() - below(std::min<std::size_t>(file.size(), 256))
                                     : where());
                break;
            case 2:
                {
                    const auto one = where(), other = where();
                    const auto length = 1 + below(64);
                    for (std::size_t i = 0; i < length && std::max(one, other) + i < file.size();
                         ++i)
                        std::swap(file[one + i], file[other + i]);
                    break;
                }
            default:
                {
                    const std::size_t width = below(2) ? 8 : 4;
                    const auto at = where() & ~(width - 1);
                    const std::array<std::uint64_t, 6> values{0,
                                                              ~std::uint64_t{0},
                                                              whole.size() - below(64),
                                                              whole.size() + below(64),
                                                              ~std::uint64_t{0} - below(65536),
                                                              below(64)};
                    const auto value = values[below(values.size())];
                    for (std::size_t i = 0; i < width && at + i < file.size(); ++i)
                        file[at + i] = static_cast<std::byte>(value >> (8 * i));
                }
        }
    }
    return file;
}

// What a damaged file is read by. Nothing where it was held to: a refusal, or a result of a
// bounded size; else why not.
using Read = std::function<std::string(const Bytes&)>;

std::string bounded(std::size_t bytes) {
    return bytes > (std::size_t{64} << 20) ? std::format("a result of {} bytes", bytes)
                                           : std::string{};
}
std::string translated(const std::expected<okbc::Translation, okbc::Refusal>& made) {
    if (!made)  // a refusal that says okbc is wrong is a fault of okbc's
        return made.error().what.contains("okbc itself") ? made.error().what : std::string{};
    return bounded(made->output.size());
}
std::string front_made(const std::expected<okbc::front::Image, okbc::front::Problem>& made) {
    return made ? bounded(made->bytes.size()) : std::string{};
}

void hold(std::string_view what, const Bytes& whole, std::uint64_t beginnings, const Read& read) {
    const auto places = read_by(whole);
    std::uint64_t first = 0, past = beginnings;
    if (const char* const some = std::getenv("OKBC_DAMAGE")) {  // one of them, or FIRST-PAST
        const std::string_view text{some};
        const auto* const end = text.data() + text.size();
        const auto read_to = std::from_chars(text.data(), end, first).ptr;
        past = first + 1;
        if (read_to != end)
            std::from_chars(read_to + 1, end, past);
    }
    // Several are read at a time, each by itself, on threads that are waited for only while they
    // go on: one whose reading does not end is left, and the case says which it was.
    using Clock = std::chrono::steady_clock;
    struct Reader {
        std::uint64_t beginning{0};
        std::optional<Clock::time_point> since;  // nothing: it reads none
    };
    struct Reading {
        std::mutex held;
        std::condition_variable_any changed;
        std::uint64_t next{0};
        std::size_t left{0};  // the threads that go on
        std::vector<Reader> readers;
        std::map<std::uint64_t, std::string> wrong;  // by the beginning
    };
    constexpr std::size_t kMostReaders = 4;
    const auto reading = std::make_shared<Reading>();
    reading->next = first;
    reading->left = std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, kMostReaders);
    reading->readers.resize(reading->left);
    for (std::size_t i = 0; i < reading->readers.size(); ++i)
        std::thread{[reading, i, past, places, &whole, read] {
            std::unique_lock lock{reading->held};
            while (reading->next < past && reading->wrong.empty()) {
                const auto beginning = reading->next++;
                const auto since = Clock::now();
                reading->readers[i] = {beginning, since};
                lock.unlock();
                std::string why;
                try {
                    why = read(damaged(whole, places, beginning));
                } catch (const std::exception& thrown) {
                    why = std::format("an exception: {}", thrown.what());
                }
                if (why.empty() && Clock::now() - since >= std::chrono::seconds{10})
                    why = "it took too long";
                lock.lock();
                reading->readers[i].since.reset();
                if (!why.empty())
                    reading->wrong.emplace(beginning, std::move(why));
            }
            --reading->left;
            reading->changed.notify_all();
        }}.detach();
    std::unique_lock lock{reading->held};
    while (reading->left && !reading->changed.wait_for(lock, std::chrono::milliseconds{200},
                                                       [&] { return reading->left == 0; })) {
        const auto stuck = std::ranges::find_if(reading->readers, [](const Reader& each) {
            return each.since && Clock::now() - *each.since > std::chrono::seconds{30};
        });
        if (stuck != reading->readers.end()) {
            reading->wrong.emplace(stuck->beginning, "the reading does not end");
            break;
        }
    }
    for (const auto& [beginning, why] : reading->wrong)
        expect(fatal(false)) << what << ", beginning " << beginning << ": " << why;
}

struct Images {
    Bytes own;      // an image of the test's own
    Bytes program;  // a program of Linux
    Bytes library;  // the C library that program is to run over
    Bytes made;     // the image the front end makes of the two
    // A library with thread-local variables, the C library that has what keeps them, the image of
    // the one library over the other, and the image of a program over both.
    Bytes kept, threaded, kept_made, apart_made;
    // A program linked statically to lie at one address, and its image.
    Bytes at_one, at_one_made;
};

std::expected<Images, std::string> build() {
    const auto data =
        std::filesystem::path{std::source_location::current().file_name()}.parent_path() / "data";
    const auto there = temp_dir();
    const auto file = [&](std::string_view folder, std::string_view name) {
        return (data / folder / name).string();
    };
    const auto compile = [&](std::string_view target, std::vector<std::string> rest) {
        std::vector<std::string> argv{"clang",
                                      "--no-default-config",
                                      std::format("--target={}", target),
                                      "-ffreestanding",
                                      "-ffixed-x18",
                                      "-fuse-ld=lld",
                                      "-nostdlib",
                                      "-O2",
                                      "-fno-builtin",
                                      "-funwind-tables",
                                      "-Wl,-z,max-page-size=65536"};
        argv.append_range(rest);
        return e2e::run({.argv = argv, .cwd = there, .timeout = std::chrono::minutes{2}});
    };
    const auto read = [&](std::string_view name) {
        std::ifstream in{there / name, std::ios::binary};
        const std::vector<char> bytes{std::istreambuf_iterator<char>{in}, {}};
        const auto view = std::as_bytes(std::span(bytes));
        return Bytes{view.begin(), view.end()};
    };
    if (const auto made = compile("aarch64-linux-gnu",
                                  {"-fPIC", "-shared", "-Wl,-e,_start", "-Wl,--eh-frame-hdr", "-o",
                                   "own.oke", file("program", "image.c"), file("program", "note.s"),
                                   file("jumps", "cases.c"), file("jumps", "jump.s")});
        made.status != 0)
        return std::unexpected("own: " + made.err);
    for (const auto& [from, to, name] : {std::tuple{"libc.c", "libc.so", "libc.musl-aarch64.so.1"},
                                         std::tuple{"okrt.c", "libokrt.okso", "libokrt.okso"}})
        if (const auto made =
                compile("aarch64-linux-musl",
                        {"-fPIC", "-shared", "-Wl,--eh-frame-hdr", "-Wl,--hash-style=gnu",
                         std::format("-Wl,-soname,{}", name), "-o", to, file("front", from)});
            made.status != 0)
            return std::unexpected(std::format("{}: {}", to, made.err));
    if (const auto made = compile("aarch64-linux-musl",
                                  {"-fPIE", "-pie", "-Wl,--hash-style=gnu",
                                   "-Wl,--dynamic-linker=/lib/ld-musl-aarch64.so.1", "-o",
                                   "program", file("front", "program.c"), file("front", "start.c"),
                                   file("front", "labels.c"), "libc.so"});
        made.status != 0)
        return std::unexpected("program: " + made.err);
    for (const auto& [to, name, sources] :
         {std::tuple{"libc_threads.so", "libc.musl-aarch64.so.1",
                     std::vector{file("front", "libc.c"), file("front", "threads_names.c")}},
          std::tuple{"libokrt_threads.okso", "libokrt.okso",
                     std::vector{file("front", "okrt.c"), file("front", "threads.c"),
                                 file("front", "statics_library.c"),
                                 "-Wa,-I" + (data / "jumps").string(), file("program", "note.s")}},
          std::tuple{"libkept.so", "libkept.so", std::vector{file("front", "kept.c")}}}) {
        std::vector<std::string> argv{"-fPIC",
                                      "-shared",
                                      "-Wl,--eh-frame-hdr",
                                      "-Wl,--hash-style=gnu",
                                      std::format("-Wl,-soname,{}", name),
                                      "-o",
                                      to};
        argv.append_range(sources);
        if (const auto made = compile("aarch64-linux-musl", std::move(argv)); made.status != 0)
            return std::unexpected(std::format("{}: {}", to, made.err));
    }
    if (const auto made = compile("aarch64-linux-musl",
                                  {"-fPIE", "-pie", "-Wl,--hash-style=gnu",
                                   "-Wl,--dynamic-linker=/lib/ld-musl-aarch64.so.1", "-o", "apart",
                                   file("front", "apart.c"), file("front", "start.c"), "libkept.so",
                                   "libc_threads.so"});
        made.status != 0)
        return std::unexpected("apart: " + made.err);
    if (const auto made =
            compile("aarch64-linux-musl", {"-fno-pie", "-static", "-DFIXED", "-Wl,--eh-frame-hdr",
                                           "-o", "at_one", file("front", "statics.c")});
        made.status != 0)
        return std::unexpected("at one address: " + made.err);
    Images out;
    out.own = read("own.oke"), out.program = read("program"), out.library = read("libokrt.okso");
    const auto made = okbc::front::make(
        {.program = out.program, .needed = {out.library}, .names = {"libokrt.okso"}});
    if (!made)
        return std::unexpected("the front end: " + made.error().what);
    out.made = made->bytes;
    out.kept = read("libkept.so"), out.threaded = read("libokrt_threads.okso");
    const auto kept = okbc::front::make(
        {.program = out.kept, .needed = {out.threaded}, .names = {"libokrt.okso"}});
    if (!kept)
        return std::unexpected("the front end, libkept.so: " + kept.error().what);
    out.kept_made = kept->bytes;
    const auto program = read("apart");
    const auto apart = okbc::front::make({.program = program,
                                          .needed = {out.threaded, out.kept},
                                          .names = {"libokrt.okso", "libkept.so"}});
    if (!apart)
        return std::unexpected("the front end, apart: " + apart.error().what);
    out.apart_made = apart->bytes;
    // What is damaged below is read whole first, or a refusal would hold for every damage.
    if (const auto whole = okbc::translate(
            {.image = out.apart_made,
             .needed = {{"libokrt.okso", out.threaded}, {"libkept.so", out.kept_made}}});
        !whole)
        return std::unexpected("apart, translated: " + whole.error().what);
    out.at_one = read("at_one");
    const auto at_one = okbc::front::make(
        {.program = out.at_one, .needed = {out.threaded}, .names = {"libokrt.okso"}});
    if (!at_one)
        return std::unexpected("the front end, at one address: " + at_one.error().what);
    out.at_one_made = at_one->bytes;
    if (const auto whole =
            okbc::translate({.image = out.at_one_made, .needed = {{"libokrt.okso", out.threaded}}});
        !whole)
        return std::unexpected("at one address, translated: " + whole.error().what);
    return out;
}

void damaged_images_are_read_or_refused() {
    static const auto built = build();  // read by a thread that may be left
    expect(fatal(built.has_value())) << (built ? "" : built.error());
    const auto& images = *built;
    hold("an image", images.own, 1500,
         [](const Bytes& file) { return translated(okbc::translate({.image = file})); });
    hold("a program of Linux", images.program, 1500, [&](const Bytes& file) {
        return front_made(okbc::front::make(
            {.program = file, .needed = {images.library}, .names = {"libokrt.okso"}}));
    });
    hold("an image the front end made", images.made, 1500, [&](const Bytes& file) {
        return translated(
            okbc::translate({.image = file, .needed = {{"libokrt.okso", images.library}}}));
    });
    hold("a library", images.library, 1500, [&](const Bytes& file) {
        const auto why = front_made(okbc::front::make(
            {.program = images.program, .needed = {file}, .names = {"libokrt.okso"}}));
        if (!why.empty())
            return why;
        return translated(
            okbc::translate({.image = images.made, .needed = {{"libokrt.okso", file}}}));
    });
    hold("a library of thread-local variables", images.kept, 1500, [&](const Bytes& file) {
        return front_made(okbc::front::make(
            {.program = file, .needed = {images.threaded}, .names = {"libokrt.okso"}}));
    });
    hold("an image of such a library", images.kept_made, 1500, [&](const Bytes& file) {
        return translated(
            okbc::translate({.image = images.apart_made,
                             .needed = {{"libokrt.okso", images.threaded}, {"libkept.so", file}}}));
    });
    hold("a program at one address", images.at_one, 1500, [&](const Bytes& file) {
        return front_made(okbc::front::make(
            {.program = file, .needed = {images.threaded}, .names = {"libokrt.okso"}}));
    });
    // Its code, as a program would have written it at an address of its own.
    const auto& own = images.own;
    Bytes code;
    std::uint64_t entry = 0;
    for (std::uint64_t i = 0; i < number(own, 56, 2); ++i)
        if (const auto at = number(own, 32, 8) + 56 * i;
            number(own, at, 4) == 1 && number(own, at + 4, 4) & 1) {
            const auto from = own.begin() + static_cast<std::ptrdiff_t>(number(own, at + 8, 8));
            code.assign(from, from + static_cast<std::ptrdiff_t>(number(own, at + 32, 8)));
            entry = number(own, 24, 8) - number(own, at + 16, 8);
        }
    hold("code that a program writes", code, 1500, [&](const Bytes& file) {
        return translated(okbc::translate(
            {.image = file,
             .written = okbc::Written{.at = 0x40010, .entries = {0x40010 + entry}}}));
    });
    hold("its image", images.at_one_made, 1500, [&](const Bytes& file) {
        return translated(
            okbc::translate({.image = file, .needed = {{"libokrt.okso", images.threaded}}}));
    });
}

}  // namespace

E2E Damaged__ImagesAreReadOrRefused{"Damaged.ImagesAreReadOrRefused", tag{"damaged"}, [] {
                                        "thousands of them are each read or refused"_test
                                            [clang_compiler][lld] =
                                                [] { damaged_images_are_read_or_refused(); };
                                    }};
