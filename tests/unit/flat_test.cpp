// The C interface: what it gives is what the module's translate gives, an image that cannot be read
// is refused with one place that says why, and the flags and features are taken.
import std;
import mcpplibs.mtest;
import okbc;

using namespace mcpplibs::mtest;

namespace {

struct Given {
    std::vector<std::byte> output;
    std::vector<std::string> places;
    int writes{0};
};

void take_place(const okbc_place* place, void* context) {
    static_cast<Given*>(context)->places.emplace_back(place->what);
}
void take_output(const void* bytes, okbc_size size, void* context) {
    auto& given = *static_cast<Given*>(context);
    const auto at = static_cast<const std::byte*>(bytes);
    given.output.assign(at, at + size), ++given.writes;
}

std::vector<std::byte> zlib() {
    const auto file = std::filesystem::path{std::source_location::current().file_name()}
                          .parent_path()
                          .parent_path() /
                      "e2e" / "data" / "libz.so.1.4";
    std::ifstream in{file, std::ios::binary};
    const std::vector<char> bytes{std::istreambuf_iterator<char>{in}, {}};
    const auto view = std::as_bytes(std::span(bytes));
    return {view.begin(), view.end()};
}

}  // namespace

UTest Flat__GivesWhatTheModuleGives{"Flat.GivesWhatTheModuleGives", tag{"library"}, [] {
                                        const auto image = zlib();
                                        expect(fatal(!image.empty()));
                                        Given given;
                                        const okbc_sink sink{.context = &given,
                                                             .place = take_place,
                                                             .write = take_output};
                                        const okbc_request request{.image = image.data(),
                                                                   .size = image.size(),
                                                                   .target = OKBC_WASM,
                                                                   .features = 0,
                                                                   .flags = OKBC_NAMES,
                                                                   .base = 0,
                                                                   .needed = nullptr,
                                                                   .needed_count = 0};
                                        okbc_report report{};
                                        expect(okbc_translate(&request, &sink, &report) ==
                                               OKBC_DONE);
                                        const auto made =
                                            okbc::translate({.image = image, .names = true});
                                        expect(fatal(made.has_value()));
                                        expect(given.writes == 1);
                                        expect(given.output == made->output);
                                        expect(report.functions == made->report.functions);
                                        expect(report.output_bytes == made->output.size());
                                        expect(report.places == 0u);
                                        expect(given.places.empty());
                                        expect(std::string_view(okbc_version()) == okbc::kVersion);
                                        // Without a sink the report alone.
                                        okbc_report alone{};
                                        expect(okbc_translate(&request, nullptr, &alone) ==
                                               OKBC_DONE);
                                        expect(alone.output_bytes == report.output_bytes);
                                    }};

UTest Flat__RefusesWhatIsNoImageWithOnePlace{"Flat.RefusesWhatIsNoImageWithOnePlace",
                                             tag{"library"}, [] {
                                                 const std::array<std::byte, 64> nothing{};
                                                 Given given;
                                                 const okbc_sink sink{.context = &given,
                                                                      .place = take_place,
                                                                      .write = take_output};
                                                 const okbc_request request{.image = nothing.data(),
                                                                            .size = nothing.size(),
                                                                            .target = OKBC_WASM,
                                                                            .features = 0,
                                                                            .flags = 0,
                                                                            .base = 0,
                                                                            .needed = nullptr,
                                                                            .needed_count = 0};
                                                 okbc_report report{.functions = 7};
                                                 expect(okbc_translate(&request, &sink, &report) ==
                                                        OKBC_REFUSED);
                                                 expect(given.places.size() == 1u);
                                                 expect(given.writes == 0);
                                                 expect(report.functions == 0u);
                                             }};

UTest Flat__SaysHowFarItIs{"Flat.SaysHowFarItIs", tag{"library"}, [] {
                               const auto image = zlib();
                               expect(fatal(!image.empty()));
                               std::vector<okbc_u32> told;
                               const okbc_sink sink{.context = &told,
                                                    .place = nullptr,
                                                    .write = nullptr,
                                                    .progress = [](okbc_u32 percent,
                                                                   void* context) {
                                                        static_cast<std::vector<okbc_u32>*>(context)
                                                            ->push_back(percent);
                                                    }};
                               const okbc_request request{.image = image.data(),
                                                          .size = image.size(),
                                                          .target = OKBC_WASM,
                                                          .features = 0,
                                                          .flags = 0,
                                                          .base = 0,
                                                          .needed = nullptr,
                                                          .needed_count = 0,
                                                          .threads = 3};
                               expect(okbc_translate(&request, &sink, nullptr) == OKBC_DONE);
                               expect(fatal(told.size() > 10u));
                               expect(std::ranges::is_sorted(told, std::ranges::less_equal{}) &&
                                      told.back() == 100u)
                                   << "each time more, and all of it at the end";
                           }};
