// The C interface of include/okbc.h, over the module's translate.
module;

#include <okbc.h>

module okbc;

import std;

namespace {

void give(const okbc_sink* sink, const okbc::Gap& gap) {
    if (!sink || !sink->place)
        return;
    const okbc_place place{.function = gap.function.c_str(),
                           .rule = gap.rule.c_str(),
                           .what = gap.what.c_str(),
                           .address = gap.address,
                           .extension = gap.extension ? 1 : 0};
    sink->place(&place, sink->context);
}

}  // namespace

extern "C" const char* okbc_version(void) {
    return okbc::kVersion.data();
}

extern "C" void okbc_key(const okbc_request* asked, char* key) {
    std::vector<okbc::Needed> needed;
    for (okbc_size i = 0; i < asked->needed_count; ++i)
        needed.push_back(
            {asked->needed[i].name,
             {static_cast<const std::byte*>(asked->needed[i].bytes), asked->needed[i].size}});
    const auto made = okbc::key({static_cast<const std::byte*>(asked->image), asked->size}, needed);
    static_assert(sizeof "-wasm32-4294967295" + 64 <= OKBC_KEY_SIZE);
    *std::ranges::copy(made, key).out = '\0';
}

extern "C" int okbc_make_image(const okbc_program* asked, const okbc_sink* sink,
                               okbc_report* report) {
    if (report)
        *report = {};
    okbc::front::Request request;
    request.program = {static_cast<const std::byte*>(asked->program), asked->size};
    for (okbc_size i = 0; i < asked->needed_count; ++i) {
        request.needed.push_back(
            {static_cast<const std::byte*>(asked->needed[i].bytes), asked->needed[i].size});
        request.names.emplace_back(asked->needed[i].name);
    }
    const auto made = okbc::front::make(request);
    if (!made) {
        give(sink, {.function = {},
                    .address = 0,
                    .rule = {},
                    .what = made.error().what,
                    .extension = false});
        return OKBC_REFUSED;
    }
    for (const auto& name : made->missing)
        give(sink, {.function = name,
                    .address = 0,
                    .rule = {},
                    .what = "no library has it: it fails with ENOSYS",
                    .extension = false});
    if (report)
        report->functions = made->functions,
        report->places = static_cast<okbc_u32>(made->missing.size()),
        report->output_bytes = made->bytes.size();
    if (sink && sink->write)
        sink->write(made->bytes.data(), made->bytes.size(), sink->context);
    return OKBC_DONE;
}

extern "C" int okbc_translate(const okbc_request* asked, const okbc_sink* sink,
                              okbc_report* report) {
    if (report)
        *report = {};
    okbc::Request request;
    request.image = {static_cast<const std::byte*>(asked->image), asked->size};
    request.target = asked->target == OKBC_OKIR ? okbc::Target::okir : okbc::Target::wasm;
    request.features.relaxed_simd = asked->features & OKBC_RELAXED_SIMD;
    request.features.wide_arithmetic = asked->features & OKBC_WIDE_ARITHMETIC;
    request.names = asked->flags & OKBC_NAMES;
    request.copies = !(asked->flags & OKBC_NO_COPIES);
    request.threads = asked->threads;
    if (asked->base)
        request.base = asked->base;
    if (asked->written)
        request.written = {.at = asked->base,
                           .entry = asked->entry ? std::optional<std::uint64_t>{asked->entry}
                                                 : std::nullopt};
    for (okbc_size i = 0; i < asked->needed_count; ++i)
        request.needed.push_back(
            {asked->needed[i].name,
             {static_cast<const std::byte*>(asked->needed[i].bytes), asked->needed[i].size}});
    if (sink && sink->progress)
        request.progress = [sink](std::uint32_t percent) {
            sink->progress(percent, sink->context);
        };
    const auto made = okbc::translate(request);
    if (!made) {
        give(sink, made.error());
        return OKBC_REFUSED;
    }
    okbc_u32 places = 0, extensions = 0;
    for (const bool extension : {false, true})
        for (const auto& gap : made->report.gaps)
            if (gap.extension == extension)
                ++(extension ? extensions : places), give(sink, gap);
    const bool written = !places || (asked->flags & OKBC_PARTIAL);
    if (report) {
        const auto& from = made->report;
        *report = {.functions = from.functions,
                   .places = places,
                   .extensions = extensions,
                   .untold = from.untold,
                   .code_bytes = from.code_bytes,
                   .output_bytes = written ? from.output_bytes : 0,
                   .base = from.base,
                   .end = from.end,
                   .entry = from.entry};
    }
    if (!written)
        return OKBC_INCOMPLETE;
    if (sink && sink->write)
        sink->write(made->output.data(), made->output.size(), sink->context);
    return OKBC_DONE;
}
