#include "zax.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* =========================================================================
 * x86_64 Direct Machine Code Emitter (macOS & Linux SysV ABI)
 * ========================================================================= */
typedef struct {
    uint32_t offset; /* offset of 32-bit rel32 field */
    int target_id;   /* >=0 label id, <0 func index (-idx-1) */
} X64Patch;

typedef struct {
    const char *name;
    uint32_t len;
    int32_t rbp_offset;
} X64Local;

typedef struct {
    ZaxArena *arena;
    const ZaxProgram *prog;
    ZaxCodeBuf *buf;
    bool is_macos;

    uint32_t *func_offsets;
    uint32_t helper_trap;
    uint32_t helper_alloc;
    uint32_t helper_alloc_b;
    uint32_t helper_print_s;
    uint32_t helper_print_i;
    uint32_t helper_read_c;
    uint32_t helper_read_i;

    uint32_t *labels;
    uint32_t label_count;
    uint32_t label_cap;

    X64Patch *patches;
    uint32_t patch_count;
    uint32_t patch_cap;

    X64Local locals[256];
    uint32_t local_count;
    int32_t next_rbp_off;
    uint32_t ret_label;

    uint32_t loop_break[32];
    uint32_t loop_cont[32];
    uint32_t loop_depth;
} X64CG;

static void e8(X64CG *cg, uint8_t b) {
    ZaxCodeBuf *buf = cg->buf;
    if (buf->code_len + 1 > buf->code_cap) {
        size_t ncap = buf->code_cap ? buf->code_cap * 2 : 16384;
        buf->code = (uint8_t *)realloc(buf->code, ncap);
        buf->code_cap = ncap;
    }
    buf->code[buf->code_len++] = b;
}

static void e32(X64CG *cg, uint32_t v) {
    ZaxCodeBuf *buf = cg->buf;
    if (buf->code_len + 4 > buf->code_cap) {
        size_t ncap = buf->code_cap ? buf->code_cap * 2 : 16384;
        buf->code = (uint8_t *)realloc(buf->code, ncap);
        buf->code_cap = ncap;
    }
    memcpy(buf->code + buf->code_len, &v, 4);
    buf->code_len += 4;
}

static void e64(X64CG *cg, uint64_t v) {
    e32(cg, (uint32_t)(v & 0xFFFFFFFFu));
    e32(cg, (uint32_t)(v >> 32));
}

static void ebytes(X64CG *cg, const void *d, size_t n) {
    for (size_t i = 0; i < n; i++) e8(cg, ((const uint8_t *)d)[i]);
}

static uint32_t new_lbl(X64CG *cg) {
    if (cg->label_count >= cg->label_cap) {
        uint32_t ncap = cg->label_cap ? cg->label_cap * 2 : 512;
        cg->labels = (uint32_t *)realloc(cg->labels, ncap * sizeof(uint32_t));
        cg->label_cap = ncap;
    }
    uint32_t id = cg->label_count++;
    cg->labels[id] = 0xFFFFFFFFu;
    return id;
}

static void bind_lbl(X64CG *cg, uint32_t id) {
    cg->labels[id] = (uint32_t)cg->buf->code_len;
}

static void add_patch(X64CG *cg, uint32_t rel32_off, int target_id) {
    if (cg->patch_count >= cg->patch_cap) {
        uint32_t ncap = cg->patch_cap ? cg->patch_cap * 2 : 512;
        cg->patches = (X64Patch *)realloc(cg->patches, ncap * sizeof(X64Patch));
        cg->patch_cap = ncap;
    }
    cg->patches[cg->patch_count++] = (X64Patch){ rel32_off, target_id };
}

/* Helpers for common x86_64 encodings */
static void emit_mov_rax_imm64(X64CG *cg, uint64_t v) {
    if ((int64_t)v >= -2147483648LL && (int64_t)v <= 2147483647LL) {
        if (v == 0) {
            e8(cg, 0x31); e8(cg, 0xC0); /* xor eax, eax */
        } else {
            e8(cg, 0x48); e8(cg, 0xC7); e8(cg, 0xC0); e32(cg, (uint32_t)(int32_t)v);
        }
    } else {
        e8(cg, 0x48); e8(cg, 0xB8); e64(cg, v); /* movabs rax, imm64 */
    }
}

static void emit_jmp(X64CG *cg, uint32_t lbl) {
    e8(cg, 0xE9);
    add_patch(cg, (uint32_t)cg->buf->code_len, (int)lbl);
    e32(cg, 0);
}

static void emit_jcc(X64CG *cg, uint8_t cc, uint32_t lbl) {
    /* 0x0F 0x80+cc rel32 */
    e8(cg, 0x0F); e8(cg, (uint8_t)(0x80 + cc));
    add_patch(cg, (uint32_t)cg->buf->code_len, (int)lbl);
    e32(cg, 0);
}
#define CC_E  0x4
#define CC_NE 0x5
#define CC_L  0xC
#define CC_GE 0xD
#define CC_LE 0xE
#define CC_G  0xF

static void emit_call_off(X64CG *cg, uint32_t target_off) {
    e8(cg, 0xE8);
    int32_t rel = (int32_t)target_off - (int32_t)(cg->buf->code_len + 4);
    e32(cg, (uint32_t)rel);
}

static void emit_call_func(X64CG *cg, int fidx) {
    e8(cg, 0xE8);
    add_patch(cg, (uint32_t)cg->buf->code_len, -(fidx + 1));
    e32(cg, 0);
}

static void emit_lea_rax_lbl(X64CG *cg, uint32_t lbl) {
    /* lea rax, [rip + rel32] -> 48 8D 05 rel32 */
    e8(cg, 0x48); e8(cg, 0x8D); e8(cg, 0x05);
    add_patch(cg, (uint32_t)cg->buf->code_len, (int)lbl);
    e32(cg, 0);
}

static void emit_load_rbp(X64CG *cg, int32_t off) {
    /* mov rax, [rbp + off] -> 48 8B 85 disp32 */
    e8(cg, 0x48); e8(cg, 0x8B); e8(cg, 0x85); e32(cg, (uint32_t)off);
}

static void emit_store_rbp(X64CG *cg, int32_t off) {
    /* mov [rbp + off], rax -> 48 89 85 disp32 */
    e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0x85); e32(cg, (uint32_t)off);
}

static uint32_t sys_num(X64CG *cg, uint32_t mac_no, uint32_t lin_no) {
    return cg->is_macos ? (0x2000000u | mac_no) : lin_no;
}

static void emit_syscall_num(X64CG *cg, uint32_t mac_no, uint32_t lin_no) {
    /* mov eax, imm32; syscall */
    e8(cg, 0xB8); e32(cg, sys_num(cg, mac_no, lin_no));
    e8(cg, 0x0F); e8(cg, 0x05);
}

/* =========================================================================
 * Runtime Helpers (x86_64)
 * ========================================================================= */
