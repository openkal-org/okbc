// The front end of a program of Linux linked with musl, or of a library it needs: its bytes and
// those of the libraries it is to run over go in, an ok image that needs them comes out. It is not
// compiled again: what an image asks is added to it (docs/spec/images.md, openkal SPEC clause 12),
// and of a program, a little code of the front end's own stands between the loader's way of
// starting a program and Linux's.
export module okbc.front;

import std;

export namespace okbc::front {

struct Request {
    std::span<const std::byte> program;
    std::vector<std::span<const std::byte>>
        needed;  // the libraries it is to run over; one of them of the C library
    std::vector<std::string> names;  // their names, in the same order, as the image is to need them
};

struct Image {
    std::vector<std::byte> bytes;
    // The names the program imports that no library exports and that are not weak: each is a
    // function of the image that fails with ENOSYS.
    std::vector<std::string> missing;
    std::uint32_t functions{0};  // recorded in its search table
};

struct Problem {
    std::string what;
};

std::expected<Image, Problem> make(const Request& request);

}  // namespace okbc::front
