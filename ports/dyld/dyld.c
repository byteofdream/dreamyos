/* dreamyOS x86_64 dynamic linker. XNU mapped the executable and entered
 * start.c, then musl initialized TLS and the ELF namespace for this PIE. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

/* Use the SDK's file format declarations with musl's integer types. */
#define _INT64_T
#define __LITTLE_ENDIAN__ 1
#include <mach-o/loader.h>

typedef const struct segment_command_64 Segment;
typedef const struct mach_header_64 Header;
typedef struct image Image;
typedef const unsigned char *Bytes;
struct tlv_template {
    pthread_key_t key;
    uintptr_t descriptors;
    size_t descriptor_bytes;
    Bytes data;
    size_t data_size, total, alignment, bias;
};
extern void *tlv_bootstrap(struct tlv_descriptor *);
struct image {
    const char *path;
    void *elf;
    uintptr_t slide, entry;
    Segment *segments[16], *text, *linkedit;
    unsigned nseg, ndep;
    const struct dyld_info_command *info;
    const char *names[64];
    Image *deps[64];
    int initialized, global;
    struct tlv_template tlv;
    /* Resources owned by a pending dlopen, released if a dependency fails. */
    int fd;
    void *header, *mapping;
    size_t mapsize;
};
static Image images[64], libc = { .path = "/usr/lib/libmusl.dylib" };
static unsigned count;
static int main_argc;
static char **main_argv, **main_apple;
#define LENGTH(x) (sizeof(x) / sizeof((x)[0]))

static _Thread_local jmp_buf *recovery;
static _Thread_local char error_text[256];
static _Thread_local int pending;
static pthread_mutex_t image_lock;

static _Noreturn void fail(const char *message, const char *what)
{
    /* Startup failures are fatal. A runtime load instead reports dlerror()
     * and lets the caller keep using the already linked images. */
    if (recovery) {
        snprintf(error_text, sizeof error_text, "%s: %s", message, what);
        pending = 1;
        longjmp(*recovery, 1);
    }
    fprintf(stderr, "dyld: %s: %s\n", message, what);
    _Exit(127);
}

static void check(int valid)
{
    if (!valid) fail("invalid or unsupported Mach-O", "expected x86_64 ld64 dyld info");
}

static int fits(uint64_t start, uint64_t size, uint64_t limit)
{
    return start <= limit && size <= limit - start;
}

static void check_header(Header *h, unsigned type)
{
    check(h->magic == MH_MAGIC_64 && h->cputype == CPU_TYPE_X86_64 && h->filetype == type);
    check(h->sizeofcmds <= 1024 * 1024 && h->ncmds <= h->sizeofcmds / sizeof(struct load_command));
}

/* Keep segment indices exactly as encoded, including the executable's
 * __PAGEZERO. A file offset in __LINKEDIT need not equal its VM offset. */
