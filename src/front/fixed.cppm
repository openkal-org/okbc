// A program linked to lie at one address (ET_EXEC), which is how most programs linked statically
// are published. Nothing in it says which of its words are addresses, so it cannot lie anywhere
// else; an image counts its addresses from where it is placed. Its headers are written anew here
// with addresses counted from the lowest, a dynamic section that says nothing is added, and where
// it has to lie is kept beside it: in the note of the image, where a translation finds it.
module okbc.front:fixed;

import std;
import :file;

namespace okbc::front {

struct Lies {
    std::uint64_t base{0};  // the one address the image holds at; 0: it holds at any
    // The program headers it was linked with, which its C library reads: in the file, and how many.
    std::uint64_t headers{0};
    std::uint32_t count{0};
};
std::expected<Lies, std::string> count_from_lowest(File& file);

}  // namespace okbc::front
