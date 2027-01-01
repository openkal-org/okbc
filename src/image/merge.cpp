// A program and the images it needs, as one image: each library is laid after what comes before it,
// at a multiple of 65536, its addresses moved with it; a name one of them defines is bound to the
// definition, looked for as a loader looks, the program first and then the libraries as they are
// given; and what runs before and after each is put into the arrays the program's dynamic section
// names, the libraries' first.
module okbc.image;

import std;

namespace okbc::image {

namespace {

constexpr std::uint64_t kNull = 0, kInit = 12, kFini = 13, kInitArray = 25, kFiniArray = 26,
                        kInitArraySize = 27, kFiniArraySize = 28, kDebug = 21;

std::uint64_t word_at(const Image& image, std::uint64_t at) {
    std::uint64_t out = 0;
    if (at <= image.memory.size() && image.memory.size() - at >= 8)
        std::memcpy(&out, image.memory.data() + at, 8);
    return out;
}
void put_word(Image& image, std::uint64_t at, std::uint64_t value) {
    if (at <= image.memory.size() && image.memory.size() - at >= 8)
        std::memcpy(image.memory.data() + at, &value, 8);
}

// The addresses of the functions run before (`before`) or after an image, in the order a loader
// calls them: its function of DT_INIT and the array of it, or its function of DT_FINI and then its
// array, which is called backwards.
std::vector<std::uint64_t> runs(const Image& image,
                                const std::unordered_map<std::uint64_t, const Pointer*>& pointers,
                                bool before) {
    std::map<std::uint64_t, std::uint64_t> dynamic;
    for (std::uint64_t at = image.dynamic;
         image.dynamic && at + 16 <= image.memory.size() && word_at(image, at) != kNull; at += 16)
        dynamic.try_emplace(word_at(image, at), word_at(image, at + 8));
    std::vector<std::uint64_t> out;
    if (const auto one = dynamic.find(before ? kInit : kFini); one != dynamic.end() && one->second)
        out.push_back(one->second);
    const auto array = dynamic.find(before ? kInitArray : kFiniArray);
    const auto size = dynamic.find(before ? kInitArraySize : kFiniArraySize);
    if (array == dynamic.end() || size == dynamic.end())
        return out;
    // An array lies within the image: a damaged one that says more is read to the image's end.
    const auto count = std::min<std::uint64_t>(size->second, image.memory.size()) / 8;
    for (std::uint64_t i = 0, at = array->second; i < count; ++i, at += 8)
        if (const auto found = pointers.find(at);
            found != pointers.end() && found->second->import_index == kNone)
            out.push_back(found->second->value);
    return out;
}

}  // namespace

std::expected<Image, Refusal> merge(Image whole, std::vector<Image> libraries) {
    std::set<std::string_view> given;
    for (const auto& each : libraries)
        given.insert(each.soname);
    const auto needs = [&](const Image& image) -> std::expected<void, Refusal> {
        for (const auto& name : image.needed)
            if (!given.contains(name))
                return std::unexpected(
                    Refusal{{}, 0, std::format("it needs {}, which was not given", name)});
        return {};
    };
    if (const auto held = needs(whole); !held)
        return std::unexpected(held.error());
    for (const auto& each : libraries)
        if (const auto held = needs(each); !held)
            return std::unexpected(held.error());

    // Each image's pointers with its imports still its own, and where each lies.
    std::vector<Image*> images{&whole};
    for (auto& each : libraries)
        images.push_back(&each);
    std::vector<std::uint64_t> at{0};
    std::uint64_t end = whole.memory.size();
    for (auto& library : libraries) {
        end = (end + 65535) / 65536 * 65536;
        at.push_back(end);
        end += library.memory.size();
    }
    if (end > (std::uint64_t{1} << 31))
        return std::unexpected(
            Refusal{{}, 0, "the program and what it needs take more than 2 GiB"});
    std::unordered_map<std::string, Definition> defined;
    for (std::size_t i = 0; i < images.size(); ++i)
        for (const auto& [name, each] : images[i]->defined)
            defined.try_emplace(name, Definition{each.address + at[i], each.weak});

    std::vector<Import> imports;
    std::unordered_map<std::string, std::uint32_t> numbers;
    std::vector<std::vector<std::uint64_t>> before(images.size()), after(images.size());
    std::vector<Pointer> pointers;
    for (std::size_t i = 0; i < images.size(); ++i) {
        auto& image = *images[i];
        const auto shift = at[i];
        for (auto& pointer : image.pointers) {
            // What a library defines weakly the program may have its own of, for all of them.
            if (pointer.weak != kNone) {
                const auto& name = image.weak[pointer.weak];
                const auto its = whole.defined.find(name);
                pointer.weak = kNone;
                if (i > 0 && its != whole.defined.end() && !its->second.weak) {
                    pointer.value += its->second.address - image.defined.at(name).address;
                    continue;
                }
            }
            if (pointer.import_index != kNone) {
                const auto& imported = image.imports[pointer.import_index];
                if (const auto* found = find(defined, imported.name, imported.version)) {
                    pointer.value += found->address, pointer.import_index = kNone;
                } else {
                    const auto [number, is_new] =
                        numbers.try_emplace(imported.name + "@" + imported.version,
                                            static_cast<std::uint32_t>(imports.size()));
                    if (is_new)
                        imports.push_back(imported);
                    else
                        imports[number->second].weak =
                            imports[number->second].weak && imported.weak,
                        imports[number->second].object |= imported.object;
                    pointer.import_index = number->second;
                }
            } else if (!pointer.absolute) {
                pointer.value += shift;
            }
        }
        std::unordered_map<std::uint64_t, const Pointer*> of;
        for (const auto& pointer : image.pointers)
            of[pointer.at] = &pointer;
        before[i] = runs(image, of, true), after[i] = runs(image, of, false);
        // The function of DT_INIT and DT_FINI is as the image states it, before its addresses
        // moved.
        for (auto* list : {&before[i], &after[i]}) {
            std::map<std::uint64_t, std::uint64_t> dynamic;
            for (std::uint64_t entry = image.dynamic;
                 image.dynamic && word_at(image, entry) != kNull &&
                 entry + 16 <= image.memory.size();
                 entry += 16)
                dynamic.try_emplace(word_at(image, entry), word_at(image, entry + 8));
            const auto one = dynamic.find(list == &before[i] ? kInit : kFini);
            if (one != dynamic.end() && one->second && !list->empty() &&
                list->front() == one->second)
                list->front() += shift;
        }
        for (auto pointer : image.pointers) {
            pointer.at += shift;
            pointers.push_back(pointer);
        }
    }

    for (std::size_t i = 1; i < images.size(); ++i) {
        auto& library = *images[i];
        const auto shift = at[i];
        whole.memory.resize(shift);
        whole.memory.insert(whole.memory.end(), library.memory.begin(), library.memory.end());
        for (const auto& range : library.code)
            whole.code.push_back({range.begin + shift, range.end + shift});
        for (auto function : library.functions) {
            function.address += shift;
            for (auto& pad : function.pads)
                pad += shift;
            for (auto& site : function.sites) {
                site.begin += shift;
                site.end += shift;
                site.pad += shift;
            }
            whole.functions.push_back(std::move(function));
        }
        for (const auto& each : library.exports)
            whole.exports.push_back({each.name, each.address + shift});
        for (const auto& [address, name] : library.names)
            whole.names.try_emplace(address + shift, name);
        for (auto each : library.systems) {
            each.image.begin += shift, each.image.end += shift;
            for (auto* address :
                 {&each.find, &each.leave, &each.own, &each.named, &each.call, &each.told})
                *address += *address ? shift : 0;
            whole.systems.push_back(each);
        }
        whole.openkal = whole.openkal && library.openkal;
        whole.libraries.push_back({library.soname, shift, library.digest});
    }
    whole.weak.clear();
    whole.imports = std::move(imports);
    whole.pointers = std::move(pointers);
    whole.defined = std::move(defined);

    // What runs before and after: the libraries', those a later one needs first, and then the
    // program's.
    std::vector<std::uint64_t> initialisers, finalisers;
    for (std::size_t i = images.size(); i-- > 1;)
        initialisers.append_range(before[i]), finalisers.append_range(after[i]);
    initialisers.append_range(before[0]), finalisers.append_range(after[0]);
    const auto array = [&](const std::vector<std::uint64_t>& of) {
        const auto begin = (whole.memory.size() + 7) / 8 * 8;
        whole.memory.resize(begin + of.size() * 8);
        for (std::size_t k = 0; k < of.size(); ++k)
            whole.pointers.push_back({.at = begin + k * 8, .value = of[k]});
        return begin;
    };
    const auto first = array(initialisers), last = array(finalisers);

    // The program's dynamic section names the two arrays; its own DT_INIT and DT_FINI are in them.
    if (!whole.dynamic)
        return std::unexpected(Refusal{{}, 0, "the program has no dynamic section"});
    std::vector<std::uint64_t> free;
    std::map<std::uint64_t, std::uint64_t> slots;
    std::uint64_t entry = whole.dynamic;
    for (; entry + 16 <= whole.dynamic + whole.dynamic_size && word_at(whole, entry) != kNull;
         entry += 16) {
        const auto tag = word_at(whole, entry);
        if (tag == kInit || tag == kFini)
            free.push_back(entry);
        else
            slots.try_emplace(tag, entry);
    }
    for (auto spare = entry; spare + 32 <= whole.dynamic + whole.dynamic_size; spare += 16)
        free.push_back(spare);
    const std::array<std::pair<std::uint64_t, std::uint64_t>, 4> wanted{
        {{kInitArray, first},
         {kInitArraySize, initialisers.size() * 8},
         {kFiniArray, last},
         {kFiniArraySize, finalisers.size() * 8}}};
    std::size_t used = 0;
    for (const auto& [tag, value] : wanted) {
        auto found = slots.find(tag);
        std::uint64_t slot = 0;
        if (found != slots.end()) {
            slot = found->second;
        } else {
            if (used == free.size())
                return std::unexpected(Refusal{{},
                                               0,
                                               "the program's dynamic section has no room for what "
                                               "runs before and after"});
            slot = free[used++];
        }
        put_word(whole, slot, tag), put_word(whole, slot + 8, value);
    }
    for (; used < free.size(); ++used)
        if (word_at(whole, free[used]) == kInit || word_at(whole, free[used]) == kFini)
            put_word(whole, free[used], kDebug), put_word(whole, free[used] + 8, 0);
    return whole;
}

}  // namespace okbc::image