static void parse(Image *im, Header *h)
{
    Bytes p = (Bytes)(h + 1), end = p + h->sizeofcmds;
    for (unsigned i = 0; i < h->ncmds; i++) {
        const struct load_command *lc = (void *)p;
        check((size_t)(end - p) >= sizeof *lc && lc->cmdsize >= sizeof *lc &&
              lc->cmdsize <= end - p && !(lc->cmdsize & 7));
        switch (lc->cmd) {
        case LC_SEGMENT_64: {
            Segment *s = (void *)p;
            check(lc->cmdsize >= sizeof *s && im->nseg < LENGTH(im->segments));
            check(s->nsects <= (lc->cmdsize - sizeof *s) / sizeof(struct section_64));
            check(!(s->vmaddr & 4095) && !(s->vmsize & 4095) && s->filesize <= s->vmsize);
            check(fits(s->vmaddr, s->vmsize, UINTPTR_MAX) && !(s->initprot & ~7) &&
                  (s->initprot & (PROT_WRITE | PROT_EXEC)) != (PROT_WRITE | PROT_EXEC));
            im->segments[im->nseg++] = s;
            if (!strncmp(s->segname, SEG_TEXT, 16)) im->text = s;
            if (!strncmp(s->segname, SEG_LINKEDIT, 16)) im->linkedit = s;
            break;
        }
        case LC_DYLD_INFO_ONLY: case LC_DYLD_INFO:
            check(lc->cmdsize >= sizeof *im->info);
            im->info = (void *)p;
            break;
        case LC_MAIN: {
            const struct entry_point_command *main_cmd = (void *)p;
            check(lc->cmdsize >= sizeof *main_cmd);
            im->entry = main_cmd->entryoff;
            break;
        }
        case LC_LOAD_DYLIB: {
            const struct dylib_command *d = (void *)p;
            check(lc->cmdsize >= sizeof *d && im->ndep < LENGTH(im->names));
            unsigned off = d->dylib.name.offset;
            check(off >= sizeof *d && off < lc->cmdsize && memchr(p + off, 0, lc->cmdsize - off));
            im->names[im->ndep++] = (const char *)p + off;
            break;
        }
        default:
            if (lc->cmd & LC_REQ_DYLD) fail("unsupported required load command", im->path);
        }
        p += lc->cmdsize;
    }
    check(p == end && im->text && im->linkedit && im->info);
    check(!im->text->fileoff && im->text->filesize >= sizeof *h + h->sizeofcmds &&
          (im->text->initprot & PROT_EXEC) && (im->linkedit->initprot & PROT_READ));
    check(!im->info->weak_bind_size);
}

static void read_at(int fd, void *dest, size_t size, off_t offset, const char *path)
{
    while (size) {
        ssize_t n = pread(fd, dest, size, offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) fail("short read", path);
        dest = (char *)dest + n;
        size -= n;
        offset += n;
    }
}

/* Each dylib gets a single reservation. Anonymous pages supply zero-fill
 * tails and allow fixups without writing to the read-only XFS image. */
static void map_dylib(Image *im)
{
    int fd = im->fd = open(im->path, O_RDONLY);
    if (fd < 0) fail("cannot open", im->path);
    struct mach_header_64 h;
    read_at(fd, &h, sizeof h, 0, im->path);
    check_header(&h, MH_DYLIB);
    struct mach_header_64 *header = im->header = malloc(sizeof h + h.sizeofcmds);
    if (!header) fail("out of memory", im->path);
    *header = h;
    read_at(fd, header + 1, h.sizeofcmds, sizeof h, im->path);
    parse(im, header);
    uintptr_t first = im->text->vmaddr, end = first;
    for (unsigned i = 0; i < im->nseg; ++i) {
        Segment *s = im->segments[i];
        check(s->vmaddr >= end && s->vmaddr + s->vmsize - first <= UINT32_MAX);
        check(fits(s->fileoff, s->filesize, INT64_MAX));
        end = s->vmaddr + s->vmsize;
    }
    void *base = mmap(NULL, end - first, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) fail("cannot reserve mapping", im->path);
    im->mapping = base;
    im->mapsize = end - first;
    im->slide = (uintptr_t)base - first;
    for (unsigned i = 0; i < im->nseg; ++i) {
        Segment *s = im->segments[i];
        if (!s->vmsize) continue;
        void *dest = (void *)(im->slide + s->vmaddr);
        if (mprotect(dest, s->vmsize, PROT_READ | PROT_WRITE)) fail("cannot map segment", im->path);
        read_at(fd, dest, s->filesize, s->fileoff, im->path);
    }
    close(fd);
    im->fd = -1;
}