static void emit_helpers(X64CG *cg) {
    /* 1. __zax_trap(rdi = fault_code) */
    cg->helper_trap = (uint32_t)cg->buf->code_len;
    uint32_t l_no_trap = new_lbl(cg);
    /* test r12, r12; jz l_no_trap */
    e8(cg, 0x4D); e8(cg, 0x85); e8(cg, 0xE4);
    emit_jcc(cg, CC_E, l_no_trap);
    /* mov r13, rdi (E = fault_code) */
    e8(cg, 0x49); e8(cg, 0x89); e8(cg, 0xFD);
    /* mov rax, [r12 + 24] (heal_pc) */
    e8(cg, 0x49); e8(cg, 0x8B); e8(cg, 0x44); e8(cg, 0x24); e8(cg, 24);
    /* mov rbp, [r12 + 16] */
    e8(cg, 0x49); e8(cg, 0x8B); e8(cg, 0x6C); e8(cg, 0x24); e8(cg, 16);
    /* mov rsp, [r12 + 8] */
    e8(cg, 0x49); e8(cg, 0x8B); e8(cg, 0x64); e8(cg, 0x24); e8(cg, 8);
    /* mov r12, [r12 + 0] */
    e8(cg, 0x4D); e8(cg, 0x8B); e8(cg, 0x24); e8(cg, 0x24);
    /* jmp rax */
    e8(cg, 0xFF); e8(cg, 0xE0);
    bind_lbl(cg, l_no_trap);
    e8(cg, 0x31); e8(cg, 0xC0);
    e8(cg, 0xC3);

    /* 2. __zax_alloc(rdi = count) -> rax = ptr */
    cg->helper_alloc = (uint32_t)cg->buf->code_len;
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xFF); e8(cg, 0); /* cmp rdi, 0 */
    uint32_t l_cnt_ok = new_lbl(cg);
    emit_jcc(cg, CC_G, l_cnt_ok);
    e8(cg, 0xBF); e32(cg, 1); /* mov edi, 1 */
    bind_lbl(cg, l_cnt_ok);
    /* push rdi (save count) */
    e8(cg, 0x57);
    /* rsi = (rdi + 1) * 8 */
    e8(cg, 0x48); e8(cg, 0x8D); e8(cg, 0x77); e8(cg, 1); /* lea rsi, [rdi+1] */
    e8(cg, 0x48); e8(cg, 0xC1); e8(cg, 0xE6); e8(cg, 3); /* shl rsi, 3 */
    /* rdi=0, rdx=3, r10=flags (0x1002 macOS / 0x22 Linux), r8=-1, r9=0 */
    e8(cg, 0x31); e8(cg, 0xFF); /* xor edi, edi */
    e8(cg, 0xBA); e32(cg, 3);   /* mov edx, 3 */
    e8(cg, 0x41); e8(cg, 0xBA); e32(cg, cg->is_macos ? 0x1002u : 0x22u); /* mov r10d, flags */
    e8(cg, 0x49); e8(cg, 0xC7); e8(cg, 0xC0); e32(cg, 0xFFFFFFFFu); /* mov r8, -1 */
    e8(cg, 0x45); e8(cg, 0x31); e8(cg, 0xC9); /* xor r9d, r9d */
    emit_syscall_num(cg, 197, 9);
    e8(cg, 0x5F); /* pop rdi */
    /* test rax, rax; js err */
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF8); e8(cg, 0x00);
    /* check if rax == -1 (or negative in Linux) */
    uint32_t l_mm_ok = new_lbl(cg);
    e8(cg, 0x48); e8(cg, 0x3D); e32(cg, 0xFFFFF000u); /* cmp rax, -4096 */
    /* jae err -> simpler: jb ok */
    e8(cg, 0x0F); e8(cg, 0x82);
    add_patch(cg, (uint32_t)cg->buf->code_len, (int)l_mm_ok);
    e32(cg, 0);
    e8(cg, 0x31); e8(cg, 0xC0);
    e8(cg, 0xC3);
    bind_lbl(cg, l_mm_ok);
    /* mov [rax], rdi; add rax, 8; ret */
    e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0x38);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xC0); e8(cg, 8);
    e8(cg, 0xC3);

    /* 3. __zax_alloc_b(rdi = nbytes) */
    cg->helper_alloc_b = (uint32_t)cg->buf->code_len;
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xFF); e8(cg, 0);
    uint32_t l_bc_ok = new_lbl(cg);
    emit_jcc(cg, CC_G, l_bc_ok);
    e8(cg, 0xBF); e32(cg, 1);
    bind_lbl(cg, l_bc_ok);
    e8(cg, 0x57);
    e8(cg, 0x48); e8(cg, 0x8D); e8(cg, 0x77); e8(cg, 15);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xE6); e8(cg, 0xF8); /* and rsi, -8 */
    e8(cg, 0x31); e8(cg, 0xFF);
    e8(cg, 0xBA); e32(cg, 3);
    e8(cg, 0x41); e8(cg, 0xBA); e32(cg, cg->is_macos ? 0x1002u : 0x22u);
    e8(cg, 0x49); e8(cg, 0xC7); e8(cg, 0xC0); e32(cg, 0xFFFFFFFFu);
    e8(cg, 0x45); e8(cg, 0x31); e8(cg, 0xC9);
    emit_syscall_num(cg, 197, 9);
    e8(cg, 0x5F);
    uint32_t l_bmm_ok = new_lbl(cg);
    e8(cg, 0x48); e8(cg, 0x3D); e32(cg, 0xFFFFF000u);
    e8(cg, 0x0F); e8(cg, 0x82);
    add_patch(cg, (uint32_t)cg->buf->code_len, (int)l_bmm_ok);
    e32(cg, 0);
    e8(cg, 0x31); e8(cg, 0xC0);
    e8(cg, 0xC3);
    bind_lbl(cg, l_bmm_ok);
    e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0x38);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xC0); e8(cg, 8);
    e8(cg, 0xC3);

    /* 4. __zax_print_s(rdi = ptr, rsi = len) */
    cg->helper_print_s = (uint32_t)cg->buf->code_len;
    /* rdx = rsi, rsi = rdi, rdi = 1 */
    e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xF2); /* mov rdx, rsi */
    e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xFE); /* mov rsi, rdi */
    e8(cg, 0xBF); e32(cg, 1);                 /* mov edi, 1 */
    emit_syscall_num(cg, 4, 1);
    e8(cg, 0xC3);

    /* 5. __zax_print_i(rdi = val) */
    cg->helper_print_i = (uint32_t)cg->buf->code_len;
    /* sub rsp, 32 */
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xEC); e8(cg, 32);
    /* lea r8, [rsp + 31]; mov byte [r8], '\n' */
    e8(cg, 0x4C); e8(cg, 0x8D); e8(cg, 0x44); e8(cg, 0x24); e8(cg, 31);
    e8(cg, 0x41); e8(cg, 0xC6); e8(cg, 0x00); e8(cg, '\n');
    /* r9 = 0 (neg); mov rax, rdi; test rax, rax; jge pos */
    e8(cg, 0x45); e8(cg, 0x31); e8(cg, 0xC9);
    e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xF8);
    e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
    uint32_t l_pos = new_lbl(cg);
    emit_jcc(cg, CC_GE, l_pos);
    e8(cg, 0x41); e8(cg, 0xB9); e32(cg, 1); /* mov r9d, 1 */
    e8(cg, 0x48); e8(cg, 0xF7); e8(cg, 0xD8); /* neg rax */
    bind_lbl(cg, l_pos);
    /* rcx = 10 */
    e8(cg, 0xB9); e32(cg, 10);
    uint32_t l_lp = new_lbl(cg);
    bind_lbl(cg, l_lp);
    e8(cg, 0x49); e8(cg, 0xFF); e8(cg, 0xC8); /* dec r8 */
    e8(cg, 0x48); e8(cg, 0x99); /* cqo */
    e8(cg, 0x48); e8(cg, 0xF7); e8(cg, 0xF9); /* idiv rcx (rax=q, rdx=rem) */
    e8(cg, 0x80); e8(cg, 0xC2); e8(cg, '0');  /* add dl, '0' */
    e8(cg, 0x41); e8(cg, 0x88); e8(cg, 0x10); /* mov [r8], dl */
    e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0); /* test rax, rax */
    emit_jcc(cg, CC_NE, l_lp);

    e8(cg, 0x4D); e8(cg, 0x85); e8(cg, 0xC9); /* test r9, r9 */
    uint32_t l_nomin = new_lbl(cg);
    emit_jcc(cg, CC_E, l_nomin);
    e8(cg, 0x49); e8(cg, 0xFF); e8(cg, 0xC8); /* dec r8 */
    e8(cg, 0x41); e8(cg, 0xC6); e8(cg, 0x00); e8(cg, '-');
    bind_lbl(cg, l_nomin);

    /* rdx = rsp + 32 - r8; rsi = r8; rdi = 1; syscall */
    e8(cg, 0x48); e8(cg, 0x8D); e8(cg, 0x54); e8(cg, 0x24); e8(cg, 32);
    e8(cg, 0x4C); e8(cg, 0x29); e8(cg, 0xC2); /* sub rdx, r8 */
    e8(cg, 0x4C); e8(cg, 0x89); e8(cg, 0xC6); /* mov rsi, r8 */
    e8(cg, 0xBF); e32(cg, 1);
    emit_syscall_num(cg, 4, 1);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xC4); e8(cg, 32);
    e8(cg, 0xC3);

    /* 6. __zax_read_c() */
    cg->helper_read_c = (uint32_t)cg->buf->code_len;
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xEC); e8(cg, 16);
    e8(cg, 0x31); e8(cg, 0xFF); /* edi = 0 */
    e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xE6); /* mov rsi, rsp */
    e8(cg, 0xBA); e32(cg, 1);
    emit_syscall_num(cg, 3, 0);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF8); e8(cg, 1);
    uint32_t l_rc_ok = new_lbl(cg);
    emit_jcc(cg, CC_E, l_rc_ok);
    emit_mov_rax_imm64(cg, (uint64_t)-1);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xC4); e8(cg, 16);
    e8(cg, 0xC3);
    bind_lbl(cg, l_rc_ok);
    e8(cg, 0x0F); e8(cg, 0xB6); e8(cg, 0x04); e8(cg, 0x24); /* movzx eax, byte [rsp] */
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xC4); e8(cg, 16);
    e8(cg, 0xC3);

    /* 7. __zax_read_i() */
    cg->helper_read_i = (uint32_t)cg->buf->code_len;
    e8(cg, 0x53); /* push rbx */
    e8(cg, 0x41); e8(cg, 0x57); /* push r15 */
    e8(cg, 0x31); e8(cg, 0xDB); /* ebx = 0 (acc) */
    e8(cg, 0x45); e8(cg, 0x31); e8(cg, 0xFF); /* r15d = 0 (neg) */
    uint32_t l_ri_ws = new_lbl(cg);
    bind_lbl(cg, l_ri_ws);
    emit_call_off(cg, cg->helper_read_c);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF8); e8(cg, 0);
    uint32_t l_ri_done = new_lbl(cg);
    emit_jcc(cg, CC_L, l_ri_done);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF8); e8(cg, ' ');
    emit_jcc(cg, CC_LE, l_ri_ws);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF8); e8(cg, '-');
    uint32_t l_ri_chk = new_lbl(cg);
    emit_jcc(cg, CC_NE, l_ri_chk);
    e8(cg, 0x41); e8(cg, 0xBF); e32(cg, 1);
    uint32_t l_ri_nxt = new_lbl(cg);
    bind_lbl(cg, l_ri_nxt);
    emit_call_off(cg, cg->helper_read_c);
    bind_lbl(cg, l_ri_chk);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF8); e8(cg, '0');
    emit_jcc(cg, CC_L, l_ri_done);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF8); e8(cg, '9');
    emit_jcc(cg, CC_G, l_ri_done);
    e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xE8); e8(cg, '0');
    e8(cg, 0x48); e8(cg, 0x6B); e8(cg, 0xDB); e8(cg, 10); /* imul rbx, rbx, 10 */
    e8(cg, 0x48); e8(cg, 0x01); e8(cg, 0xC3); /* add rbx, rax */
    emit_jmp(cg, l_ri_nxt);
    bind_lbl(cg, l_ri_done);
    e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xD8); /* mov rax, rbx */
    e8(cg, 0x4D); e8(cg, 0x85); e8(cg, 0xFF);
    uint32_t l_ri_ret = new_lbl(cg);
    emit_jcc(cg, CC_E, l_ri_ret);
    e8(cg, 0x48); e8(cg, 0xF7); e8(cg, 0xD8);
    bind_lbl(cg, l_ri_ret);
    e8(cg, 0x41); e8(cg, 0x5F);
    e8(cg, 0x5B);
    e8(cg, 0xC3);
}

