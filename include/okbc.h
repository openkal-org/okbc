/* libokbc --- a program that is already built, made into the same program for another target,
 * without its source: the bytes of an ok image (openkal image format) and a target go in; the
 * output's bytes, what could not be translated and a report come out.
 *
 * The C ABI is the interface; the module `okbc' exports the same names. Prefix `okbc_'. The library
 * reads no file, starts no process, asks the platform for nothing but memory, and keeps nothing
 * between calls, so that several translations may run at once in one process. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned long long okbc_u64;
typedef unsigned int okbc_u32;
typedef __SIZE_TYPE__ okbc_size;

/* The targets. */
enum {
    OKBC_WASM = 0, /* a WebAssembly module as docs/spec/module.md describes it */
    OKBC_OKIR = 1, /* the form between, as text (docs/spec/okir.md) */
};

/* The features the engine that is to run a module has beyond what every one has. */
enum {
    OKBC_RELAXED_SIMD = 1,
    OKBC_WIDE_ARITHMETIC = 2,
};

/* How the output is to be. */
enum {
    OKBC_NAMES = 1,   /* the module's functions named by the image's symbols */
    OKBC_PARTIAL = 2, /* written although places are not translated: they trap */
    OKBC_NO_COPIES =
        4, /* no copy of the program is begun: kal_space_start fails, and nothing is made for one */
};

/* What a translation came to. */
enum {
    OKBC_DONE = 0,
    OKBC_REFUSED = 1, /* the image is not translated; one place says why */
    OKBC_INCOMPLETE =
        2, /* places are not translated and OKBC_PARTIAL was not given: nothing is written */
};

/* A library an image needs, or a program of Linux is to run over, by the name it is needed by. */
struct okbc_library {
    const char* name;
    const void* bytes;
    okbc_size size;
};

struct okbc_request {
    const void* image;
    okbc_size size;
    okbc_u32 target;   /* OKBC_WASM, OKBC_OKIR */
    okbc_u32 features; /* the bits OKBC_RELAXED_SIMD, OKBC_WIDE_ARITHMETIC */
    okbc_u32 flags;    /* the bits OKBC_NAMES, OKBC_PARTIAL, OKBC_NO_COPIES */
    okbc_u64 base;     /* where the image lies in the module's memory; 0 for 0x10000 */
    /* The libraries the image needs, merged with it into one module; null where it needs none. */
    const struct okbc_library* needed;
    okbc_size needed_count;
    okbc_u32 threads; /* to work on; 0: as many as suit the image and the machine */
    /* Where `written' is not 0, `image' is none, but code that a program wrote into its memory at
     * `base' as it ran, and what it leads to from `entries', addresses of that memory, is
     * translated (docs/spec/module.md, "Code that a program writes"). */
    int written;
    const okbc_u64* entries;
    okbc_size entry_count;
};

/* The name under which the module of an image, made without features and flags, is kept
 * (docs/spec/module.md): written to `key', OKBC_KEY_SIZE bytes, with a zero at its end. Of the
 * request the image and the libraries count. */
enum { OKBC_KEY_SIZE = 96 };
void okbc_key(const struct okbc_request* request, char* key);

/* A place of the image that is not translated, and traps in the output; or why the image is
 * refused. The strings last until the call that gives them returns. `function' and `rule' may be
 * empty. `extension' is not 0 where only an instruction of an extension the host does not offer
 * (SVE, SME, MTE) is there: such a place holds nothing back. */
struct okbc_place {
    const char* function;
    const char* rule; /* of docs/spec/images.md */
    const char* what;
    okbc_u64 address;
    int extension;
};

struct okbc_report {
    okbc_u32 functions;  /* of the image */
    okbc_u32 places;     /* not translated, the extensions' apart */
    okbc_u32 extensions; /* places of extensions that are absent */
    okbc_u32 untold;     /* functions taken to keep the calling convention without proof */
    okbc_u64 code_bytes; /* of the image's functions */
    okbc_u64 output_bytes;
    okbc_u64 base, end, entry; /* of the image as it lies in the module's memory */
};

/* What a translation gives, to whoever asked for it. Any function may be null. `place' is called
 * once for each place, the extensions' after the others, then `write' once with the whole output.
 * Before them `progress' is told how much of the work is done, in percent, each time it is more:
 * where a module of WebAssembly is made, on the thread that asked. */
struct okbc_sink {
    void* context;
    void (*place)(const struct okbc_place* place, void* context);
    void (*write)(const void* bytes, okbc_size size, void* context);
    void (*progress)(okbc_u32 percent, void* context);
};

/* Returns OKBC_DONE, OKBC_REFUSED or OKBC_INCOMPLETE. `report' may be null; where the image is
 * refused it is zeros. */
int okbc_translate(const struct okbc_request* request, const struct okbc_sink* sink,
                   struct okbc_report* report);

/* A program of Linux linked with musl, and the libraries it is to run over, one of them the C
 * library (libokrt). */
struct okbc_program {
    const void* program;
    okbc_size size;
    const struct okbc_library* needed;
    okbc_size needed_count;
};

/* Makes the ok image of a program of Linux (the front end): `write' is given the image, and `place'
 * once for each name the program imports that no library has, which is a function of the image that
 * fails with ENOSYS. `report' says the image's functions in `functions'. Returns OKBC_DONE, or
 * OKBC_REFUSED with one place that says why. */
int okbc_make_image(const struct okbc_program* program, const struct okbc_sink* sink,
                    struct okbc_report* report);

/* The version of the library. */
const char* okbc_version(void);

#ifdef __cplusplus
}
#endif
