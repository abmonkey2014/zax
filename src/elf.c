#include "zax.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} Elf64_Ehdr;

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} Elf64_Phdr;

bool zax_write_elf64(const char *path, const ZaxCodeBuf *code, bool is_arm64) {
    const uint64_t base_vaddr = 0x400000ULL;
    const uint32_t hdr_size = sizeof(Elf64_Ehdr) + sizeof(Elf64_Phdr); /* 64 + 56 = 120 */
    const uint32_t start_off = 128; /* 16-byte aligned */
    const uint32_t stub_size = 16;  /* _start trampoline */
    const uint32_t code_off = start_off + stub_size;
    const uint64_t total_size = code_off + code->code_len;

    uint8_t *img = (uint8_t *)calloc(1, total_size);
    if (!img) return false;

    Elf64_Ehdr *eh = (Elf64_Ehdr *)img;
    eh->e_ident[0] = 0x7F; eh->e_ident[1] = 'E'; eh->e_ident[2] = 'L'; eh->e_ident[3] = 'F';
    eh->e_ident[4] = 2; /* ELFCLASS64 */
    eh->e_ident[5] = 1; /* ELFDATA2LSB */
    eh->e_ident[6] = 1; /* EV_CURRENT */
    eh->e_type = 2;     /* ET_EXEC */
    eh->e_machine = is_arm64 ? 183 /* EM_AARCH64 */ : 62 /* EM_X86_64 */;
    eh->e_version = 1;
    eh->e_entry = base_vaddr + start_off;
    eh->e_phoff = sizeof(Elf64_Ehdr);
    eh->e_ehsize = sizeof(Elf64_Ehdr);
    eh->e_phentsize = sizeof(Elf64_Phdr);
    eh->e_phnum = 1;
    (void)hdr_size;

    Elf64_Phdr *ph = (Elf64_Phdr *)(img + sizeof(Elf64_Ehdr));
    ph->p_type = 1; /* PT_LOAD */
    ph->p_flags = 5; /* PF_R | PF_X */
    ph->p_offset = 0;
    ph->p_vaddr = base_vaddr;
    ph->p_paddr = base_vaddr;
    ph->p_filesz = total_size;
    ph->p_memsz = total_size;
    ph->p_align = 0x1000;

    uint8_t *stub = img + start_off;
    if (is_arm64) {
        /* BL main; MOV X8, #93 (SYS_exit); SVC #0 */
        int32_t insn_diff = (int32_t)(stub_size + code->entry_offset) / 4;
        uint32_t bl = 0x94000000u | ((uint32_t)insn_diff & 0x03FFFFFFu);
        uint32_t mov_x8 = 0xD2800BA8u; /* MOVZ X8, #93 */
        uint32_t svc = 0xD4000001u;    /* SVC #0 */
        memcpy(stub + 0, &bl, 4);
        memcpy(stub + 4, &mov_x8, 4);
        memcpy(stub + 8, &svc, 4);
    } else {
        /* CALL main; MOV EDI, EAX; MOV EAX, 60 (SYS_exit); SYSCALL */
        int32_t rel = (int32_t)(stub_size + code->entry_offset) - 5;
        stub[0] = 0xE8;
        memcpy(stub + 1, &rel, 4);
        stub[5] = 0x89; stub[6] = 0xC7; /* mov edi, eax */
        stub[7] = 0xB8; stub[8] = 60; stub[9] = 0; stub[10] = 0; stub[11] = 0; /* mov eax, 60 */
        stub[12] = 0x0F; stub[13] = 0x05; /* syscall */
    }

    memcpy(img + code_off, code->code, code->code_len);

    FILE *fp = fopen(path, "wb");
    if (!fp) { free(img); return false; }
    size_t w = fwrite(img, 1, total_size, fp);
    fclose(fp);
    free(img);
    if (w != total_size) return false;
    chmod(path, 0755);
    return true;
}