static Image *open_library(const char *path, int mode)
{
    if (!strcmp(path, libc.path)) return &libc;
    if (*path != '/') fail("dylib needs an absolute install name", path);
    for (unsigned i = 1; i < count; ++i)
        if (!strcmp(path, images[i].path)) return &images[i];
    if (count == LENGTH(images)) fail("too many images", path);
    Image *im = &images[count++];
    im->fd = -1;
    im->path = strdup(path);
    if (!im->path) fail("out of memory", path);
    const char *suffix = strstr(strrchr(path, '/'), ".so");
    if (suffix && (!suffix[3] || suffix[3] == '.')) {
        im->elf = dlopen(path, RTLD_NOW | (mode & RTLD_GLOBAL));
        if (!im->elf) fail(path, dlerror());
    } else {
        map_dylib(im);
    }
    return im;
}

static void discard_images(unsigned first)
{
    while (count > first) {
        Image *im = &images[--count];
        if (im->fd >= 0) close(im->fd);
        if (im->mapping) munmap(im->mapping, im->mapsize);
        if (im->elf) dlclose(im->elf);
        if (im->tlv.descriptors) pthread_key_delete(im->tlv.key);
        free(im->header);
        free((void *)im->path);
        *im = (Image){0};
    }
}

static Bytes link_data(Image *im, unsigned offset, unsigned size)
{
    Segment *s = im->linkedit;
    check(offset >= s->fileoff && fits(offset - s->fileoff, size, s->filesize));
    return (Bytes)(im->slide + s->vmaddr + offset - s->fileoff);
}

/* Bounded LEB128 decoder shared by the export trie and classic fixups. */
static uint64_t leb(Bytes *cursor, Bytes end, int sign)
{
    uint64_t value = 0;
    for (unsigned shift = 0; ; shift += 7) {
        check(*cursor < end && shift < 64);
        unsigned byte = *(*cursor)++;
        if (shift == 63) check(byte == 0 || byte == (sign ? 0x7f : 1));
        value |= (uint64_t)(byte & 0x7f) << shift;
        if (!(byte & 0x80)) {
            if (sign && (byte & 0x40) && shift < 57) value |= UINT64_MAX << (shift + 7);
            return value;
        }
    }
}

static const char *string(Bytes *p, Bytes end)
{
    const char *name = (const char *)*p;
    Bytes nul = memchr(*p, 0, end - *p);
    check(nul != NULL);
    *p = nul + 1;
    return name;
}

static void *macho_dlopen(const char *, int);
static void *macho_dlsym(void *, const char *);
static char *macho_dlerror(void);
static int macho_dlclose(void *);

/* Each image has one key. Its aligned block is created on first access in
 * each thread, after all relocations in the initial values have been applied. */
void *tlv_access(struct tlv_descriptor *d)
{
    struct tlv_template *tls = (void *)d->key;
    void *block = pthread_getspecific(tls->key);
    if (!block) {
        int saved = errno;
        if (posix_memalign(&block, tls->alignment, tls->total + tls->bias))
            fail("cannot allocate thread-local storage", "posix_memalign");
        char *base = (char *)block + tls->bias;
        if (tls->data_size) memcpy(base, tls->data, tls->data_size);
        memset(base + tls->data_size, 0, tls->total - tls->data_size);
        if (pthread_setspecific(tls->key, block)) {
            free(block);
            fail("cannot set thread-local storage", "pthread_setspecific");
        }
        errno = saved;
    }
    return (char *)block + tls->bias + d->offset;
}

/* LC_DYLD_INFO exports use a radix trie. Match one edge per iteration,
 * even when a dylib has had its ordinary symbol table stripped. */
