// No name in the sources is a word the language gives a meaning: `module`, `import`, `final` and
// `override` are used as the language uses them and not otherwise. What says so reads every source,
// past comments and the text of strings.
import std;
import mcpplibs.mtest;

using namespace mcpplibs::mtest;

namespace {

// The words of a source, each with its line, and the punctuation between them as words of one
// character.
std::vector<std::pair<std::string, int>> words(const std::string& text) {
    std::vector<std::pair<std::string, int>> out;
    int line = 1;
    const auto word_char = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    };
    const auto past = [&](std::size_t& at, std::size_t to) {
        for (; at < to && at < text.size(); ++at)
            line += text[at] == '\n';
    };
    for (std::size_t at = 0; at < text.size();) {
        const char c = text[at];
        if (text.compare(at, 2, "//") == 0) {
            past(at, text.find('\n', at));
        } else if (text.compare(at, 2, "/*") == 0) {
            past(at, text.find("*/", at + 2) + 2);
        } else if (text.compare(at, 2, "R\"") == 0) {
            const auto open = text.find('(', at);
            const auto close = ")" + text.substr(at + 2, open - at - 2) + "\"";
            past(at, text.find(close, open) + close.size());
        } else if (c == '"' || c == '\'') {
            std::size_t to = at + 1;
            while (to < text.size() && text[to] != c)
                to += text[to] == '\\' ? 2 : 1;
            past(at, to + 1);
        } else if (std::isdigit(static_cast<unsigned char>(
                       c))) {  // with its separators, which are no quotes
            while (at < text.size() && (word_char(text[at]) || text[at] == '\'' || text[at] == '.'))
                ++at;
        } else if (word_char(c)) {
            std::size_t to = at;
            while (to < text.size() && word_char(text[to]))
                ++to;
            out.push_back({text.substr(at, to - at), line});
            at = to;
        } else {
            if (!std::isspace(static_cast<unsigned char>(c)))
                out.push_back({std::string(1, c), line});
            line += c == '\n';
            ++at;
        }
    }
    return out;
}

// The places in `text` where one of the four is used as a name.
std::vector<int> named(const std::string& text) {
    const auto all = words(text);
    std::vector<int> out;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& [word, line] = all[i];
        const auto before = [&](std::size_t back) {
            return i >= back ? std::string_view{all[i - back].first} : std::string_view{};
        };
        const bool starts_line = i == 0 || all[i - 1].second != line ||
                                 (before(1) == "export" && (i == 1 || all[i - 2].second != line));
        if (word == "module" || word == "import") {
            // A declaration: the first word of its line (or after `export`), followed by a name, a
            // partition or `;`.
            const bool declares = starts_line && i + 1 < all.size() &&
                                  (all[i + 1].first == ";" || all[i + 1].first == ":" ||
                                   std::isalpha(static_cast<unsigned char>(all[i + 1].first[0])));
            if (!declares)
                out.push_back(line);
        } else if (word == "final" || word == "override") {
            const bool specifies = before(1) == ")" || before(1) == "const" ||
                                   before(1) == "noexcept" || before(2) == "class" ||
                                   before(2) == "struct";
            if (!specifies)
                out.push_back(line);
        }
    }
    return out;
}

}  // namespace

UTest names{"no name is a word the language means something by", [] {
                "the sources"_test = [] {
                    const auto root =
                        std::filesystem::path{std::source_location::current().file_name()}
                            .parent_path()
                            .parent_path()
                            .parent_path();
                    std::string found;
                    std::size_t read = 0;
                    for (const auto* under : {"src", "apps", "tests"})
                        for (const auto& entry :
                             std::filesystem::recursive_directory_iterator{root / under}) {
                            const auto extension = entry.path().extension();
                            if (!entry.is_regular_file() ||
                                (extension != ".cpp" && extension != ".cppm"))
                                continue;
                            std::ifstream in{entry.path()};
                            const std::string text{std::istreambuf_iterator<char>{in}, {}};
                            ++read;
                            for (const auto line : named(text))
                                found += std::format("{}:{} ",
                                                     std::filesystem::relative(entry.path(), root)
                                                         .string(),
                                                     line);
                        }
                    expect(read > 20u) << "sources read: " << read;
                    expect(found.empty()) << "used as a name at " << found;
                };
                "it sees one"_test = [] {
                    expect(eq(named("import std;\nexport module a.b;\nint f() { int module = 1; "
                                    "return module; }\n")
                                  .size(),
                              2u));
                    expect(eq(named("auto& import = x;\n").size(), 1u));
                    expect(eq(named("// module\nconst char* s = \"import\"; struct A final {}; "
                                    "void g() override;\n")
                                  .size(),
                              0u));
                };
            }};