/* =========================================================================
 * Variable & Global Helpers
 * ========================================================================= */
static int find_global_idx(const ZaxProgram *prog, const char *name, uint32_t len) {
    for (uint32_t i = 0; i < prog->global_count; i++) {
        if (prog->globals[i].len == len && memcmp(prog->globals[i].name, name, len) == 0)
            return (int)i;
    }
    return -1;
}

static int32_t find_loc(X64CG *cg, const char *name, uint32_t len) {
    for (uint32_t i = 0; i < cg->local_count; i++) {
        if (cg->locals[i].len == len && memcmp(cg->locals[i].name, name, len) == 0)
            return cg->locals[i].rbp_offset;
    }
    return 0;
}

static int32_t get_or_add_loc(X64CG *cg, const char *name, uint32_t len) {
    int32_t ex = find_loc(cg, name, len);
    if (ex != 0) return ex;
    if (cg->local_count < 256) {
        cg->next_rbp_off -= 8;
        cg->locals[cg->local_count].name = name;
        cg->locals[cg->local_count].len = len;
        cg->locals[cg->local_count].rbp_offset = cg->next_rbp_off;
        cg->local_count++;
        return cg->next_rbp_off;
    }
    return -8;
}

static void collect_locs(X64CG *cg, const ZaxStmtBlock *blk, uint32_t *h_cnt, uint32_t *hid_cnt) {
    for (uint32_t i = 0; i < blk->count; i++) {
        const ZaxStmt *s = blk->items[i];
        if (s->kind == STMT_LET || s->kind == STMT_SET) {
            if (find_global_idx(cg->prog, s->u.assign.name, s->u.assign.len) < 0)
                get_or_add_loc(cg, s->u.assign.name, s->u.assign.len);
        } else if (s->kind == STMT_IF) {
            collect_locs(cg, &s->u.if_s.then_blk, h_cnt, hid_cnt);
            collect_locs(cg, &s->u.if_s.else_blk, h_cnt, hid_cnt);
        } else if (s->kind == STMT_WHILE) {
            collect_locs(cg, &s->u.while_s.body, h_cnt, hid_cnt);
        } else if (s->kind == STMT_WATCHDOG || s->kind == STMT_REPEAT) {
            (*hid_cnt)++;
            collect_locs(cg, &s->u.while_s.body, h_cnt, hid_cnt);
        } else if (s->kind == STMT_SWITCH) {
            (*hid_cnt)++;
            for (uint32_t c = 0; c < s->u.switch_s.case_count; c++) {
                collect_locs(cg, &s->u.switch_s.case_blks[c], h_cnt, hid_cnt);
            }
            collect_locs(cg, &s->u.switch_s.def_blk, h_cnt, hid_cnt);
        } else if (s->kind == STMT_FOR) {
            get_or_add_loc(cg, s->u.for_s.var, s->u.for_s.var_len);
            (*hid_cnt)++;
            collect_locs(cg, &s->u.for_s.body, h_cnt, hid_cnt);
        } else if (s->kind == STMT_HEAL) {
            (*h_cnt)++;
            collect_locs(cg, &s->u.heal_s.try_blk, h_cnt, hid_cnt);
            collect_locs(cg, &s->u.heal_s.heal_blk, h_cnt, hid_cnt);
        } else if (s->kind == STMT_ASSERT) {
            collect_locs(cg, &s->u.assert_s.fallback, h_cnt, hid_cnt);
        }
    }
}

static int find_fn_idx(const ZaxProgram *prog, const char *name, uint32_t len) {
    for (uint32_t i = 0; i < prog->func_count; i++) {
        if (prog->funcs[i].name_len == len && memcmp(prog->funcs[i].name, name, len) == 0)
            return (int)i;
    }
    return -1;
}

static void emit_x64_gui_call(X64CG *cg, int slot, int nargs) {
    uint32_t lno = new_lbl(cg), ld = new_lbl(cg);
    /* test r15, r15; jz lno */
    e8(cg, 0x4D); e8(cg, 0x85); e8(cg, 0xFF);
    emit_jcc(cg, CC_E, lno);
    static const uint8_t pop_regs[6][2] = {
        {0x5F, 0}, {0x5E, 0}, {0x5A, 0}, {0x59, 0}, {0x41, 0x58}, {0x41, 0x59}
    };
    for (int i = nargs - 1; i >= 0; i--) {
        if (pop_regs[i][0] == 0x41) { e8(cg, 0x41); e8(cg, pop_regs[i][1]); }
        else e8(cg, pop_regs[i][0]);
    }
    /* mov rax, [r15 + slot*8]; call rax */
    e8(cg, 0x49); e8(cg, 0x8B); e8(cg, 0x47); e8(cg, (uint8_t)(slot * 8));
    e8(cg, 0xFF); e8(cg, 0xD0);
    emit_jmp(cg, ld);
    bind_lbl(cg, lno);
    for (int i = nargs - 1; i >= 0; i--) e8(cg, 0x58);
    e8(cg, 0x31); e8(cg, 0xC0);
    bind_lbl(cg, ld);
}