static void *find_export(Image *im, const char *name, int for_dlsym)
{
    if (im == &libc || im->elf) {
        if (!strcmp(name, "__tlv_bootstrap")) return tlv_bootstrap;
        if (!strcmp(name, "_dlopen")) return macho_dlopen;
        if (!strcmp(name, "_dlsym")) return macho_dlsym;
        if (!strcmp(name, "_dlerror")) return macho_dlerror;
        if (!strcmp(name, "_dlclose")) return macho_dlclose;
        if (*name != '_') return NULL;
        void *symbol = dlsym(im->elf ? im->elf : RTLD_DEFAULT, name + 1);
        if (!symbol) dlerror();  /* An intermediate lookup may miss. */
        return symbol;
    }
    unsigned size = im->info->export_size;
    if (!size) return NULL;
    Bytes tree = link_data(im, im->info->export_off, size), end = tree + size, p = tree;
    for (;;) {
        uint64_t length = leb(&p, end, 0);
        check(length <= (size_t)(end - p));
        if (!*name && length) {
            end = p + length;
            uint64_t flags = leb(&p, end, 0);
            check(!(flags & ~(EXPORT_SYMBOL_FLAGS_WEAK_DEFINITION | EXPORT_SYMBOL_FLAGS_KIND_THREAD_LOCAL)));
            uintptr_t addr = im->slide + im->text->vmaddr + leb(&p, end, 0);
            /* Mach-O imports bind the descriptor. C dlsym returns the
             * current thread's actual storage for this variable. */
            if (for_dlsym && (flags & EXPORT_SYMBOL_FLAGS_KIND_THREAD_LOCAL)) {
                size_t offset = addr - im->tlv.descriptors;
                check(offset < im->tlv.descriptor_bytes && !(offset % sizeof(struct tlv_descriptor)));
                return tlv_access((void *)addr);
            }
            return (void *)addr;
        }
        p += length;
        check(p < end);
        unsigned children = *p++;
        for (;;) {
            if (!children--) return NULL;
            const char *edge = string(&p, end);
            size_t len = strlen(edge);
            uint64_t next = leb(&p, end, 0);
            check(len && next < size);
            if (!strncmp(edge, name, len)) {
                name += len;
                p = tree + next;
                break;
            }
        }
    }
}

static _Noreturn void unbound_stub(void)
{
    fail("unexpected lazy stub", "all imports must be bound before main");
}

static uintptr_t resolve(Image *im, int ordinal, const char *name, int weak)
{
    check(name != NULL);
    if (!strcmp(name, "dyld_stub_binder")) return (uintptr_t)unbound_stub;
    void *address = NULL;
    switch (ordinal) {
    case BIND_SPECIAL_DYLIB_SELF:
        address = find_export(im, name, 0);
        break;
    case BIND_SPECIAL_DYLIB_MAIN_EXECUTABLE:
        address = find_export(images, name, 0);
        break;
    case BIND_SPECIAL_DYLIB_FLAT_LOOKUP:
    case BIND_SPECIAL_DYLIB_WEAK_LOOKUP:
        for (unsigned i = 0; i < count && !address; ++i)
            if (images[i].global || !images[i].initialized) address = find_export(&images[i], name, 0);
        if (!address) address = find_export(&libc, name, 0);
        break;
    default:
        check(ordinal > 0 && (unsigned)ordinal <= im->ndep);
        address = find_export(im->deps[ordinal-1], name, 0);
    }
    if (!address && !weak && ordinal != BIND_SPECIAL_DYLIB_WEAK_LOOKUP)
        fail("unresolved symbol", name);
    return (uintptr_t)address;
}

struct location {
    Segment *segment;
    uint64_t off;
};

static void locate(struct location *loc, Image *im, unsigned index, uint64_t off)
{
    check(index < im->nseg);
    loc->segment = im->segments[index];
    check((loc->segment->initprot & PROT_WRITE) && off <= loc->segment->vmsize);
    loc->off = off;
}

static void advance(struct location *loc, uint64_t distance)
{
    /* ld64 groups bindings by symbol and encodes backward steps in the
     * same segment as two's-complement ULEB128 (e.g. from imported TLV
     * pointers back to local TLV descriptors). */
    if (distance > INT64_MAX) {
        check(-distance <= loc->off);
        loc->off -= -distance;
        return;
    }
    check(fits(loc->off, distance, UINT64_MAX));
    loc->off += distance;
}

