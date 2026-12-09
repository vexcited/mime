#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCN_CODE 0x00000020u
#define SCN_INITIALIZED 0x00000040u
#define SCN_UNINITIALIZED 0x00000080u
#define SCN_COMDAT 0x00001000u
#define SCN_ALIGN_1 0x00100000u
#define SCN_READ 0x40000000u
#define SCN_WRITE 0x80000000u
#define SCN_LINK_MASK 0xE00000E0u

#define MACHINE_AMD64 0x8664
#define PAGE 0x1000u

enum { DIR_EXPORT = 0, DIR_IMPORT = 1, DIR_EXCEPTION = 3, DIR_RELOC = 5, DIR_DEBUG = 6, DIR_CONFIG = 10, DIR_IAT = 12 };

typedef struct {
    char name[9];
    uint32_t rva, size, flags;
} Section;

typedef struct {
    char *name;
    int section;
} Export;

typedef struct {
    unsigned machine, linker_major, linker_minor, characteristics, basecode;
    uint32_t timestamp, checksum;
    Section sections[96];
    int count;
    uint32_t export_rva, import_rva, import_size, iat_rva, iat_size;
    Export *exports;
    size_t export_count;
} Layout;

typedef struct {
    uint8_t *data;
    size_t size;
} Blob;

[[noreturn]] static void die(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    fputs("kimage: ", stderr);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);
    exit(1);
}

static void *allocate(size_t size)
{
    void *p = calloc(1, size ? size : 1);
    if (!p)
        die("out of memory");
    return p;
}

static Blob read_file(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        die("cannot read %s", path);
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    Blob blob = {allocate((size_t)size + 1), (size_t)size};
    if (fread(blob.data, 1, blob.size, file) != blob.size)
        die("cannot read %s", path);
    fclose(file);
    return blob;
}

static void write_file(const char *path, const void *data, size_t size)
{
    FILE *file = fopen(path, "wb");
    if (!file || fwrite(data, 1, size, file) != size || fclose(file))
        die("cannot write %s", path);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t get64(const uint8_t *p)
{
    return get32(p) | (uint64_t)get32(p + 4) << 32;
}

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}

static uint32_t align_up(uint32_t v, uint32_t to)
{
    return (v + to - 1) & ~(to - 1);
}

/* ------------------------------------------------------------------ the layout */

static int compare_exports(const void *a, const void *b)
{
    return strcmp(((const Export *)a)->name, ((const Export *)b)->name);
}

static int layout_section(const Layout *layout, const char *name)
{
    for (int i = 0; i < layout->count; i++)
        if (!strcmp(layout->sections[i].name, name))
            return i;
    return -1;
}