static void gen_x64_expr(X64CG *cg, const ZaxExpr *e) {
    switch (e->kind) {
        case EXPR_INT:
            emit_mov_rax_imm64(cg, (uint64_t)e->u.ival);
            break;
        case EXPR_ERR:
            e8(cg, 0x4C); e8(cg, 0x89); e8(cg, 0xE8); /* mov rax, r13 */
            break;
        case EXPR_CLK:
            e8(cg, 0x0F); e8(cg, 0x31); /* rdtsc */
            e8(cg, 0x48); e8(cg, 0xC1); e8(cg, 0xE2); e8(cg, 32);
            e8(cg, 0x48); e8(cg, 0x09); e8(cg, 0xD0);
            break;
        case EXPR_RND:
            e8(cg, 0x0F); e8(cg, 0x31);
            e8(cg, 0x48); e8(cg, 0xC1); e8(cg, 0xE2); e8(cg, 32);
            e8(cg, 0x48); e8(cg, 0x09); e8(cg, 0xD0);
            /* rax ^= rax >> 12; rax *= 0x2545F4914F6CDD1D */
            e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC1);
            e8(cg, 0x48); e8(cg, 0xC1); e8(cg, 0xE9); e8(cg, 12);
            e8(cg, 0x48); e8(cg, 0x31); e8(cg, 0xC8);
            e8(cg, 0x48); e8(cg, 0xB9); e64(cg, 0x2545F4914F6CDD1DULL);
            e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0xAF); e8(cg, 0xC1);
            break;
        case EXPR_STRLIT: {
            uint32_t slen = e->u.strlit.len;
            uint32_t lstr = new_lbl(cg), laft = new_lbl(cg);
            e8(cg, 0xBF); e32(cg, slen);
            emit_call_off(cg, cg->helper_alloc_b);
            e8(cg, 0x50); /* push dst */
            emit_lea_rax_lbl(cg, lstr); /* src in rax */
            e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC6); /* rsi = src */
            e8(cg, 0x5F); /* rdi = dst */
            e8(cg, 0x57); /* keep dst on stack */
            e8(cg, 0xB9); e32(cg, slen); /* ecx = slen */
            e8(cg, 0xFC); /* cld */
            e8(cg, 0xF3); e8(cg, 0xA4); /* rep movsb */
            e8(cg, 0x58); /* pop rax = dst */
            emit_jmp(cg, laft);
            bind_lbl(cg, lstr);
            ebytes(cg, e->u.strlit.str, slen);
            bind_lbl(cg, laft);
            break;
        }
        case EXPR_MEMEQ: {
            gen_x64_expr(cg, e->u.mem.a); e8(cg, 0x50);
            gen_x64_expr(cg, e->u.mem.b);
            e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC6); /* rsi = b */
            e8(cg, 0x5F); /* rdi = a */
            uint32_t lf = new_lbl(cg), lt = new_lbl(cg), ld = new_lbl(cg);
            e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xFF); emit_jcc(cg, CC_E, lf);
            e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xF6); emit_jcc(cg, CC_E, lf);
            e8(cg, 0x48); e8(cg, 0x8B); e8(cg, 0x4F); e8(cg, 0xF8); /* rcx = [rdi-8] */
            e8(cg, 0x48); e8(cg, 0x3B); e8(cg, 0x4E); e8(cg, 0xF8); /* cmp rcx, [rsi-8] */
            emit_jcc(cg, CC_NE, lf);
            e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC9); emit_jcc(cg, CC_E, lt);
            e8(cg, 0xFC); /* cld */
            e8(cg, 0xF3); e8(cg, 0xA6); /* repe cmpsb */
            emit_jcc(cg, CC_E, lt);
            bind_lbl(cg, lf);
            e8(cg, 0x31); e8(cg, 0xC0);
            emit_jmp(cg, ld);
            bind_lbl(cg, lt);
            e8(cg, 0xB8); e32(cg, 1);
            bind_lbl(cg, ld);
            break;
        }
        case EXPR_READ_C:
            emit_call_off(cg, cg->helper_read_c);
            break;
        case EXPR_READ_I:
            emit_call_off(cg, cg->helper_read_i);
            break;
        case EXPR_VAR: {
            int32_t loff = find_loc(cg, e->u.var.name, e->u.var.len);
            if (loff != 0) {
                emit_load_rbp(cg, loff);
            } else {
                int gi = find_global_idx(cg->prog, e->u.var.name, e->u.var.len);
                if (gi >= 0) {
                    /* mov rax, [r14 + gi*8] -> 49 8B 86 disp32 */
                    e8(cg, 0x49); e8(cg, 0x8B); e8(cg, 0x86); e32(cg, (uint32_t)(gi * 8));
                } else {
                    emit_mov_rax_imm64(cg, 0);
                }
            }
            break;
        }
        case EXPR_UNOP:
            gen_x64_expr(cg, e->u.un.sub);
            if (e->u.un.op == TOK_NEG) {
                e8(cg, 0x48); e8(cg, 0xF7); e8(cg, 0xD8);
            } else if (e->u.un.op == TOK_BNOT) {
                e8(cg, 0x48); e8(cg, 0xF7); e8(cg, 0xD0);
            } else if (e->u.un.op == TOK_NOT) {
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
                e8(cg, 0x0F); e8(cg, 0x94); e8(cg, 0xC0); /* sete al */
                e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0xB6); e8(cg, 0xC0);
            }
            break;
        case EXPR_ABS:
            gen_x64_expr(cg, e->u.mem.a);
            e8(cg, 0x48); e8(cg, 0x99); /* cqo */
            e8(cg, 0x48); e8(cg, 0x31); e8(cg, 0xD0); /* xor rax, rdx */
            e8(cg, 0x48); e8(cg, 0x29); e8(cg, 0xD0); /* sub rax, rdx */
            break;
        case EXPR_POPCNT:
        case EXPR_CLZ:
        case EXPR_CTZ: {
            gen_x64_expr(cg, e->u.mem.a);
            /* portable bit loops */
            if (e->kind == EXPR_POPCNT) {
                e8(cg, 0x31); e8(cg, 0xC9);
                uint32_t lp = new_lbl(cg), ld = new_lbl(cg);
                bind_lbl(cg, lp);
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
                emit_jcc(cg, CC_E, ld);
                e8(cg, 0x48); e8(cg, 0x8D); e8(cg, 0x50); e8(cg, 0xFF);
                e8(cg, 0x48); e8(cg, 0x21); e8(cg, 0xD0);
                e8(cg, 0x48); e8(cg, 0xFF); e8(cg, 0xC1);
                emit_jmp(cg, lp);
                bind_lbl(cg, ld);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC8);
            } else if (e->kind == EXPR_CTZ) {
                e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0xBC); e8(cg, 0xC0); /* bsf rax, rax */
                uint32_t ok = new_lbl(cg);
                emit_jcc(cg, CC_NE, ok);
                emit_mov_rax_imm64(cg, 64);
                bind_lbl(cg, ok);
            } else {
                e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0xBD); e8(cg, 0xC0); /* bsr rax, rax */
                uint32_t ok = new_lbl(cg);
                emit_jcc(cg, CC_NE, ok);
                emit_mov_rax_imm64(cg, 127);
                bind_lbl(cg, ok);
                e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF0); e8(cg, 63); /* xor rax, 63 */
            }
            break;
        }
        case EXPR_MIN:
        case EXPR_MAX:
            gen_x64_expr(cg, e->u.mem.a);
            e8(cg, 0x50);
            gen_x64_expr(cg, e->u.mem.b);
            e8(cg, 0x59); /* rcx = a, rax = b */
            e8(cg, 0x48); e8(cg, 0x39); e8(cg, 0xC1); /* cmp rcx, rax */
            if (e->kind == EXPR_MIN) { e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0x4C); e8(cg, 0xC1); } /* cmovl rax, rcx */
            else                     { e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0x4F); e8(cg, 0xC1); } /* cmovg rax, rcx */
            break;
        case EXPR_CLAMP:
            gen_x64_expr(cg, e->u.tri.a); e8(cg, 0x50); /* x */
            gen_x64_expr(cg, e->u.tri.b); e8(cg, 0x50); /* lo */
            gen_x64_expr(cg, e->u.tri.c);               /* hi in rax */
            e8(cg, 0x5A); /* lo in rdx */
            e8(cg, 0x59); /* x in rcx */
            e8(cg, 0x48); e8(cg, 0x39); e8(cg, 0xD1); /* cmp rcx, rdx */
            e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0x4C); e8(cg, 0xCA); /* cmovl rcx, rdx */
            e8(cg, 0x48); e8(cg, 0x39); e8(cg, 0xC1); /* cmp rcx, rax */
            e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0x4C); e8(cg, 0xC1); /* cmovl rax, rcx */
            break;
        case EXPR_TERNARY: {
            uint32_t lf = new_lbl(cg), ld = new_lbl(cg);
            gen_x64_expr(cg, e->u.tri.a);
            e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
            emit_jcc(cg, CC_E, lf);
            gen_x64_expr(cg, e->u.tri.b);
            emit_jmp(cg, ld);
            bind_lbl(cg, lf);
            gen_x64_expr(cg, e->u.tri.c);
            bind_lbl(cg, ld);
            break;
        }
        case EXPR_BINOP: {
            gen_x64_expr(cg, e->u.bin.lhs);
            e8(cg, 0x50);
            gen_x64_expr(cg, e->u.bin.rhs);
            e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC1); /* mov rcx, rax (rhs) */
            e8(cg, 0x58); /* pop rax (lhs) */
            switch (e->u.bin.op) {
                case TOK_PLUS:  e8(cg, 0x48); e8(cg, 0x01); e8(cg, 0xC8); break;
                case TOK_MINUS: e8(cg, 0x48); e8(cg, 0x29); e8(cg, 0xC8); break;
                case TOK_MUL:   e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0xAF); e8(cg, 0xC1); break;
                case TOK_DIV:
                case TOK_MOD: {
                    uint32_t lok = new_lbl(cg), ld = new_lbl(cg);
                    e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC9);
                    emit_jcc(cg, CC_NE, lok);
                    e8(cg, 0xBF); e32(cg, 1);
                    emit_call_off(cg, cg->helper_trap);
                    e8(cg, 0x31); e8(cg, 0xC0);
                    emit_jmp(cg, ld);
                    bind_lbl(cg, lok);
                    e8(cg, 0x48); e8(cg, 0x99);
                    e8(cg, 0x48); e8(cg, 0xF7); e8(cg, 0xF9);
                    if (e->u.bin.op == TOK_MOD) {
                        e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xD0);
                    }
                    bind_lbl(cg, ld);
                    break;
                }
                case TOK_AND: e8(cg, 0x48); e8(cg, 0x21); e8(cg, 0xC8); break;
                case TOK_OR:  e8(cg, 0x48); e8(cg, 0x09); e8(cg, 0xC8); break;
                case TOK_XOR: e8(cg, 0x48); e8(cg, 0x31); e8(cg, 0xC8); break;
                case TOK_SHL: e8(cg, 0x48); e8(cg, 0xD3); e8(cg, 0xE0); break;
                case TOK_SHR: e8(cg, 0x48); e8(cg, 0xD3); e8(cg, 0xF8); break;
                case TOK_EQ: case TOK_NEQ: case TOK_LT: case TOK_GT: case TOK_LTE: case TOK_GTE: {
                    e8(cg, 0x48); e8(cg, 0x39); e8(cg, 0xC8); /* cmp rax, rcx */
                    uint8_t setcc = 0x94;
                    if (e->u.bin.op == TOK_NEQ) setcc = 0x95;
                    else if (e->u.bin.op == TOK_LT) setcc = 0x9C;
                    else if (e->u.bin.op == TOK_GT) setcc = 0x9F;
                    else if (e->u.bin.op == TOK_LTE) setcc = 0x9E;
                    else if (e->u.bin.op == TOK_GTE) setcc = 0x9D;
                    e8(cg, 0x0F); e8(cg, setcc); e8(cg, 0xC0);
                    e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0xB6); e8(cg, 0xC0);
                    break;
                }
                case TOK_LAND:
                    e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
                    e8(cg, 0x0F); e8(cg, 0x95); e8(cg, 0xC0);
                    e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC9);
                    e8(cg, 0x0F); e8(cg, 0x95); e8(cg, 0xC1);
                    e8(cg, 0x20); e8(cg, 0xC8);
                    e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0xB6); e8(cg, 0xC0);
                    break;
                case TOK_LOR:
                    e8(cg, 0x48); e8(cg, 0x09); e8(cg, 0xC8);
                    e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
                    e8(cg, 0x0F); e8(cg, 0x95); e8(cg, 0xC0);
                    e8(cg, 0x48); e8(cg, 0x0F); e8(cg, 0xB6); e8(cg, 0xC0);
                    break;
                default: break;
            }
            break;
        }
        case EXPR_ALLOC:
            gen_x64_expr(cg, e->u.mem.a);
            e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC7);
            emit_call_off(cg, cg->helper_alloc);
            break;
        case EXPR_ALLOC_B:
            gen_x64_expr(cg, e->u.mem.a);
            e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC7);
            emit_call_off(cg, cg->helper_alloc_b);
            break;
        case EXPR_LEN: {
            gen_x64_expr(cg, e->u.mem.a);
            uint32_t ld = new_lbl(cg);
            e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
            emit_jcc(cg, CC_E, ld);
            e8(cg, 0x48); e8(cg, 0x8B); e8(cg, 0x40); e8(cg, 0xF8); /* mov rax, [rax-8] */
            bind_lbl(cg, ld);
            break;
        }
        case EXPR_LOAD:
        case EXPR_LOAD_B: {
            gen_x64_expr(cg, e->u.mem.a); e8(cg, 0x50);
            gen_x64_expr(cg, e->u.mem.b);
            e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC1); /* rcx = idx */
            e8(cg, 0x58); /* rax = ptr */
            uint32_t loob = new_lbl(cg), ld = new_lbl(cg);
            e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
            emit_jcc(cg, CC_E, loob);
            e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF9); e8(cg, 0);
            emit_jcc(cg, CC_L, loob);
            e8(cg, 0x48); e8(cg, 0x3B); e8(cg, 0x48); e8(cg, 0xF8); /* cmp rcx, [rax-8] */
            emit_jcc(cg, CC_GE, loob);
            if (e->kind == EXPR_LOAD) {
                e8(cg, 0x48); e8(cg, 0x8B); e8(cg, 0x04); e8(cg, 0xC8); /* mov rax, [rax+rcx*8] */
            } else {
                e8(cg, 0x0F); e8(cg, 0xB6); e8(cg, 0x04); e8(cg, 0x08); /* movzx eax, byte [rax+rcx] */
            }
            emit_jmp(cg, ld);
            bind_lbl(cg, loob);
            e8(cg, 0xBF); e32(cg, 2);
            emit_call_off(cg, cg->helper_trap);
            e8(cg, 0x31); e8(cg, 0xC0);
            bind_lbl(cg, ld);
            break;
        }
        case EXPR_WIN_POLL:
            emit_x64_gui_call(cg, 2, 0);
            break;
        case EXPR_WIN_OPEN:
        case EXPR_WIN_KEY:
        case EXPR_WIN_MX:
        case EXPR_WIN_MY:
        case EXPR_WIN_MB: {
            gen_x64_expr(cg, e->u.gui.args[0]);
            e8(cg, 0x50);
            int slot = (e->kind == EXPR_WIN_OPEN) ? 3
                     : (e->kind == EXPR_WIN_KEY)  ? 4
                     : (e->kind == EXPR_WIN_MX)   ? 5
                     : (e->kind == EXPR_WIN_MY)   ? 6 : 7;
            emit_x64_gui_call(cg, slot, 1);
            break;
        }
        case EXPR_WIN_CREATE: {
            gen_x64_expr(cg, e->u.gui.args[0]); e8(cg, 0x50);
            gen_x64_expr(cg, e->u.gui.args[1]); e8(cg, 0x50);
            gen_x64_expr(cg, e->u.gui.args[2]); e8(cg, 0x50);
            uint32_t ln = new_lbl(cg), ld = new_lbl(cg);
            e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0); emit_jcc(cg, CC_E, ln);
            e8(cg, 0x48); e8(cg, 0x8B); e8(cg, 0x40); e8(cg, 0xF8);
            emit_jmp(cg, ld);
            bind_lbl(cg, ln);
            e8(cg, 0x31); e8(cg, 0xC0);
            bind_lbl(cg, ld);
            e8(cg, 0x50);
            emit_x64_gui_call(cg, 0, 4);
            break;
        }
        case EXPR_CALL: {
            uint32_t n = e->u.call.nargs;
            if (n > 6) n = 6;
            for (uint32_t i = 0; i < n; i++) {
                gen_x64_expr(cg, e->u.call.args[i]);
                e8(cg, 0x50);
            }
            static const uint8_t pop_regs[6][2] = {
                {0x5F, 0},       /* pop rdi */
                {0x5E, 0},       /* pop rsi */
                {0x5A, 0},       /* pop rdx */
                {0x59, 0},       /* pop rcx */
                {0x41, 0x58},    /* pop r8 */
                {0x41, 0x59}     /* pop r9 */
            };
            for (int i = (int)n - 1; i >= 0; i--) {
                if (pop_regs[i][0] == 0x41) { e8(cg, 0x41); e8(cg, pop_regs[i][1]); }
                else e8(cg, pop_regs[i][0]);
            }
            int fidx = find_fn_idx(cg->prog, e->u.call.fn, e->u.call.fn_len);
            if (fidx >= 0) emit_call_func(cg, fidx);
            else           emit_mov_rax_imm64(cg, 0);
            break;
        }
    }
}