static void patch(Image *im, struct location *loc, uint64_t times, uint64_t skip,
                  int rebase, uintptr_t value)
{
    Segment *s = loc->segment;
    while (times--) {
        check(s && fits(loc->off, sizeof(uintptr_t), s->vmsize));
        void *slot = (void *)(im->slide + s->vmaddr + loc->off);
        if (rebase) {
            memcpy(&value, slot, sizeof value);
            value += im->slide;
        }
        memcpy(slot, &value, sizeof value);
        advance(loc, sizeof value);
        advance(loc, skip);
    }
}

static void rebase(Image *im)
{
    unsigned size = im->info->rebase_size;
    if (!size) return;
    Bytes p = link_data(im, im->info->rebase_off, size), end = p + size;
    struct location loc = {0};
    while (p < end) {
        unsigned op = *p++, imm = op & REBASE_IMMEDIATE_MASK;
        uint64_t times = 1, skip = 0;
        switch (op & REBASE_OPCODE_MASK) {
        case REBASE_OPCODE_DONE: return;
        case REBASE_OPCODE_SET_TYPE_IMM: check(imm == REBASE_TYPE_POINTER); continue;
        case REBASE_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB:
            locate(&loc, im, imm, leb(&p, end, 0)); continue;
        case REBASE_OPCODE_ADD_ADDR_ULEB: advance(&loc, leb(&p, end, 0)); continue;
        case REBASE_OPCODE_ADD_ADDR_IMM_SCALED: advance(&loc, imm * sizeof(void *)); continue;
        case REBASE_OPCODE_DO_REBASE_IMM_TIMES: times = imm; break;
        case REBASE_OPCODE_DO_REBASE_ULEB_TIMES: times = leb(&p, end, 0); break;
        case REBASE_OPCODE_DO_REBASE_ADD_ADDR_ULEB: skip = leb(&p, end, 0); break;
        case REBASE_OPCODE_DO_REBASE_ULEB_TIMES_SKIPPING_ULEB:
            times = leb(&p, end, 0);
            skip = leb(&p, end, 0);
            break;
        default: fail("unsupported rebase opcode", im->path);
        }
        patch(im, &loc, times, skip, 1, 0);
    }
}

/* Bind lazy pointers eagerly. Each DONE in the lazy stream ends just one
 * record, and the stub helper will never need to run. */
static void bind_stream(Image *im, unsigned offset, unsigned size, int lazy)
{
    if (!size) return;
    Bytes p = link_data(im, offset, size), end = p + size;
    struct location loc = {0};
    int ordinal = 0, weak = 0;
    uint64_t addend = 0;
    const char *name = NULL;
    while (p < end) {
        unsigned op = *p++, imm = op & BIND_IMMEDIATE_MASK;
        uint64_t times = 1, skip = 0;
        switch (op & BIND_OPCODE_MASK) {
        case BIND_OPCODE_DONE:
            if (!lazy) return;
            loc.segment = NULL;
            name = NULL;
            ordinal = weak = 0;
            addend = 0;
            continue;
        case BIND_OPCODE_SET_DYLIB_ORDINAL_IMM: ordinal = imm; continue;
        case BIND_OPCODE_SET_DYLIB_ORDINAL_ULEB: {
            uint64_t index = leb(&p, end, 0);
            check(index <= im->ndep);
            ordinal = index;
            continue;
        }
        case BIND_OPCODE_SET_DYLIB_SPECIAL_IMM: ordinal = imm ? (int)imm - 16 : 0; continue;
        case BIND_OPCODE_SET_SYMBOL_TRAILING_FLAGS_IMM:
            weak = imm & BIND_SYMBOL_FLAGS_WEAK_IMPORT;
            name = string(&p, end);
            continue;
        case BIND_OPCODE_SET_TYPE_IMM: check(imm == BIND_TYPE_POINTER); continue;
        case BIND_OPCODE_SET_ADDEND_SLEB: addend = leb(&p, end, 1); continue;
        case BIND_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB:
            locate(&loc, im, imm, leb(&p, end, 0)); continue;
        case BIND_OPCODE_ADD_ADDR_ULEB: advance(&loc, leb(&p, end, 0)); continue;
        case BIND_OPCODE_DO_BIND: break;
        case BIND_OPCODE_DO_BIND_ADD_ADDR_ULEB: skip = leb(&p, end, 0); break;
        case BIND_OPCODE_DO_BIND_ADD_ADDR_IMM_SCALED: skip = imm * sizeof(void *); break;
        case BIND_OPCODE_DO_BIND_ULEB_TIMES_SKIPPING_ULEB:
            times = leb(&p, end, 0);
            skip = leb(&p, end, 0);
            break;
        default: fail("unsupported bind opcode", im->path);
        }
        patch(im, &loc, times, skip, 0, resolve(im, ordinal, name, weak) + addend);
    }
}