static void read_layout(const char *path, Layout *layout)
{
    FILE *file = fopen(path, "r");
    if (!file)
        die("cannot read %s", path);
    size_t room = 0;
    char line[512], word[64], name[256], where[64];
    for (int number = 1; fgets(line, sizeof(line), file); number++) {
        unsigned a = 0, b = 0, c = 0;
        if (line[0] == '#' || sscanf(line, "%63s", word) != 1)
            continue;
        if (!strcmp(word, "machine") && sscanf(line, "%*s %i", &a) == 1) {
            layout->machine = a;
        } else if (!strcmp(word, "linker") && sscanf(line, "%*s %u %u", &a, &b) == 2) {
            layout->linker_major = a;
            layout->linker_minor = b;
        } else if (!strcmp(word, "characteristics") && sscanf(line, "%*s %i", &a) == 1) {
            layout->characteristics = a;
        } else if (!strcmp(word, "basecode") && sscanf(line, "%*s %i", &a) == 1) {
            layout->basecode = a;
        } else if (!strcmp(word, "timestamp") && sscanf(line, "%*s %i", &a) == 1) {
            layout->timestamp = a;
        } else if (!strcmp(word, "checksum") && sscanf(line, "%*s %i", &a) == 1) {
            layout->checksum = a;
        } else if (!strcmp(word, "section") && sscanf(line, "%*s %8s %i %i %i", name, &a, &b, &c) == 4 &&
                   layout->count < (int)(sizeof(layout->sections) / sizeof(layout->sections[0]))) {
            Section *s = &layout->sections[layout->count++];
            strcpy(s->name, name);
            s->rva = a;
            s->size = b;
            s->flags = c;
        } else if (!strcmp(word, "directory") && sscanf(line, "%*s %63s %i %i", where, &a, &b) == 3) {
            if (!strcmp(where, "export")) {
                layout->export_rva = a;
            } else if (!strcmp(where, "import")) {
                layout->import_rva = a;
                layout->import_size = b;
            } else if (!strcmp(where, "iat")) {
                layout->iat_rva = a;
                layout->iat_size = b;
            } else {
                die("%s:%d: unknown directory %s", path, number, where);
            }
        } else if (!strcmp(word, "export") && sscanf(line, "%*s %255s %63s", name, where) == 2) {
            int section = layout_section(layout, where);
            if (section < 0)
                die("%s:%d: no section %s", path, number, where);
            if (layout->export_count == room) {
                room = room ? room * 2 : 4096;
                layout->exports = realloc(layout->exports, room * sizeof(Export));
                if (!layout->exports)
                    die("out of memory");
            }
            layout->exports[layout->export_count++] = (Export){strdup(name), section};
        } else {
            die("%s:%d: cannot read the line", path, number);
        }
    }
    fclose(file);
    if (!layout->count)
        die("%s names no section", path);
    qsort(layout->exports, layout->export_count, sizeof(Export), compare_exports);
}

static const Export *layout_export(const Layout *layout, const char *name)
{
    Export key = {(char *)name, 0};
    return bsearch(&key, layout->exports, layout->export_count, sizeof(Export), compare_exports);
}

/*
 * lld-link orders the sections itself: the ones it knows first, then the others by name, and it folds .idata and
 * .edata into .rdata. so the link gives the sections it does not know a name that sorts, Knn, and what the sources
 * put in a section reaches it by /merge. the last step gives the names back.
 */
static bool linker_knows(const char *name)
{
    return !strcmp(name, ".rdata") || !strcmp(name, ".pdata") || !strcmp(name, ".rsrc") || !strcmp(name, ".reloc");
}

static void link_name(const Layout *layout, int index, char out[9])
{
    if (linker_knows(layout->sections[index].name))
        strcpy(out, layout->sections[index].name);
    else
        snprintf(out, 9, "K%02d", index + 1);
}

/* the name the sources give a section: the image tool fills .edata, and .idata is IDATA to the linker. */
static const char *source_name(const char *name)
{
    if (!strcmp(name, ".edata"))
        return nullptr;
    return strcmp(name, ".idata") ? name : "IDATA";
}

/* ------------------------------------------------------------------ images */

typedef struct {
    uint8_t *data;
    size_t size;
    uint32_t pe, optional, table;
    unsigned count;
} Pe;

static Pe open_pe(Blob blob, const char *path)
{
    Pe pe = {blob.data, blob.size, 0, 0, 0, 0};
    if (blob.size < 0x40 || get16(blob.data) != 0x5A4D)
        die("%s is not an image", path);
    pe.pe = get32(blob.data + 0x3C);
    if ((size_t)pe.pe + 24 + 240 > blob.size || get32(blob.data + pe.pe) != 0x4550 || get16(blob.data + pe.pe + 24) != 0x20B)
        die("%s is not a 64-bit image", path);
    pe.count = get16(blob.data + pe.pe + 6);
    pe.optional = pe.pe + 24;
    pe.table = pe.optional + get16(blob.data + pe.pe + 20);
    if ((size_t)pe.table + pe.count * 40 > blob.size)
        die("%s is cut short", path);
    return pe;
}

static uint8_t *pe_section(const Pe *pe, unsigned index)
{
    return pe->data + pe->table + index * 40;
}

static uint8_t *pe_directory(const Pe *pe, int index)
{
    return pe->data + pe->optional + 112 + index * 8;
}