static void gen_x64_blk(X64CG *cg, const ZaxStmtBlock *blk, int32_t *hfc, int32_t *hc) {
    for (uint32_t i = 0; i < blk->count; i++) {
        const ZaxStmt *s = blk->items[i];
        switch (s->kind) {
            case STMT_LET:
            case STMT_SET: {
                gen_x64_expr(cg, s->u.assign.val);
                int32_t loff = find_loc(cg, s->u.assign.name, s->u.assign.len);
                if (loff != 0) {
                    emit_store_rbp(cg, loff);
                } else {
                    int gi = find_global_idx(cg->prog, s->u.assign.name, s->u.assign.len);
                    if (gi >= 0) {
                        e8(cg, 0x49); e8(cg, 0x89); e8(cg, 0x86); e32(cg, (uint32_t)(gi * 8));
                    }
                }
                break;
            }
            case STMT_RET:
                gen_x64_expr(cg, s->u.ret.val);
                emit_jmp(cg, cg->ret_label);
                break;
            case STMT_IF: {
                uint32_t lel = new_lbl(cg), lend = new_lbl(cg);
                gen_x64_expr(cg, s->u.if_s.cond);
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
                emit_jcc(cg, CC_E, s->u.if_s.else_blk.count ? lel : lend);
                gen_x64_blk(cg, &s->u.if_s.then_blk, hfc, hc);
                if (s->u.if_s.else_blk.count) {
                    emit_jmp(cg, lend);
                    bind_lbl(cg, lel);
                    gen_x64_blk(cg, &s->u.if_s.else_blk, hfc, hc);
                }
                bind_lbl(cg, lend);
                break;
            }
            case STMT_WHILE: {
                uint32_t ltop = new_lbl(cg), lend = new_lbl(cg);
                if (cg->loop_depth < 32) {
                    cg->loop_cont[cg->loop_depth] = ltop;
                    cg->loop_break[cg->loop_depth] = lend;
                    cg->loop_depth++;
                }
                bind_lbl(cg, ltop);
                gen_x64_expr(cg, s->u.while_s.cond);
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
                emit_jcc(cg, CC_E, lend);
                gen_x64_blk(cg, &s->u.while_s.body, hfc, hc);
                emit_jmp(cg, ltop);
                bind_lbl(cg, lend);
                if (cg->loop_depth > 0) cg->loop_depth--;
                break;
            }
            case STMT_WATCHDOG: {
                int32_t woff = *hc; *hc -= 8;
                gen_x64_expr(cg, s->u.while_s.max_iters);
                emit_store_rbp(cg, woff);
                uint32_t ltop = new_lbl(cg), lend = new_lbl(cg), lwok = new_lbl(cg);
                if (cg->loop_depth < 32) {
                    cg->loop_cont[cg->loop_depth] = ltop;
                    cg->loop_break[cg->loop_depth] = lend;
                    cg->loop_depth++;
                }
                bind_lbl(cg, ltop);
                gen_x64_expr(cg, s->u.while_s.cond);
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
                emit_jcc(cg, CC_E, lend);
                emit_load_rbp(cg, woff);
                e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF8); e8(cg, 0);
                emit_jcc(cg, CC_G, lwok);
                e8(cg, 0xBF); e32(cg, 3);
                emit_call_off(cg, cg->helper_trap);
                emit_jmp(cg, lend);
                bind_lbl(cg, lwok);
                e8(cg, 0x48); e8(cg, 0xFF); e8(cg, 0xC8);
                emit_store_rbp(cg, woff);
                gen_x64_blk(cg, &s->u.while_s.body, hfc, hc);
                emit_jmp(cg, ltop);
                bind_lbl(cg, lend);
                if (cg->loop_depth > 0) cg->loop_depth--;
                break;
            }
            case STMT_FOR: {
                int32_t voff = get_or_add_loc(cg, s->u.for_s.var, s->u.for_s.var_len);
                int32_t eoff = *hc; *hc -= 8;
                gen_x64_expr(cg, s->u.for_s.start); emit_store_rbp(cg, voff);
                gen_x64_expr(cg, s->u.for_s.end);   emit_store_rbp(cg, eoff);
                uint32_t ltop = new_lbl(cg), lcont = new_lbl(cg), lend = new_lbl(cg);
                if (cg->loop_depth < 32) {
                    cg->loop_cont[cg->loop_depth] = lcont;
                    cg->loop_break[cg->loop_depth] = lend;
                    cg->loop_depth++;
                }
                bind_lbl(cg, ltop);
                emit_load_rbp(cg, voff);
                /* cmp rax, [rbp + eoff] -> 48 3B 85 disp32 */
                e8(cg, 0x48); e8(cg, 0x3B); e8(cg, 0x85); e32(cg, (uint32_t)eoff);
                emit_jcc(cg, CC_GE, lend);
                gen_x64_blk(cg, &s->u.for_s.body, hfc, hc);
                bind_lbl(cg, lcont);
                emit_load_rbp(cg, voff);
                e8(cg, 0x48); e8(cg, 0xFF); e8(cg, 0xC0);
                emit_store_rbp(cg, voff);
                emit_jmp(cg, ltop);
                bind_lbl(cg, lend);
                if (cg->loop_depth > 0) cg->loop_depth--;
                break;
            }
            case STMT_REPEAT: {
                int32_t roff = *hc; *hc -= 8;
                gen_x64_expr(cg, s->u.while_s.cond);
                emit_store_rbp(cg, roff);
                uint32_t ltop = new_lbl(cg), lcont = new_lbl(cg), lend = new_lbl(cg);
                if (cg->loop_depth < 32) {
                    cg->loop_cont[cg->loop_depth] = lcont;
                    cg->loop_break[cg->loop_depth] = lend;
                    cg->loop_depth++;
                }
                bind_lbl(cg, ltop);
                emit_load_rbp(cg, roff);
                e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF8); e8(cg, 0);
                emit_jcc(cg, CC_LE, lend);
                gen_x64_blk(cg, &s->u.while_s.body, hfc, hc);
                bind_lbl(cg, lcont);
                emit_load_rbp(cg, roff);
                e8(cg, 0x48); e8(cg, 0xFF); e8(cg, 0xC8);
                emit_store_rbp(cg, roff);
                emit_jmp(cg, ltop);
                bind_lbl(cg, lend);
                if (cg->loop_depth > 0) cg->loop_depth--;
                break;
            }
            case STMT_SWITCH: {
                int32_t soff = *hc; *hc -= 8;
                gen_x64_expr(cg, s->u.switch_s.val);
                emit_store_rbp(cg, soff);
                uint32_t lend = new_lbl(cg);
                uint32_t *clbls = (uint32_t *)zax_arena_alloc(cg->arena, (s->u.switch_s.case_count + 1) * sizeof(uint32_t));
                for (uint32_t c = 0; c < s->u.switch_s.case_count; c++) {
                    clbls[c] = new_lbl(cg);
                    emit_load_rbp(cg, soff);
                    e8(cg, 0x48); e8(cg, 0xB9); e64(cg, (uint64_t)s->u.switch_s.case_vals[c]);
                    e8(cg, 0x48); e8(cg, 0x39); e8(cg, 0xC8);
                    emit_jcc(cg, CC_E, clbls[c]);
                }
                gen_x64_blk(cg, &s->u.switch_s.def_blk, hfc, hc);
                emit_jmp(cg, lend);
                for (uint32_t c = 0; c < s->u.switch_s.case_count; c++) {
                    bind_lbl(cg, clbls[c]);
                    gen_x64_blk(cg, &s->u.switch_s.case_blks[c], hfc, hc);
                    emit_jmp(cg, lend);
                }
                bind_lbl(cg, lend);
                break;
            }
            case STMT_PRINT_B: {
                gen_x64_expr(cg, s->u.print_i.val);
                uint32_t lskip = new_lbl(cg);
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
                emit_jcc(cg, CC_E, lskip);
                e8(cg, 0x48); e8(cg, 0x8B); e8(cg, 0x70); e8(cg, 0xF8); /* mov rsi, [rax-8] */
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC7); /* mov rdi, rax */
                emit_call_off(cg, cg->helper_print_s);
                bind_lbl(cg, lskip);
                break;
            }
            case STMT_MEMCPY: {
                gen_x64_expr(cg, s->u.store.ptr); e8(cg, 0x50);
                gen_x64_expr(cg, s->u.store.idx); e8(cg, 0x50);
                gen_x64_expr(cg, s->u.store.val);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC1); /* rcx = len */
                e8(cg, 0x5E); /* rsi = src */
                e8(cg, 0x5F); /* rdi = dst */
                uint32_t loob = new_lbl(cg), ld = new_lbl(cg);
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xFF); emit_jcc(cg, CC_E, loob);
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xF6); emit_jcc(cg, CC_E, loob);
                e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF9); e8(cg, 0); emit_jcc(cg, CC_L, loob);
                e8(cg, 0x48); e8(cg, 0x3B); e8(cg, 0x4F); e8(cg, 0xF8); emit_jcc(cg, CC_G, loob);
                e8(cg, 0x48); e8(cg, 0x3B); e8(cg, 0x4E); e8(cg, 0xF8); emit_jcc(cg, CC_G, loob);
                e8(cg, 0xFC); /* cld */
                e8(cg, 0xF3); e8(cg, 0xA4); /* rep movsb */
                emit_jmp(cg, ld);
                bind_lbl(cg, loob);
                e8(cg, 0xBF); e32(cg, 2);
                emit_call_off(cg, cg->helper_trap);
                bind_lbl(cg, ld);
                break;
            }
            case STMT_BREAK:
                if (cg->loop_depth > 0) emit_jmp(cg, cg->loop_break[cg->loop_depth - 1]);
                break;
            case STMT_CONTINUE:
                if (cg->loop_depth > 0) emit_jmp(cg, cg->loop_cont[cg->loop_depth - 1]);
                break;
            case STMT_HEAL: {
                int32_t hoff = *hfc; *hfc -= 32;
                uint32_t lheal = new_lbl(cg), lend = new_lbl(cg);
                /* lea rcx, [rbp + hoff] -> 48 8D 8D disp32 */
                e8(cg, 0x48); e8(cg, 0x8D); e8(cg, 0x8D); e32(cg, (uint32_t)hoff);
                /* mov [rcx+0], r12; mov [rcx+8], rsp; mov [rcx+16], rbp */
                e8(cg, 0x4C); e8(cg, 0x89); e8(cg, 0x21);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0x61); e8(cg, 8);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0x69); e8(cg, 16);
                emit_lea_rax_lbl(cg, lheal);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0x41); e8(cg, 24);
                e8(cg, 0x49); e8(cg, 0x89); e8(cg, 0xCC); /* mov r12, rcx */

                gen_x64_blk(cg, &s->u.heal_s.try_blk, hfc, hc);

                /* mov r12, [r12] */
                e8(cg, 0x4D); e8(cg, 0x8B); e8(cg, 0x24); e8(cg, 0x24);
                emit_jmp(cg, lend);
                bind_lbl(cg, lheal);
                gen_x64_blk(cg, &s->u.heal_s.heal_blk, hfc, hc);
                bind_lbl(cg, lend);
                break;
            }
            case STMT_THROW:
                gen_x64_expr(cg, s->u.throw_s.code);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC7);
                emit_call_off(cg, cg->helper_trap);
                break;
            case STMT_EXIT:
                gen_x64_expr(cg, s->u.throw_s.code);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC7);
                emit_syscall_num(cg, 1, 60);
                break;
            case STMT_ASSERT: {
                uint32_t lok = new_lbl(cg);
                gen_x64_expr(cg, s->u.assert_s.cond);
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
                emit_jcc(cg, CC_NE, lok);
                gen_x64_blk(cg, &s->u.assert_s.fallback, hfc, hc);
                bind_lbl(cg, lok);
                break;
            }
            case STMT_PRINT_I:
                gen_x64_expr(cg, s->u.print_i.val);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC7);
                emit_call_off(cg, cg->helper_print_i);
                break;
            case STMT_PRINT_C:
                gen_x64_expr(cg, s->u.print_i.val);
                e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xEC); e8(cg, 16);
                e8(cg, 0x88); e8(cg, 0x04); e8(cg, 0x24);
                e8(cg, 0xBF); e32(cg, 1);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xE6);
                e8(cg, 0xBA); e32(cg, 1);
                emit_syscall_num(cg, 4, 1);
                e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xC4); e8(cg, 16);
                break;
            case STMT_PRINT_NL:
                e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xEC); e8(cg, 16);
                e8(cg, 0xC6); e8(cg, 0x04); e8(cg, 0x24); e8(cg, '\n');
                e8(cg, 0xBF); e32(cg, 1);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xE6);
                e8(cg, 0xBA); e32(cg, 1);
                emit_syscall_num(cg, 4, 1);
                e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xC4); e8(cg, 16);
                break;
            case STMT_PRINT_S: {
                uint32_t lstr = new_lbl(cg), laft = new_lbl(cg);
                emit_lea_rax_lbl(cg, lstr);
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC7);
                e8(cg, 0xBE); e32(cg, s->u.print_s.len);
                emit_call_off(cg, cg->helper_print_s);
                emit_jmp(cg, laft);
                bind_lbl(cg, lstr);
                ebytes(cg, s->u.print_s.str, s->u.print_s.len);
                bind_lbl(cg, laft);
                break;
            }
            case STMT_STORE:
            case STMT_STORE_B: {
                gen_x64_expr(cg, s->u.store.ptr); e8(cg, 0x50);
                gen_x64_expr(cg, s->u.store.idx); e8(cg, 0x50);
                gen_x64_expr(cg, s->u.store.val); /* rdx = val */
                e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0xC2);
                e8(cg, 0x59); /* rcx = idx */
                e8(cg, 0x58); /* rax = ptr */
                uint32_t loob = new_lbl(cg), ld = new_lbl(cg);
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0);
                emit_jcc(cg, CC_E, loob);
                e8(cg, 0x48); e8(cg, 0x83); e8(cg, 0xF9); e8(cg, 0);
                emit_jcc(cg, CC_L, loob);
                e8(cg, 0x48); e8(cg, 0x3B); e8(cg, 0x48); e8(cg, 0xF8);
                emit_jcc(cg, CC_GE, loob);
                if (s->kind == STMT_STORE) {
                    e8(cg, 0x48); e8(cg, 0x89); e8(cg, 0x14); e8(cg, 0xC8); /* mov [rax+rcx*8], rdx */
                } else {
                    e8(cg, 0x88); e8(cg, 0x14); e8(cg, 0x08); /* mov [rax+rcx], dl */
                }
                emit_jmp(cg, ld);
                bind_lbl(cg, loob);
                e8(cg, 0xBF); e32(cg, 2);
                emit_call_off(cg, cg->helper_trap);
                bind_lbl(cg, ld);
                break;
            }
            case STMT_WIN_CLOSE:
            case STMT_WIN_FLIP:
                gen_x64_expr(cg, s->u.gui_s.args[0]);
                e8(cg, 0x50);
                emit_x64_gui_call(cg, s->kind == STMT_WIN_CLOSE ? 1 : 13, 1);
                break;
            case STMT_WIN_CLS:
                gen_x64_expr(cg, s->u.gui_s.args[0]); e8(cg, 0x50);
                gen_x64_expr(cg, s->u.gui_s.args[1]); e8(cg, 0x50);
                emit_x64_gui_call(cg, 8, 2);
                break;
            case STMT_WIN_PIX:
                for (int a = 0; a < 4; a++) { gen_x64_expr(cg, s->u.gui_s.args[a]); e8(cg, 0x50); }
                emit_x64_gui_call(cg, 9, 4);
                break;
            case STMT_WIN_RECT:
            case STMT_WIN_LINE:
                for (int a = 0; a < 6; a++) { gen_x64_expr(cg, s->u.gui_s.args[a]); e8(cg, 0x50); }
                emit_x64_gui_call(cg, s->kind == STMT_WIN_RECT ? 10 : 11, 6);
                break;
            case STMT_WIN_TEXT: {
                for (int a = 0; a < 4; a++) { gen_x64_expr(cg, s->u.gui_s.args[a]); e8(cg, 0x50); }
                gen_x64_expr(cg, s->u.gui_s.args[4]); e8(cg, 0x50);
                uint32_t ln = new_lbl(cg), ld = new_lbl(cg);
                e8(cg, 0x48); e8(cg, 0x85); e8(cg, 0xC0); emit_jcc(cg, CC_E, ln);
                e8(cg, 0x48); e8(cg, 0x8B); e8(cg, 0x40); e8(cg, 0xF8);
                emit_jmp(cg, ld);
                bind_lbl(cg, ln);
                e8(cg, 0x31); e8(cg, 0xC0);
                bind_lbl(cg, ld);
                e8(cg, 0x50);
                emit_x64_gui_call(cg, 12, 6);
                break;
            }
            case STMT_EXPR:
                gen_x64_expr(cg, s->u.expr_s.expr);
                break;
        }
    }
}