/* ld64 writes template-relative offsets into __thread_vars. Keep any gap
 * between __thread_data and __thread_bss and the alignment of both sections. */
static void prepare_tlv(Image *im)
{
    struct tlv_template *tls = &im->tlv;
    struct tlv_descriptor *vars = NULL;
    uintptr_t first = 0, last = 0;
    tls->alignment = sizeof(void *);
    for (unsigned i = 0; i < im->nseg; ++i) {
        Segment *s = im->segments[i];
        const struct section_64 *sec = (void *)(s + 1);
        for (unsigned j = 0; j < s->nsects; ++j, ++sec) {
            unsigned type = sec->flags & SECTION_TYPE;
            if (type == S_THREAD_LOCAL_INIT_FUNCTION_POINTERS) fail("unsupported TLV initializer", im->path);
            if (!sec->size || (type != S_THREAD_LOCAL_VARIABLES &&
                type != S_THREAD_LOCAL_REGULAR && type != S_THREAD_LOCAL_ZEROFILL)) continue;
            check(sec->addr >= s->vmaddr && fits(sec->addr - s->vmaddr, sec->size, s->vmsize));
            if (type == S_THREAD_LOCAL_VARIABLES) {
                check(!vars && (s->initprot & PROT_WRITE) && !(sec->addr & 7) && !(sec->size % sizeof *vars));
                vars = (void *)(im->slide + sec->addr);
                tls->descriptor_bytes = sec->size;
                continue;
            }
            check(sec->align <= 20 && sec->addr >= last && (s->initprot & PROT_READ));
            if (tls->alignment < (1UL << sec->align)) tls->alignment = 1UL << sec->align;
            if (type == S_THREAD_LOCAL_REGULAR) {
                check(!first);
                tls->data = (Bytes)(im->slide + sec->addr);
                tls->data_size = sec->size;
            }
            if (!first) first = sec->addr;
            last = sec->addr + sec->size;
        }
    }
    if (!vars) return;
    check(first && last - first <= UINT32_MAX);
    tls->total = last - first;
    tls->bias = first & (tls->alignment - 1);
    for (size_t i = 0; i < tls->descriptor_bytes / sizeof *vars; ++i) {
        check(vars[i].thunk == tlv_bootstrap && vars[i].offset < tls->total);
        vars[i].key = (uintptr_t)tls;
    }
    if (pthread_key_create(&tls->key, free)) fail("cannot create thread-local key", im->path);
    tls->descriptors = (uintptr_t)vars;
}

static void fixups(Image *im)
{
    if (im->elf) return;
    const struct dyld_info_command *info = im->info;
    rebase(im);
    bind_stream(im, info->bind_off, info->bind_size, 0);
    bind_stream(im, info->lazy_bind_off, info->lazy_bind_size, 1);
    prepare_tlv(im);
    for (unsigned i = 0; i < im->nseg; ++i) {
        Segment *s = im->segments[i];
        if (!s->vmsize || (im == images && !(s->flags & SG_READ_ONLY))) continue;
        int prot = s->initprot;
        if (s->flags & SG_READ_ONLY) prot &= ~PROT_WRITE;
        if (mprotect((void *)(im->slide + s->vmaddr), s->vmsize, prot))
            fail("cannot set segment protections", im->path);
    }
}