/* a section name of the table, with the long names lld keeps in the string table. */
static void pe_section_name(const Pe *pe, unsigned index, char out[64])
{
    const uint8_t *s = pe_section(pe, index);
    memcpy(out, s, 8);
    out[8] = 0;
    uint32_t symbols = get32(pe->data + pe->pe + 12);
    if (out[0] == '/' && symbols) {
        size_t at = (size_t)symbols + (size_t)get32(pe->data + pe->pe + 16) * 18 + strtoul(out + 1, nullptr, 10);
        if (at < pe->size)
            snprintf(out, 64, "%s", (const char *)pe->data + at);
    }
}

/* ------------------------------------------------------------------ fill */

/*
 * an object with every section the linker does not know, empty, so they exist in the order of the layout, and with
 * what each section lacks to reach the size windows has. the filler has no bytes in the file and joins its section
 * last, by /merge, so the next section starts where windows has it.
 */
static int command_fill(int argc, char **argv)
{
    const char *measured = nullptr, *output = nullptr, *response = nullptr;
    if (argc < 1)
        return 2;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "-m"))
            measured = argv[i + 1];
        else if (!strcmp(argv[i], "-o"))
            output = argv[i + 1];
        else if (!strcmp(argv[i], "-r"))
            response = argv[i + 1];
        else
            return 2;
    }
    if (!output)
        return 2;
    Layout layout = {0};
    read_layout(argv[0], &layout);

    uint32_t have[96] = {0};
    if (measured) {
        Pe pe = open_pe(read_file(measured), measured);
        for (unsigned i = 0; i < pe.count; i++) {
            char name[64], expected[9];
            pe_section_name(&pe, i, name);
            for (int k = 0; k < layout.count; k++) {
                link_name(&layout, k, expected);
                if (!strcmp(name, expected))
                    have[k] += get32(pe_section(&pe, i) + 8);
            }
        }
        bool over = false;
        for (int k = 0; k < layout.count; k++) {
            if (have[k] <= layout.sections[k].size)
                continue;
            fprintf(stderr, "kimage: %s holds 0x%X bytes and windows has 0x%X for it\n", layout.sections[k].name,
                    have[k], layout.sections[k].size);
            over = true;
        }
        if (over)
            return 1;
    }

    typedef struct {
        char name[9];
        uint32_t size, flags;
    } Out;
    Out out[200];
    unsigned count = 0;
    FILE *merges = response ? fopen(response, "w") : nullptr;
    if (response && !merges)
        die("cannot write %s", response);
    for (int k = 0; k < layout.count; k++) {
        const Section *s = &layout.sections[k];
        uint32_t fill = measured ? s->size - have[k] : 0;
        char name[9];
        link_name(&layout, k, name);
        /* nothing merges with the resources or the fixups: they come last, and the fixups move in the last step. */
        if (!strcmp(s->name, ".reloc") || !strcmp(s->name, ".rsrc"))
            continue;
        if (!linker_knows(s->name)) {
            Out *o = &out[count++];
            strcpy(o->name, name);
            o->size = 0;
            o->flags = (s->flags & SCN_LINK_MASK) | SCN_ALIGN_1;
            if (merges && source_name(s->name))
                fprintf(merges, "/merge:%s=%s\n", source_name(s->name), name);
        }
        if (merges)
            fprintf(merges, "/merge:z%02d=%s\n", k + 1, name);
        if (fill) {
            Out *o = &out[count++];
            /*
             * the linker folds .bss into .data after every /merge of the command line, so the filler of the section
             * that takes .data is the last part of .bss.
             */
            if (!strcmp(s->name, ".data"))
                strcpy(o->name, ".bss$zz");
            else
                snprintf(o->name, sizeof(o->name), "z%02d", k + 1);
            o->size = fill;
            /*
             * lld 21 underflows when padding an uninitialized tail in a code
             * section.
             */
            uint32_t kind = s->flags & SCN_CODE
                ? SCN_INITIALIZED
                : SCN_UNINITIALIZED;
            o->flags = kind | SCN_READ | SCN_WRITE | SCN_ALIGN_1;
        }
    }
    if (merges && fclose(merges))
        die("cannot write %s", response);

    size_t size = 20 + (size_t)count * 40;
    uint8_t *object = allocate(size);
    put16(object, layout.machine);
    put16(object + 2, count);
    for (unsigned i = 0; i < count; i++) {
        uint8_t *s = object + 20 + i * 40;
        memcpy(s, out[i].name, strlen(out[i].name));
        put32(s + 16, out[i].size);
        put32(s + 36, out[i].flags);
    }
    write_file(output, object, size);
    return 0;
}