bool zax_codegen_x86_64(ZaxArena *arena, const ZaxProgram *prog,
                        ZaxCodeBuf *out, ZaxHealLog *log, bool is_macos) {
    (void)log;
    memset(out, 0, sizeof(*out));
    X64CG cg = {0};
    cg.arena = arena;
    cg.prog = prog;
    cg.buf = out;
    cg.is_macos = is_macos;
    cg.func_offsets = (uint32_t *)zax_arena_alloc(arena, prog->func_count * sizeof(uint32_t));

    emit_helpers(&cg);

    for (uint32_t fi = 0; fi < prog->func_count; fi++) {
        const ZaxFunc *f = &prog->funcs[fi];
        cg.func_offsets[fi] = (uint32_t)out->code_len;
        bool is_main = (f->name_len == 4 && memcmp(f->name, "main", 4) == 0);
        if (is_main) out->entry_offset = cg.func_offsets[fi];

        cg.local_count = 0;
        cg.next_rbp_off = 0;
        cg.ret_label = new_lbl(&cg);
        cg.loop_depth = 0;

        if (is_main) cg.next_rbp_off -= 32; /* r12, r13, r14, r15 */

        for (uint32_t p = 0; p < f->arity; p++) {
            get_or_add_loc(&cg, f->params[p].name, f->params[p].len);
        }
        uint32_t h_cnt = 0, hid_cnt = 0;
        collect_locs(&cg, &f->body, &h_cnt, &hid_cnt);

        int32_t frame_bytes = (-cg.next_rbp_off + (int32_t)(hid_cnt * 8 + h_cnt * 32) + 15) & ~15;
        if (frame_bytes == 0) frame_bytes = 16;

        /* push rbp; mov rbp, rsp; sub rsp, frame_bytes */
        e8(&cg, 0x55);
        e8(&cg, 0x48); e8(&cg, 0x89); e8(&cg, 0xE5);
        e8(&cg, 0x48); e8(&cg, 0x81); e8(&cg, 0xEC); e32(&cg, (uint32_t)frame_bytes);

        if (is_main) {
            /* save r12, r13, r14, r15 at -8, -16, -24, -32 */
            e8(&cg, 0x4C); e8(&cg, 0x89); e8(&cg, 0x65); e8(&cg, (uint8_t)-8);
            e8(&cg, 0x4C); e8(&cg, 0x89); e8(&cg, 0x6D); e8(&cg, (uint8_t)-16);
            e8(&cg, 0x4C); e8(&cg, 0x89); e8(&cg, 0x75); e8(&cg, (uint8_t)-24);
            e8(&cg, 0x4C); e8(&cg, 0x89); e8(&cg, 0x7D); e8(&cg, (uint8_t)-32);
            e8(&cg, 0x45); e8(&cg, 0x31); e8(&cg, 0xFF); /* xor r15d, r15d */
            e8(&cg, 0x48); e8(&cg, 0x81); e8(&cg, 0xFF); e32(&cg, 0x10000); /* cmp rdi, 0x10000 */
            uint32_t lnovt = new_lbl(&cg);
            emit_jcc(&cg, CC_LE, lnovt);
            e8(&cg, 0x49); e8(&cg, 0x89); e8(&cg, 0xFF); /* mov r15, rdi */
            bind_lbl(&cg, lnovt);
            e8(&cg, 0x45); e8(&cg, 0x31); e8(&cg, 0xE4); /* xor r12d, r12d */
            e8(&cg, 0x45); e8(&cg, 0x31); e8(&cg, 0xED); /* xor r13d, r13d */
            e8(&cg, 0x45); e8(&cg, 0x31); e8(&cg, 0xF6); /* xor r14d, r14d */
            if (prog->global_count > 0) {
                e8(&cg, 0xBF); e32(&cg, prog->global_count);
                emit_call_off(&cg, cg.helper_alloc);
                e8(&cg, 0x49); e8(&cg, 0x89); e8(&cg, 0xC6); /* mov r14, rax */
                for (uint32_t g = 0; g < prog->global_count; g++) {
                    if (prog->globals[g].init_val != 0) {
                        emit_mov_rax_imm64(&cg, (uint64_t)prog->globals[g].init_val);
                        e8(&cg, 0x49); e8(&cg, 0x89); e8(&cg, 0x86); e32(&cg, (uint32_t)(g * 8));
                    }
                }
            }
        }

        for (uint32_t p = 0; p < f->arity && p < 6; p++) {
            int32_t base = is_main ? -32 : 0;
            int32_t poff = base - (int32_t)((p + 1) * 8);
            /* mov [rbp + poff], arg_reg */
            static const uint8_t reg_op[6][2] = {
                {0x48, 0xBD}, {0x48, 0xB5}, {0x48, 0x95},
                {0x48, 0x8D}, {0x4C, 0x85}, {0x4C, 0x8D}
            };
            e8(&cg, reg_op[p][0]); e8(&cg, 0x89); e8(&cg, reg_op[p][1]); e32(&cg, (uint32_t)poff);
        }

        int32_t hc = cg.next_rbp_off - 8;
        int32_t hfc = cg.next_rbp_off - (int32_t)(hid_cnt * 8) - 32;
        gen_x64_blk(&cg, &f->body, &hfc, &hc);

        bind_lbl(&cg, cg.ret_label);
        if (is_main) {
            e8(&cg, 0x4C); e8(&cg, 0x8B); e8(&cg, 0x65); e8(&cg, (uint8_t)-8);
            e8(&cg, 0x4C); e8(&cg, 0x8B); e8(&cg, 0x6D); e8(&cg, (uint8_t)-16);
            e8(&cg, 0x4C); e8(&cg, 0x8B); e8(&cg, 0x75); e8(&cg, (uint8_t)-24);
            e8(&cg, 0x4C); e8(&cg, 0x8B); e8(&cg, 0x7D); e8(&cg, (uint8_t)-32);
        }
        /* mov rsp, rbp; pop rbp; ret */
        e8(&cg, 0x48); e8(&cg, 0x89); e8(&cg, 0xEC);
        e8(&cg, 0x5D);
        e8(&cg, 0xC3);
    }

    for (uint32_t i = 0; i < cg.patch_count; i++) {
        X64Patch *p = &cg.patches[i];
        uint32_t target = (p->target_id < 0)
            ? cg.func_offsets[(-p->target_id) - 1]
            : cg.labels[p->target_id];
        int32_t rel = (int32_t)target - (int32_t)(p->offset + 4);
        memcpy(out->code + p->offset, &rel, 4);
    }

    free(cg.labels);
    free(cg.patches);
    return true;
}