static void constructors(Image *im, int run)
{
    for (unsigned i = 0; i < im->nseg; ++i) {
        Segment *s = im->segments[i];
        const struct section_64 *sect = (void *)(s + 1);
        for (unsigned j = 0; j < s->nsects; ++j, ++sect) {
            unsigned type = sect->flags & SECTION_TYPE;
            if (type != S_MOD_INIT_FUNC_POINTERS && type != S_INIT_FUNC_OFFSETS) continue;
            size_t step = type == S_INIT_FUNC_OFFSETS ? 4 : sizeof(void *);
            check(sect->addr >= s->vmaddr && fits(sect->addr - s->vmaddr, sect->size, s->vmsize));
            check(!(sect->size % step));
            for (uint64_t off = 0; off < sect->size; off += step) {
                uintptr_t fn = 0;
                memcpy(&fn, (void *)(im->slide + sect->addr + off), step);
                if (type == S_INIT_FUNC_OFFSETS) fn += im->slide + im->text->vmaddr;
                check(fn >= im->slide + im->text->vmaddr &&
                      fn - (im->slide + im->text->vmaddr) < im->text->filesize);
                if (run) ((void (*)(int, char **, char **, char **))fn)(
                    main_argc, main_argv, environ, main_apple);
            }
        }
    }
}

static void initialize(Image *im)
{
    if (im->initialized) return;
    im->initialized = 1;
    if (im->elf) return;
    for (unsigned j = 0; j < im->ndep; ++j) initialize(im->deps[j]);
    constructors(im, 1);
}

static void publish(Image *im)
{
    if (im->global) return;
    im->global = 1;
    for (unsigned i = 0; i < im->ndep; ++i) publish(im->deps[i]);
}

/* A growing work list collects the entire dependency graph before binding.
 * Validate constructors before publishing any Mach-O image or running code. */
static void link_images(unsigned first, int mode)
{
    for (unsigned i = first; i < count; ++i)
        for (unsigned j = 0; j < images[i].ndep; ++j)
            images[i].deps[j] = open_library(images[i].names[j], mode);
    for (unsigned i = first; i < count; ++i) {
        fixups(&images[i]);
        constructors(&images[i], 0);
    }
}

static char *macho_dlerror(void)
{
    if (!pending) return dlerror();
    pending = 0;
    return error_text;
}

static void clear_error(void)
{
    pending = 0;
    dlerror();
}

/* The caller owns image_lock. Keep the recovery point inside the critical
 * section so all error paths return to the same unlock in macho_dlopen. */
static void *open_macho(const char *path, int mode)
{
    unsigned first = count;
    jmp_buf context, *outer = recovery;
    if (setjmp(context)) {
        recovery = outer;
        discard_images(first);
        return NULL;
    }
    recovery = &context;
    int binding = mode & (RTLD_LAZY | RTLD_NOW);
    if ((binding != RTLD_LAZY && binding != RTLD_NOW) ||
        (mode & ~(RTLD_LAZY | RTLD_NOW | RTLD_GLOBAL)))
        fail("unsupported dlopen flags", path ? path : "<main>");
    Image *im = path ? open_library(path, mode) : images;
    link_images(first, mode);
    recovery = outer;
    if (mode & RTLD_GLOBAL) publish(im);
    initialize(im);
    return im;
}

static void *macho_dlopen(const char *path, int mode)
{
    clear_error();
    if (path) {
        size_t len = strlen(path);
        if (len < 6 || strcmp(path + len - 6, ".dylib")) return dlopen(path, mode);
    }
    pthread_mutex_lock(&image_lock);
    void *handle = open_macho(path, mode);
    pthread_mutex_unlock(&image_lock);
    return handle;
}

static Image *known_handle(void *handle)
{
    if (handle == &libc) return &libc;
    for (unsigned i = 0; i < count; ++i)
        if (handle == &images[i]) return &images[i];
    return NULL;
}