/* ------------------------------------------------------------------ place */

typedef struct {
    char *symbol;
    int section;
} Placement;

static int compare_placements(const void *a, const void *b)
{
    return strcmp(((const Placement *)a)->symbol, ((const Placement *)b)->symbol);
}

/* the routines of the export list that windows keeps out of .text, under the names the kernel defines them by. */
static size_t read_placements(const Layout *layout, const char *def, Placement **out)
{
    FILE *file = fopen(def, "r");
    if (!file)
        die("cannot read %s", def);
    Placement *list = nullptr;
    size_t count = 0, room = 0;
    char line[512], word[256];
    while (fgets(line, sizeof(line), file)) {
        if (sscanf(line, "%255s", word) != 1 || word[0] == ';' || !strcmp(word, "LIBRARY") || !strcmp(word, "EXPORTS"))
            continue;
        char *symbol = strchr(word, '=');
        if (symbol)
            *symbol++ = 0;
        else
            symbol = word;
        const Export *e = layout_export(layout, word);
        if (!e || !(layout->sections[e->section].flags & SCN_CODE) || !strcmp(layout->sections[e->section].name, ".text"))
            continue;
        if (count == room) {
            room = room ? room * 2 : 256;
            list = realloc(list, room * sizeof(*list));
            if (!list)
                die("out of memory");
        }
        list[count++] = (Placement){strdup(symbol), e->section};
    }
    fclose(file);
    qsort(list, count, sizeof(*list), compare_placements);
    for (size_t i = 1; i < count; i++)
        if (!strcmp(list[i].symbol, list[i - 1].symbol) && list[i].section != list[i - 1].section)
            die("%s is exported under names windows keeps in %s and in %s", list[i].symbol,
                layout->sections[list[i - 1].section].name, layout->sections[list[i].section].name);
    *out = list;
    return count;
}

/*
 * the compiler gives every routine a section of its own, named .text. the one of a routine windows keeps elsewhere
 * takes the name of that section, in a copy of the object. the objects to link are listed in a response file.
 */
static int command_place(int argc, char **argv)
{
    if (argc != 4)
        return 2;
    Layout layout = {0};
    read_layout(argv[0], &layout);
    Placement *placements;
    size_t placement_count = read_placements(&layout, argv[1], &placements);
    const char *directory = argv[2];
    Blob list = read_file(argv[3]);
    char path[4096];
    snprintf(path, sizeof(path), "%s/objects.rsp", directory);
    FILE *response = fopen(path, "w");
    if (!response)
        die("cannot write %s", path);

    unsigned number = 0;
    for (char *name = strtok((char *)list.data, "\r\n"); name; name = strtok(nullptr, "\r\n"), number++) {
        Blob object = read_file(name);
        const uint8_t *d = object.data;
        unsigned sections = object.size >= 20 ? get16(d + 2) : 0;
        uint32_t symbols = object.size >= 20 ? get32(d + 8) : 0, symbol_count = object.size >= 20 ? get32(d + 12) : 0;
        if (object.size < 20 || get16(d) != layout.machine || get16(d + 16) ||
            (size_t)20 + sections * 40 > object.size || (size_t)symbols + (size_t)symbol_count * 18 + 4 > object.size)
            die("%s is not an object of the kernel's machine", name);
        const char *strings = (const char *)d + symbols + (size_t)symbol_count * 18;
        bool changed = false;
        for (uint32_t i = 0; i < symbol_count; i++) {
            const uint8_t *symbol = d + symbols + (size_t)i * 18;
            char text[9] = {0};
            const char *symbol_name = text;
            if (get32(symbol))
                memcpy(text, symbol, 8);
            else
                symbol_name = strings + get32(symbol + 4);
            int section = (int16_t)get16(symbol + 12);
            unsigned extra = symbol[17];
            if (symbol[16] == 2 && section > 0 && (unsigned)section <= sections) {
                Placement key = {(char *)symbol_name, 0};
                const Placement *p = bsearch(&key, placements, placement_count, sizeof(*placements), compare_placements);
                uint8_t *header = object.data + 20 + (size_t)(section - 1) * 40;
                if (p && (get32(header + 36) & (SCN_COMDAT | SCN_CODE)) == (SCN_COMDAT | SCN_CODE) &&
                    !memcmp(header, ".text\0\0", 8)) {
                    memset(header, 0, 8);
                    memcpy(header, layout.sections[p->section].name, strlen(layout.sections[p->section].name));
                    changed = true;
                }
            }
            i += extra;
        }
        if (changed) {
            const char *leaf = strrchr(name, '/');
            snprintf(path, sizeof(path), "%s/%04u-%s", directory, number, leaf ? leaf + 1 : name);
            write_file(path, object.data, object.size);
            fprintf(response, "\"%s\"\n", path);
        } else {
            fprintf(response, "\"%s\"\n", name);
        }
        free(object.data);
    }
    if (fclose(response))
        die("cannot write %s/objects.rsp", directory);
    return 0;
}

