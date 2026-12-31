#include "zax.h"
#include <mach-o/loader.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static uint64_t align_up(uint64_t v, uint64_t a) {
    return (v + a - 1) & ~(a - 1);
}

static bool write_macho_arch(const char *path, const ZaxCodeBuf *code,
                             cpu_type_t cputype, cpu_subtype_t cpusubtype, uint64_t page_sz) {
    const char *dyld_path = "/usr/lib/dyld";
    const char *libsys_path = "/usr/lib/libSystem.B.dylib";

    uint32_t dylinker_cmdsize = (uint32_t)align_up(sizeof(struct dylinker_command) + strlen(dyld_path) + 1, 8);
    uint32_t dylib_cmdsize = (uint32_t)align_up(sizeof(struct dylib_command) + strlen(libsys_path) + 1, 8);

    uint32_t text_seg_cmdsize = sizeof(struct segment_command_64) + sizeof(struct section_64);
    uint32_t ncmds = 10;
    uint32_t sizeofcmds =
        sizeof(struct segment_command_64) + /* __PAGEZERO */
        text_seg_cmdsize +                  /* __TEXT + __text */
        sizeof(struct segment_command_64) + /* __LINKEDIT */
        sizeof(struct symtab_command) +
        sizeof(struct dysymtab_command) +
        dylinker_cmdsize +
        sizeof(struct uuid_command) +
        sizeof(struct build_version_command) +
        sizeof(struct entry_point_command) +
        dylib_cmdsize;

    uint32_t header_and_cmds = sizeof(struct mach_header_64) + sizeofcmds;
    /* Leave 64 bytes of header padding so codesign can append LC_CODE_SIGNATURE */
    uint32_t text_offset = (uint32_t)align_up(header_and_cmds + 64, 16);
    uint64_t text_end = text_offset + code->code_len;
    uint64_t text_seg_size = align_up(text_end, page_sz);
    uint64_t linkedit_off = text_seg_size;
    uint64_t linkedit_size = 16;
    uint64_t total_file_size = linkedit_off + linkedit_size;

    uint8_t *img = (uint8_t *)calloc(1, total_file_size);
    if (!img) return false;

    /* Mach-O 64 Header */
    struct mach_header_64 *mh = (struct mach_header_64 *)img;
    mh->magic = MH_MAGIC_64;
    mh->cputype = cputype;
    mh->cpusubtype = cpusubtype;
    mh->filetype = MH_EXECUTE;
    mh->ncmds = ncmds;
    mh->sizeofcmds = sizeofcmds;
    mh->flags = MH_NOUNDEFS | MH_DYLDLINK | MH_TWOLEVEL | MH_PIE;

    uint8_t *cur = img + sizeof(struct mach_header_64);

    /* 1. __PAGEZERO */
    struct segment_command_64 *pz = (struct segment_command_64 *)cur;
    pz->cmd = LC_SEGMENT_64;
    pz->cmdsize = sizeof(struct segment_command_64);
    strncpy(pz->segname, "__PAGEZERO", 16);
    pz->vmaddr = 0;
    pz->vmsize = 0x100000000ULL;
    cur += pz->cmdsize;

    /* 2. __TEXT */
    struct segment_command_64 *tx = (struct segment_command_64 *)cur;
    tx->cmd = LC_SEGMENT_64;
    tx->cmdsize = text_seg_cmdsize;
    strncpy(tx->segname, "__TEXT", 16);
    tx->vmaddr = 0x100000000ULL;
    tx->vmsize = text_seg_size;
    tx->fileoff = 0;
    tx->filesize = text_seg_size;
    tx->maxprot = VM_PROT_READ | VM_PROT_EXECUTE;
    tx->initprot = VM_PROT_READ | VM_PROT_EXECUTE;
    tx->nsects = 1;

    struct section_64 *sec = (struct section_64 *)(cur + sizeof(struct segment_command_64));
    strncpy(sec->sectname, "__text", 16);
    strncpy(sec->segname, "__TEXT", 16);
    sec->addr = 0x100000000ULL + text_offset;
    sec->size = code->code_len;
    sec->offset = text_offset;
    sec->align = 2; /* 2^2 = 4 bytes */
    sec->flags = S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS;
    cur += tx->cmdsize;

    /* 3. __LINKEDIT */
    struct segment_command_64 *le = (struct segment_command_64 *)cur;
    le->cmd = LC_SEGMENT_64;
    le->cmdsize = sizeof(struct segment_command_64);
    strncpy(le->segname, "__LINKEDIT", 16);
    le->vmaddr = 0x100000000ULL + text_seg_size;
    le->vmsize = page_sz;
    le->fileoff = linkedit_off;
    le->filesize = linkedit_size;
    le->maxprot = VM_PROT_READ;
    le->initprot = VM_PROT_READ;
    cur += le->cmdsize;

    /* 4. LC_SYMTAB */
    struct symtab_command *sym = (struct symtab_command *)cur;
    sym->cmd = LC_SYMTAB;
    sym->cmdsize = sizeof(struct symtab_command);
    sym->symoff = (uint32_t)linkedit_off;
    sym->nsyms = 0;
    sym->stroff = (uint32_t)linkedit_off;
    sym->strsize = 4;
    cur += sym->cmdsize;

    /* 5. LC_DYSYMTAB */
    struct dysymtab_command *dsym = (struct dysymtab_command *)cur;
    dsym->cmd = LC_DYSYMTAB;
    dsym->cmdsize = sizeof(struct dysymtab_command);
    cur += dsym->cmdsize;

    /* 6. LC_LOAD_DYLINKER */
    struct dylinker_command *dl = (struct dylinker_command *)cur;
    dl->cmd = LC_LOAD_DYLINKER;
    dl->cmdsize = dylinker_cmdsize;
    dl->name.offset = sizeof(struct dylinker_command);
    memcpy(cur + dl->name.offset, dyld_path, strlen(dyld_path) + 1);
    cur += dl->cmdsize;

    /* 7. LC_UUID */
    struct uuid_command *uu = (struct uuid_command *)cur;
    uu->cmd = LC_UUID;
    uu->cmdsize = sizeof(struct uuid_command);
    uint8_t fixed_uuid[16] = { 0x5A, 0x41, 0x58, 0x31, 0x41, 0x49, 0x4C, 0x47,
                               0x80, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01 };
    memcpy(uu->uuid, fixed_uuid, 16);
    cur += uu->cmdsize;

    /* 8. LC_BUILD_VERSION */
    struct build_version_command *bv = (struct build_version_command *)cur;
    bv->cmd = LC_BUILD_VERSION;
    bv->cmdsize = sizeof(struct build_version_command);
    bv->platform = PLATFORM_MACOS;
    bv->minos = (14 << 16);
    bv->sdk = (14 << 16);
    bv->ntools = 0;
    cur += bv->cmdsize;

    /* 9. LC_MAIN */
    struct entry_point_command *ep = (struct entry_point_command *)cur;
    ep->cmd = LC_MAIN;
    ep->cmdsize = sizeof(struct entry_point_command);
    ep->entryoff = text_offset + code->entry_offset;
    ep->stacksize = 0;
    cur += ep->cmdsize;

    /* 10. LC_LOAD_DYLIB */
    struct dylib_command *dy = (struct dylib_command *)cur;
    dy->cmd = LC_LOAD_DYLIB;
    dy->cmdsize = dylib_cmdsize;
    dy->dylib.name.offset = sizeof(struct dylib_command);
    dy->dylib.timestamp = 2;
    dy->dylib.current_version = (1356 << 16);
    dy->dylib.compatibility_version = (1 << 16);
    memcpy(cur + dy->dylib.name.offset, libsys_path, strlen(libsys_path) + 1);
    cur += dy->cmdsize;

    /* Copy machine code into __text */
    memcpy(img + text_offset, code->code, code->code_len);

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        free(img);
        return false;
    }
    size_t written = fwrite(img, 1, total_file_size, fp);
    fclose(fp);
    free(img);
    if (written != total_file_size) return false;
    chmod(path, 0755);
    return true;
}

bool zax_write_macho_arm64(const char *path, const ZaxCodeBuf *code) {
    return write_macho_arch(path, code, CPU_TYPE_ARM64, CPU_SUBTYPE_ARM64_ALL, 0x4000);
}

bool zax_write_macho_x86_64(const char *path, const ZaxCodeBuf *code) {
    return write_macho_arch(path, code, CPU_TYPE_X86_64, CPU_SUBTYPE_X86_64_ALL, 0x1000);
}