static void *lookup(Image *im, const char *name)
{
    if (im == images) {
        for (unsigned i = 0; i < count; ++i) {
            if (!images[i].global) continue;
            void *address = find_export(&images[i], name, 1);
            if (address) return address;
        }
        return find_export(&libc, name, 1);
    }
    /* Search a handle and its dependency closure in breadth-first order. */
    Image *queue[LENGTH(images) + 1] = {im};
    unsigned n = 1;
    for (unsigned i = 0; i < n; ++i) {
        Image *cur = queue[i];
        void *address = find_export(cur, name, 1);
        if (address) return address;
        for (unsigned j = 0; j < cur->ndep; ++j) {
            unsigned k = 0;
            while (k < n && queue[k] != cur->deps[j]) ++k;
            if (k == n) queue[n++] = cur->deps[j];
        }
    }
    return NULL;
}

static void *lookup_macho(Image *im, const char *name)
{
    jmp_buf context, *outer = recovery;
    if (setjmp(context)) {
        recovery = outer;
        return NULL;
    }
    recovery = &context;
    if (!im) fail("unsupported RTLD_NEXT", name);
    char symbol[1024] = "_";
    if (strlen(name) >= sizeof symbol - 1) fail("symbol too long", name);
    strcpy(symbol + 1, name);
    void *address = lookup(im, symbol);
    if (!address) fail("symbol not found", name);
    recovery = outer;
    return address;
}

static void *macho_dlsym(void *handle, const char *name)
{
    clear_error();
    pthread_mutex_lock(&image_lock);
    Image *im = handle == RTLD_DEFAULT ? images : known_handle(handle);
    int native = !im && handle != RTLD_NEXT;
    void *address = native ? NULL : lookup_macho(im, name);
    pthread_mutex_unlock(&image_lock);
    return native ? dlsym(handle, name) : address;
}

static int macho_dlclose(void *handle)
{
    clear_error();
    /* Match musl's lifetime rule. Reopening an image reuses its state. */
    pthread_mutex_lock(&image_lock);
    Image *im = known_handle(handle);
    pthread_mutex_unlock(&image_lock);
    return im ? 0 : dlclose(handle);
}

int main(int argc, char **argv)
{
    if (argc != 2) fail("invoke via /usr/lib/dyld", argv[0]);
    char *end;
    uintptr_t address = strtoul(argv[1], &end, 16);
    check(!*end && !(address & 7) && address - (uintptr_t)&address < 1024 * 1024);
    uintptr_t *stack = (uintptr_t *)address;
    Header *h = (void *)stack[0];
    check_header(h, MH_EXECUTE);
    argc = (int)stack[1];
    argv = (char **)(stack + 2);
    char **env = argv + argc + 1, **apple = env;
    while (*apple++) {}
    environ = env;
    main_argc = argc;
    main_argv = argv;
    main_apple = apple;
    Image *main_image = &images[count++];
    main_image->path = argc ? argv[0] : "<main>";
    parse(main_image, h);
    main_image->slide = (uintptr_t)h - main_image->text->vmaddr;
    check(main_image->entry >= sizeof *h + h->sizeofcmds && main_image->entry < main_image->text->filesize);

    /* Constructors can call dlsym or open further libraries on this thread. */
    pthread_mutexattr_t attr;
    if (pthread_mutexattr_init(&attr) || pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE)
        || pthread_mutex_init(&image_lock, &attr)) fail("cannot initialize image lock", main_image->path);
    pthread_mutexattr_destroy(&attr);
    link_images(0, RTLD_GLOBAL);
    publish(main_image);
    pthread_mutex_lock(&image_lock);
    initialize(main_image);
    pthread_mutex_unlock(&image_lock);
    typedef int (*Entry)(int, char **, char **, char **);
    Entry entry = (Entry)((uintptr_t)h + main_image->entry);
    return entry(argc, argv, env, apple);
}