/* ------------------------------------------------------------------ finish */

typedef struct {
    const Layout *layout;
    Pe in;
    uint8_t *image;
    uint32_t image_size;
} Finish;

static const Section *section_at(const Layout *layout, uint32_t rva)
{
    for (int i = 0; i < layout->count; i++)
        if (rva >= layout->sections[i].rva && rva - layout->sections[i].rva < align_up(layout->sections[i].size, PAGE))
            return &layout->sections[i];
    return nullptr;
}

/* the export directory, which the linker left in .rdata, moves to the address windows has it at. */
static uint32_t move_exports(Finish *f)
{
    const Layout *layout = f->layout;
    uint32_t from = get32(pe_directory(&f->in, DIR_EXPORT)), size = get32(pe_directory(&f->in, DIR_EXPORT) + 4);
    const Section *to = section_at(layout, layout->export_rva);
    if (!size)
        die("the kernel exports nothing");
    if (!to || layout->export_rva - to->rva + size > to->size)
        die("the exports take 0x%X bytes and windows has 0x%X for them", size, to ? to->size : 0);
    uint32_t delta = layout->export_rva - from;
    uint8_t *directory = f->image + layout->export_rva;
    memcpy(directory, f->image + from, size);
    memset(f->image + from, 0, size);
    uint32_t functions = get32(directory + 20), names = get32(directory + 24);
    static const int fields[] = {12, 28, 32, 36};
    for (unsigned i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        uint32_t rva = get32(directory + fields[i]);
        if (rva < from || rva - from >= size)
            die("the export directory is not in one piece");
        put32(directory + fields[i], rva + delta);
    }
    uint8_t *function_table = f->image + get32(directory + 28), *name_table = f->image + get32(directory + 32);
    for (uint32_t i = 0; i < names; i++) {
        uint32_t rva = get32(name_table + i * 4);
        if (rva < from || rva - from >= size)
            die("the export directory is not in one piece");
        put32(name_table + i * 4, rva + delta);
    }
    for (uint32_t i = 0; i < functions; i++) {
        uint32_t rva = get32(function_table + i * 4);
        if (rva >= from && rva - from < size)
            put32(function_table + i * 4, rva + delta);
    }
    return size;
}

/*
 * the table of the routines an indirect call may reach, which the linker left in .rdata, moves to GFIDS, where
 * windows has it. only the load configuration names it, by an address the fixups cover.
 */
static void move_guard_table(Finish *f)
{
    const Pe *in = &f->in;
    uint32_t config = get32(pe_directory(in, DIR_CONFIG));
    int index = layout_section(f->layout, "GFIDS");
    if (!config || index < 0)
        return;
    const Section *to = &f->layout->sections[index];
    uint64_t base = get64(in->data + in->optional + 24);
    uint8_t *fields = f->image + config;
    uint64_t table = get64(fields + 128), count = get64(fields + 136);
    uint64_t size = count * (4 + (get32(fields + 144) >> 28));
    if (!table || !count)
        return;
    if (size > to->size)
        die("the guard table takes 0x%llX bytes and windows has 0x%X for it", (unsigned long long)size, to->size);
    memcpy(f->image + to->rva, f->image + (table - base), size);
    memset(f->image + (table - base), 0, size);
    put32(fields + 128, (uint32_t)(base + to->rva));
    put32(fields + 132, (uint32_t)((base + to->rva) >> 32));
}

static int compare_functions(const void *a, const void *b)
{
    uint32_t x = get32(a), y = get32(b);
    return x < y ? -1 : x > y;
}

/* the function table: the entries from the start of the section, in the order of their addresses. */
static uint32_t settle_function_table(Finish *f, uint32_t have)
{
    int index = layout_section(f->layout, ".pdata");
    if (index < 0)
        return 0;
    unsigned entry = f->layout->machine == MACHINE_AMD64 ? 12 : 8;
    uint8_t *table = f->image + f->layout->sections[index].rva;
    uint32_t count = 0;
    for (uint32_t at = 0; at + entry <= have; at += entry) {
        if (!get32(table + at))
            continue;
        memmove(table + count * entry, table + at, entry);
        count++;
    }
    memset(table + count * entry, 0, have - count * entry);
    qsort(table, count, entry, compare_functions);
    for (uint32_t i = 0; i < count; i++)
        if (!section_at(f->layout, get32(table + i * entry)) ||
            !(section_at(f->layout, get32(table + i * entry))->flags & SCN_CODE))
            die("the function table names 0x%X, which is not code", get32(table + i * entry));
    return count * entry;
}

static bool check_exports(const Finish *f)
{
    const Layout *layout = f->layout;
    const uint8_t *directory = f->image + layout->export_rva;
    uint32_t names = get32(directory + 24);
    const uint8_t *function_table = f->image + get32(directory + 28), *name_table = f->image + get32(directory + 32);
    const uint8_t *ordinals = f->image + get32(directory + 36);
    bool good = true;
    for (uint32_t i = 0; i < names; i++) {
        const char *name = (const char *)f->image + get32(name_table + i * 4);
        const Export *e = layout_export(layout, name);
        const Section *in = section_at(layout, get32(function_table + get16(ordinals + i * 2) * 4));
        if (!e || in == &layout->sections[e->section])
            continue;
        fprintf(stderr, "kimage: %s is in %s and windows has it in %s\n", name, in ? in->name : "no section",
                layout->sections[e->section].name);
        good = false;
    }
    return good;
}

static uint32_t checksum(const uint8_t *data, size_t size, size_t field)
{
    uint64_t sum = 0;
    for (size_t i = 0; i + 1 < size; i += 2) {
        if (i == field || i == field + 2)
            continue;
        sum += get16(data + i);
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    if (size & 1)
        sum += data[size - 1];
    sum = (sum & 0xFFFF) + (sum >> 16);
    sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint32_t)(sum + size);
}

/*
 * writes the image: the headers of the linked file, the sections of the layout under their names, with the bytes
 * the file needs for each, and, when asked, the debug sections and the symbols behind them.
 */
static void write_image(const Finish *f, const char *path, bool debug)
{
    const Layout *layout = f->layout;
    const Pe *in = &f->in;
    uint32_t file_align = get32(in->data + in->optional + 36), headers = get32(in->data + in->optional + 60);
    unsigned extra = debug ? in->count - (unsigned)layout->count : 0;
    uint32_t symbols = debug ? get32(in->data + in->pe + 12) : 0, symbol_count = debug ? get32(in->data + in->pe + 16) : 0;
    size_t tail = symbols ? (size_t)symbol_count * 18 + get32(in->data + symbols + (size_t)symbol_count * 18) : 0;

    uint32_t raw[96], pointer[96], at = headers;
    for (int i = 0; i < layout->count; i++) {
        const Section *s = &layout->sections[i];
        uint32_t used = s->flags & SCN_UNINITIALIZED ? 0 : s->size;
        while (used && !f->image[s->rva + used - 1])
            used--;
        raw[i] = align_up(used, file_align);
        pointer[i] = raw[i] ? at : 0;
        at += raw[i];
    }
    size_t size = at;
    for (unsigned i = 0; i < extra; i++)
        size += align_up(get32(pe_section(in, (unsigned)layout->count + i) + 16), file_align);
    size_t symbols_at = size;
    size += tail;

    uint8_t *out = allocate(size);
    memcpy(out, in->data, headers);
    memset(out + in->table, 0, headers - in->table);
    uint32_t code = 0, initialized = 0, uninitialized = 0;
    for (int i = 0; i < layout->count; i++) {
        const Section *s = &layout->sections[i];
        uint8_t *header = out + in->table + i * 40;
        memcpy(header, s->name, strlen(s->name));
        put32(header + 8, s->size);
        put32(header + 12, s->rva);
        put32(header + 16, raw[i]);
        put32(header + 20, pointer[i]);
        put32(header + 36, s->flags);
        memcpy(out + pointer[i], f->image + s->rva, raw[i] < s->size ? raw[i] : s->size);
        /* as the linker of windows counts: code and bss by what they take in memory, data by its bytes. */
        if (s->flags & SCN_CODE)
            code += align_up(s->size, file_align);
        else if (s->flags & SCN_UNINITIALIZED)
            uninitialized += align_up(s->size, file_align);
        else if (s->flags & SCN_INITIALIZED)
            initialized += raw[i];
    }
    uint32_t image_size = f->image_size;
    for (unsigned i = 0; i < extra; i++) {
        const uint8_t *from = pe_section(in, (unsigned)layout->count + i);
        uint8_t *header = out + in->table + ((unsigned)layout->count + i) * 40;
        uint32_t bytes = get32(from + 16);
        memcpy(header, from, 40);
        put32(header + 12, image_size);
        put32(header + 20, bytes ? at : 0);
        memcpy(out + at, in->data + get32(from + 20), bytes);
        at += align_up(bytes, file_align);
        image_size += align_up(get32(from + 8) ? get32(from + 8) : bytes, PAGE);
    }
    if (tail)
        memcpy(out + symbols_at, in->data + symbols, tail);

    put16(out + in->pe + 6, (unsigned)layout->count + extra);
    put32(out + in->pe + 12, tail ? (uint32_t)symbols_at : 0);
    put32(out + in->pe + 16, tail ? symbol_count : 0);
    uint8_t *optional = out + in->optional;
    optional[2] = (uint8_t)layout->linker_major;
    optional[3] = (uint8_t)layout->linker_minor;
    put32(optional + 4, code);
    put32(optional + 8, initialized);
    put32(optional + 12, uninitialized);
    put32(optional + 20, layout->basecode);
    put32(optional + 56, image_size);
    put16(optional + 70, layout->characteristics);
    if (layout->timestamp)
        put32(out + in->pe + 8, layout->timestamp);
    put32(optional + 64, 0);
    put32(optional + 64, layout->checksum ? layout->checksum : checksum(out, size, in->optional + 64));
    write_file(path, out, size);
    free(out);
}

static int command_finish(int argc, char **argv)
{
    if (argc != 4)
        return 2;
    Layout layout = {0};
    read_layout(argv[0], &layout);
    Finish f = {&layout, open_pe(read_file(argv[1]), argv[1]), nullptr, 0};
    const Pe *in = &f.in;
    if (get16(in->data + in->pe + 4) != layout.machine)
        die("%s is not for the machine of the layout", argv[1]);
    if (in->count < (unsigned)layout.count)
        die("%s has %u sections and windows has %d", argv[1], in->count, layout.count);

    const Section *last = &layout.sections[layout.count - 1];
    f.image_size = align_up(last->rva + last->size, PAGE);
    f.image = allocate(f.image_size);
    uint32_t function_table = 0;
    for (unsigned i = 0; i < in->count; i++) {
        const uint8_t *s = pe_section(in, i);
        char name[64], expected[9];
        pe_section_name(in, i, name);
        if (i >= (unsigned)layout.count) {
            if (strncmp(name, ".debug", 6))
                die("no section of windows takes %s", name);
            continue;
        }
        const Section *want = &layout.sections[i];
        link_name(&layout, (int)i, expected);
        uint32_t size = get32(s + 8), rva = get32(s + 12), bytes = get32(s + 16);
        if (strcmp(name, expected))
            die("the linker put %s where %s goes: no section of windows takes it, or the linker orders another way",
                name, want->name);
        /* nothing points into the fixups but their directory, so they go where windows has them. */
        bool fixups = !strcmp(want->name, ".reloc");
        if ((rva != want->rva && !fixups) || size > want->size)
            die("%s is at 0x%X with 0x%X bytes, windows has it at 0x%X with 0x%X", want->name, rva, size, want->rva,
                want->size);
        if (bytes > size)
            bytes = size;
        if ((size_t)get32(s + 20) + bytes > in->size)
            die("%s is cut short", argv[1]);
        memcpy(f.image + want->rva, in->data + get32(s + 20), bytes);
        if (fixups && get32(pe_directory(in, DIR_RELOC)) == rva)
            put32(pe_directory(in, DIR_RELOC), want->rva);
        if (!strcmp(want->name, ".pdata"))
            function_table = bytes;
    }

    uint32_t exports = move_exports(&f);
    move_guard_table(&f);
    uint32_t functions = settle_function_table(&f, function_table);
    if (layout.import_size &&
        !section_at(&layout, get32(f.image + layout.import_rva + 12)))
        die("the import section is empty");

    /* the directories that moved, and the file offsets the debug directory keeps, which the new file changes. */
    uint32_t file_align = get32(in->data + in->optional + 36), at = get32(in->data + in->optional + 60);
    uint32_t debug = get32(pe_directory(in, DIR_DEBUG)), debug_size = get32(pe_directory(in, DIR_DEBUG) + 4);
    for (int i = 0; i < layout.count; i++) {
        const Section *s = &layout.sections[i];
        uint32_t used = s->flags & SCN_UNINITIALIZED ? 0 : s->size;
        while (used && !f.image[s->rva + used - 1])
            used--;
        for (uint32_t entry = 0; entry + 28 <= debug_size; entry += 28) {
            uint8_t *d = f.image + debug + entry;
            if (get32(d + 20) >= s->rva && get32(d + 20) - s->rva < s->size)
                put32(d + 24, at + get32(d + 20) - s->rva);
        }
        at += align_up(used, file_align);
    }
    put32(pe_directory(in, DIR_EXPORT), layout.export_rva);
    put32(pe_directory(in, DIR_EXPORT) + 4, exports);
    put32(pe_directory(in, DIR_IMPORT), layout.import_rva);
    put32(pe_directory(in, DIR_IMPORT) + 4, layout.import_size);
    put32(pe_directory(in, DIR_IAT), layout.iat_rva);
    put32(pe_directory(in, DIR_IAT) + 4, layout.iat_size);
    put32(pe_directory(in, DIR_EXCEPTION), functions ? layout.sections[layout_section(&layout, ".pdata")].rva : 0);
    put32(pe_directory(in, DIR_EXCEPTION) + 4, functions);

    if (!check_exports(&f))
        return 1;
    write_image(&f, argv[2], true);
    write_image(&f, argv[3], false);
    return 0;
}

int main(int argc, char **argv)
{
    int status = 2;
    if (argc >= 2 && !strcmp(argv[1], "fill"))
        status = command_fill(argc - 2, argv + 2);
    else if (argc >= 2 && !strcmp(argv[1], "place"))
        status = command_place(argc - 2, argv + 2);
    else if (argc >= 2 && !strcmp(argv[1], "finish"))
        status = command_finish(argc - 2, argv + 2);
    if (status == 2)
        fprintf(stderr, "usage: kimage fill <layout> [-m <measured image>] -o <object> [-r <response file>]\n"
                        "       kimage place <layout> <def> <directory> <list of objects>\n"
                        "       kimage finish <layout> <linked image> <image with debug sections> <image>\n");
    return status;
}
