#include "zax.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* =========================================================================
 * AArch64 Direct Machine Code Emitter
 * ========================================================================= */
typedef struct {
    uint32_t offset;
    int target_id;
    bool is_cond;
    uint8_t cond;
    bool is_cbz;
    bool is_cbnz;
    uint8_t reg;
    bool is_adr;
} Patch;

typedef struct {
    const char *name;
    uint32_t len;
    int32_t fp_offset;
} LocalVar;

typedef struct {
    ZaxArena *arena;
    const ZaxProgram *prog;
    ZaxCodeBuf *buf;

    uint32_t *func_offsets;
    uint32_t helper_print_i;
    uint32_t helper_print_s;
    uint32_t helper_alloc;
    uint32_t helper_alloc_b;
    uint32_t helper_trap;
    uint32_t helper_read_c;
    uint32_t helper_read_i;

    uint32_t *labels;
    uint32_t label_count;
    uint32_t label_cap;

    Patch *patches;
    uint32_t patch_count;
    uint32_t patch_cap;

    LocalVar locals[256];
    uint32_t local_count;
    int32_t next_fp_off;
    uint32_t ret_label;

    uint32_t loop_break[32];
    uint32_t loop_cont[32];
    uint32_t loop_depth;
    uint32_t hidden_seq;
} CG;

static void emit32(CG *cg, uint32_t insn) {
    ZaxCodeBuf *b = cg->buf;
    if (b->code_len + 4 > b->code_cap) {
        size_t ncap = b->code_cap ? b->code_cap * 2 : 16384;
        b->code = (uint8_t *)realloc(b->code, ncap);
        b->code_cap = ncap;
    }
    memcpy(b->code + b->code_len, &insn, 4);
    b->code_len += 4;
}

static void emit_bytes(CG *cg, const void *data, size_t len) {
    ZaxCodeBuf *b = cg->buf;
    while (b->code_len + len > b->code_cap) {
        size_t ncap = b->code_cap ? b->code_cap * 2 : 16384;
        b->code = (uint8_t *)realloc(b->code, ncap);
        b->code_cap = ncap;
    }
    memcpy(b->code + b->code_len, data, len);
    b->code_len += len;
}

static uint32_t new_label(CG *cg) {
    if (cg->label_count >= cg->label_cap) {
        uint32_t ncap = cg->label_cap ? cg->label_cap * 2 : 512;
        cg->labels = (uint32_t *)realloc(cg->labels, ncap * sizeof(uint32_t));
        cg->label_cap = ncap;
    }
    uint32_t id = cg->label_count++;
    cg->labels[id] = 0xFFFFFFFFu;
    return id;
}

static void bind_label(CG *cg, uint32_t id) {
    cg->labels[id] = (uint32_t)cg->buf->code_len;
}

static void add_patch(CG *cg, Patch p) {
    if (cg->patch_count >= cg->patch_cap) {
        uint32_t ncap = cg->patch_cap ? cg->patch_cap * 2 : 512;
        cg->patches = (Patch *)realloc(cg->patches, ncap * sizeof(Patch));
        cg->patch_cap = ncap;
    }
    cg->patches[cg->patch_count++] = p;
}

#define X0  0
#define X1  1
#define X2  2
#define X3  3
#define X4  4
#define X5  5
#define X9  9
#define X10 10
#define X11 11
#define X12 12
#define X16 16
#define X19 19 /* Heal Frame Pointer (HFP) */
#define X20 20 /* Current fault code (E) */
#define X21 21 /* Globals Pointer (GP) */
#define X22 22 /* GUI VTable Pointer (VT) */
#define X29 29 /* FP */
#define X30 30 /* LR */
#define SP  31

#define COND_EQ 0x0
#define COND_NE 0x1
#define COND_GE 0xA
#define COND_LT 0xB
#define COND_GT 0xC
#define COND_LE 0xD

static void emit_mov_imm64(CG *cg, uint8_t rd, uint64_t val) {
    emit32(cg, 0xD2800000u | ((uint32_t)(val & 0xFFFFu) << 5) | rd);
    if ((val >> 16) & 0xFFFFu)
        emit32(cg, 0xF2A00000u | ((uint32_t)((val >> 16) & 0xFFFFu) << 5) | rd);
    if ((val >> 32) & 0xFFFFu)
        emit32(cg, 0xF2C00000u | ((uint32_t)((val >> 32) & 0xFFFFu) << 5) | rd);
    if ((val >> 48) & 0xFFFFu)
        emit32(cg, 0xF2E00000u | ((uint32_t)((val >> 48) & 0xFFFFu) << 5) | rd);
}

static void emit_mov_reg(CG *cg, uint8_t rd, uint8_t rm) {
    emit32(cg, 0xAA0003E0u | ((uint32_t)rm << 16) | rd);
}

static void emit_add_imm(CG *cg, uint8_t rd, uint8_t rn, uint16_t imm12) {
    emit32(cg, 0x91000000u | ((uint32_t)(imm12 & 0xFFFu) << 10) | ((uint32_t)rn << 5) | rd);
}

static void emit_sub_imm(CG *cg, uint8_t rd, uint8_t rn, uint16_t imm12) {
    emit32(cg, 0xD1000000u | ((uint32_t)(imm12 & 0xFFFu) << 10) | ((uint32_t)rn << 5) | rd);
}

static void emit_push(CG *cg, uint8_t rt) {
    emit32(cg, 0xF81F0FE0u | rt);
}

static void emit_pop(CG *cg, uint8_t rt) {
    emit32(cg, 0xF84107E0u | rt);
}

static void emit_load_fp(CG *cg, uint8_t rt, int32_t off) {
    if (off >= -256 && off <= 255) {
        emit32(cg, 0xF8400000u | (((uint32_t)off & 0x1FFu) << 12) | (X29 << 5) | rt);
    } else {
        emit_mov_imm64(cg, X10, (uint64_t)(int64_t)off);
        emit32(cg, 0xF86A6BA0u | rt);
    }
}

static void emit_store_fp(CG *cg, uint8_t rt, int32_t off) {
    if (off >= -256 && off <= 255) {
        emit32(cg, 0xF8000000u | (((uint32_t)off & 0x1FFu) << 12) | (X29 << 5) | rt);
    } else {
        emit_mov_imm64(cg, X10, (uint64_t)(int64_t)off);
        emit32(cg, 0xF82A6BA0u | rt);
    }
}

static void emit_b(CG *cg, uint32_t label) {
    Patch p = { (uint32_t)cg->buf->code_len, (int)label, false, 0, false, false, 0, false };
    add_patch(cg, p);
    emit32(cg, 0x14000000u);
}

static void emit_bl_offset(CG *cg, uint32_t target_byte_off) {
    int32_t diff = ((int32_t)target_byte_off - (int32_t)cg->buf->code_len) / 4;
    emit32(cg, 0x94000000u | ((uint32_t)diff & 0x03FFFFFFu));
}

static void emit_cbz(CG *cg, uint8_t reg, uint32_t label) {
    Patch p = { (uint32_t)cg->buf->code_len, (int)label, false, 0, true, false, reg, false };
    add_patch(cg, p);
    emit32(cg, 0xB4000000u | reg);
}

static void emit_cbnz(CG *cg, uint8_t reg, uint32_t label) {
    Patch p = { (uint32_t)cg->buf->code_len, (int)label, false, 0, false, true, reg, false };
    add_patch(cg, p);
    emit32(cg, 0xB5000000u | reg);
}

static void emit_bcond(CG *cg, uint8_t cond, uint32_t label) {
    Patch p = { (uint32_t)cg->buf->code_len, (int)label, true, cond, false, false, 0, false };
    add_patch(cg, p);
    emit32(cg, 0x54000000u);
}

static void emit_adr_label(CG *cg, uint8_t rd, uint32_t label) {
    Patch p = { (uint32_t)cg->buf->code_len, (int)label, false, 0, false, false, rd, true };
    add_patch(cg, p);
    emit32(cg, 0x10000000u | rd);
}

/* =========================================================================
 * Runtime Helpers
 * ========================================================================= */
static void emit_runtime_helpers(CG *cg) {
    /* 1. __zax_trap(x0 = fault_code) */
    cg->helper_trap = (uint32_t)cg->buf->code_len;
    uint32_t l_no_trap = new_label(cg);
    emit_cbz(cg, X19, l_no_trap);
    emit_mov_reg(cg, X20, X0);
    emit32(cg, 0xF9400E61u); /* LDR X1, [X19, #24] */
    emit32(cg, 0xF9400A7Du); /* LDR X29, [X19, #16] */
    emit32(cg, 0xF9400662u); /* LDR X2, [X19, #8] */
    emit32(cg, 0xF9400273u); /* LDR X19, [X19, #0] */
    emit32(cg, 0x9100005Fu); /* MOV SP, X2 */
    emit32(cg, 0xD61F0020u); /* BR X1 */
    bind_label(cg, l_no_trap);
    emit_mov_imm64(cg, X0, 0);
    emit32(cg, 0xD65F03C0u);

    /* 2. __zax_alloc(x0 = count_i64) */
    cg->helper_alloc = (uint32_t)cg->buf->code_len;
    emit32(cg, 0xF100001Fu); /* CMP X0, #0 */
    uint32_t l_cnt_ok = new_label(cg);
    emit_bcond(cg, COND_GT, l_cnt_ok);
    emit_mov_imm64(cg, X0, 1);
    bind_label(cg, l_cnt_ok);
    emit_mov_reg(cg, X9, X0);
    emit_add_imm(cg, X1, X0, 1);
    emit32(cg, 0xD37DF021u); /* LSL X1, X1, #3 */
    emit_mov_imm64(cg, X0, 0);
    emit_mov_imm64(cg, X2, 3);
    emit_mov_imm64(cg, X3, 0x1002);
    emit_mov_imm64(cg, X4, (uint64_t)-1);
    emit_mov_imm64(cg, X5, 0);
    emit_mov_imm64(cg, X16, 197);
    emit_push(cg, X9);
    emit32(cg, 0xD4001001u);
    emit_pop(cg, X9);
    uint32_t l_mmap_ok = new_label(cg);
    emit_bcond(cg, 3 /* CC */, l_mmap_ok);
    emit_mov_imm64(cg, X0, 0);
    emit32(cg, 0xD65F03C0u);
    bind_label(cg, l_mmap_ok);
    emit32(cg, 0xF9000009u);
    emit_add_imm(cg, X0, X0, 8);
    emit32(cg, 0xD65F03C0u);

    /* 3. __zax_alloc_b(x0 = nbytes) */
    cg->helper_alloc_b = (uint32_t)cg->buf->code_len;
    emit32(cg, 0xF100001Fu);
    uint32_t l_bcnt_ok = new_label(cg);
    emit_bcond(cg, COND_GT, l_bcnt_ok);
    emit_mov_imm64(cg, X0, 1);
    bind_label(cg, l_bcnt_ok);
    emit_mov_reg(cg, X9, X0);
    emit_add_imm(cg, X1, X0, 15);
    emit32(cg, 0x927DF021u); /* AND X1, X1, #-8 (approx align) */
    emit_mov_imm64(cg, X0, 0);
    emit_mov_imm64(cg, X2, 3);
    emit_mov_imm64(cg, X3, 0x1002);
    emit_mov_imm64(cg, X4, (uint64_t)-1);
    emit_mov_imm64(cg, X5, 0);
    emit_mov_imm64(cg, X16, 197);
    emit_push(cg, X9);
    emit32(cg, 0xD4001001u);
    emit_pop(cg, X9);
    uint32_t l_bmmap_ok = new_label(cg);
    emit_bcond(cg, 3 /* CC */, l_bmmap_ok);
    emit_mov_imm64(cg, X0, 0);
    emit32(cg, 0xD65F03C0u);
    bind_label(cg, l_bmmap_ok);
    emit32(cg, 0xF9000009u);
    emit_add_imm(cg, X0, X0, 8);
    emit32(cg, 0xD65F03C0u);

    /* 4. __zax_print_s(x0 = ptr, x1 = len) */
    cg->helper_print_s = (uint32_t)cg->buf->code_len;
    emit_mov_reg(cg, X2, X1);
    emit_mov_reg(cg, X1, X0);
    emit_mov_imm64(cg, X0, 1);
    emit_mov_imm64(cg, X16, 4);
    emit32(cg, 0xD4001001u);
    emit32(cg, 0xD65F03C0u);

    /* 5. __zax_print_i(x0 = int64) */
    cg->helper_print_i = (uint32_t)cg->buf->code_len;
    emit_sub_imm(cg, SP, SP, 32);
    emit_add_imm(cg, X9, SP, 31);
    emit_mov_imm64(cg, X10, '\n');
    emit32(cg, 0x3900012Au);

    emit_mov_imm64(cg, X11, 0);
    emit32(cg, 0xF100001Fu);
    uint32_t l_pos = new_label(cg);
    emit_bcond(cg, COND_GE, l_pos);
    emit_mov_imm64(cg, X11, 1);
    emit32(cg, 0xCB0003E0u);
    bind_label(cg, l_pos);

    emit_mov_imm64(cg, X12, 10);
    uint32_t l_loop = new_label(cg);
    bind_label(cg, l_loop);
    emit_sub_imm(cg, X9, X9, 1);
    emit32(cg, 0x9ACC0C01u);
    emit32(cg, 0x9B0C8022u);
    emit_add_imm(cg, X2, X2, '0');
    emit32(cg, 0x39000122u);
    emit_mov_reg(cg, X0, X1);
    emit_cbnz(cg, X0, l_loop);

    uint32_t l_no_minus = new_label(cg);
    emit_cbz(cg, X11, l_no_minus);
    emit_sub_imm(cg, X9, X9, 1);
    emit_mov_imm64(cg, X10, '-');
    emit32(cg, 0x3900012Au);
    bind_label(cg, l_no_minus);

    emit_add_imm(cg, X2, SP, 32);
    emit32(cg, 0xCB090042u);
    emit_mov_reg(cg, X1, X9);
    emit_mov_imm64(cg, X0, 1);
    emit_mov_imm64(cg, X16, 4);
    emit32(cg, 0xD4001001u);
    emit_add_imm(cg, SP, SP, 32);
    emit32(cg, 0xD65F03C0u);

    /* 6. __zax_read_c() -> byte 0..255 or -1 */
    cg->helper_read_c = (uint32_t)cg->buf->code_len;
    emit_sub_imm(cg, SP, SP, 16);
    emit_mov_imm64(cg, X0, 0);
    emit32(cg, 0x910003E1u); /* MOV X1, SP */
    emit_mov_imm64(cg, X2, 1);
    emit_mov_imm64(cg, X16, 3); /* SYS_read */
    emit32(cg, 0xD4001001u);
    emit32(cg, 0xF100041Fu); /* CMP X0, #1 */
    uint32_t l_rc_ok = new_label(cg);
    emit_bcond(cg, COND_EQ, l_rc_ok);
    emit_mov_imm64(cg, X0, (uint64_t)-1);
    emit_add_imm(cg, SP, SP, 16);
    emit32(cg, 0xD65F03C0u);
    bind_label(cg, l_rc_ok);
    emit32(cg, 0x394003E0u); /* LDRB W0, [SP] */
    emit_add_imm(cg, SP, SP, 16);
    emit32(cg, 0xD65F03C0u);

    /* 7. __zax_read_i() -> signed int64 */
    cg->helper_read_i = (uint32_t)cg->buf->code_len;
    emit32(cg, 0xA9BF7BFDu); /* STP X29, X30, [SP, #-16]! */
    emit_mov_imm64(cg, X9, 0);  /* acc = 0 */
    emit_mov_imm64(cg, X10, 0); /* neg = 0 */
    uint32_t l_ri_ws = new_label(cg);
    bind_label(cg, l_ri_ws);
    emit_push(cg, X9);
    emit_push(cg, X10);
    emit_bl_offset(cg, cg->helper_read_c);
    emit_pop(cg, X10);
    emit_pop(cg, X9);
    emit32(cg, 0xF100001Fu); /* CMP X0, #0 */
    uint32_t l_ri_done = new_label(cg);
    emit_bcond(cg, COND_LT, l_ri_done);
    emit32(cg, 0xF100801Fu); /* CMP X0, #' ' */
    emit_bcond(cg, COND_LE, l_ri_ws);
    emit32(cg, 0xF100B41Fu); /* CMP X0, #'-' (45) */
    uint32_t l_ri_chk = new_label(cg);
    emit_bcond(cg, COND_NE, l_ri_chk);
    emit_mov_imm64(cg, X10, 1);
    uint32_t l_ri_next = new_label(cg);
    bind_label(cg, l_ri_next);
    emit_push(cg, X9);
    emit_push(cg, X10);
    emit_bl_offset(cg, cg->helper_read_c);
    emit_pop(cg, X10);
    emit_pop(cg, X9);
    bind_label(cg, l_ri_chk);
    emit32(cg, 0xF100C01Fu); /* CMP X0, #'0' (48) */
    emit_bcond(cg, COND_LT, l_ri_done);
    emit32(cg, 0xF100E41Fu); /* CMP X0, #'9' (57) */
    emit_bcond(cg, COND_GT, l_ri_done);
    emit_sub_imm(cg, X0, X0, '0');
    emit_mov_imm64(cg, X11, 10);
    emit32(cg, 0x9B0B7D29u); /* MUL X9, X9, X11 */
    emit32(cg, 0x8B000129u); /* ADD X9, X9, X0 */
    emit_b(cg, l_ri_next);
    bind_label(cg, l_ri_done);
    emit_mov_reg(cg, X0, X9);
    uint32_t l_ri_ret = new_label(cg);
    emit_cbz(cg, X10, l_ri_ret);
    emit32(cg, 0xCB0003E0u);
    bind_label(cg, l_ri_ret);
    emit32(cg, 0xA8C17BFDu); /* LDP X29, X30, [SP], #16 */
    emit32(cg, 0xD65F03C0u);
}

/* =========================================================================
 * Variable & Global Resolution
 * ========================================================================= */
static int find_global_index(const ZaxProgram *prog, const char *name, uint32_t len) {
    for (uint32_t i = 0; i < prog->global_count; i++) {
        if (prog->globals[i].len == len && memcmp(prog->globals[i].name, name, len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int32_t find_local(CG *cg, const char *name, uint32_t len) {
    for (uint32_t i = 0; i < cg->local_count; i++) {
        if (cg->locals[i].len == len && memcmp(cg->locals[i].name, name, len) == 0) {
            return cg->locals[i].fp_offset;
        }
    }
    return 0; /* invalid (locals are negative) */
}

static int32_t get_or_add_local(CG *cg, const char *name, uint32_t len) {
    int32_t existing = find_local(cg, name, len);
    if (existing != 0) return existing;
    if (cg->local_count < 256) {
        cg->next_fp_off -= 8;
        cg->locals[cg->local_count].name = name;
        cg->locals[cg->local_count].len = len;
        cg->locals[cg->local_count].fp_offset = cg->next_fp_off;
        cg->local_count++;
        return cg->next_fp_off;
    }
    return -8;
}

static void collect_locals_block(CG *cg, const ZaxStmtBlock *blk, uint32_t *h_count, uint32_t *hidden_count) {
    for (uint32_t i = 0; i < blk->count; i++) {
        const ZaxStmt *s = blk->items[i];
        if (s->kind == STMT_LET || s->kind == STMT_SET) {
            if (find_global_index(cg->prog, s->u.assign.name, s->u.assign.len) < 0) {
                get_or_add_local(cg, s->u.assign.name, s->u.assign.len);
            }
        } else if (s->kind == STMT_IF) {
            collect_locals_block(cg, &s->u.if_s.then_blk, h_count, hidden_count);
            collect_locals_block(cg, &s->u.if_s.else_blk, h_count, hidden_count);
        } else if (s->kind == STMT_WHILE) {
            collect_locals_block(cg, &s->u.while_s.body, h_count, hidden_count);
        } else if (s->kind == STMT_WATCHDOG || s->kind == STMT_REPEAT) {
            (*hidden_count)++;
            collect_locals_block(cg, &s->u.while_s.body, h_count, hidden_count);
        } else if (s->kind == STMT_SWITCH) {
            (*hidden_count)++; /* switch value slot */
            for (uint32_t c = 0; c < s->u.switch_s.case_count; c++) {
                collect_locals_block(cg, &s->u.switch_s.case_blks[c], h_count, hidden_count);
            }
            collect_locals_block(cg, &s->u.switch_s.def_blk, h_count, hidden_count);
        } else if (s->kind == STMT_FOR) {
            get_or_add_local(cg, s->u.for_s.var, s->u.for_s.var_len);
            (*hidden_count)++;
            collect_locals_block(cg, &s->u.for_s.body, h_count, hidden_count);
        } else if (s->kind == STMT_HEAL) {
            (*h_count)++;
            collect_locals_block(cg, &s->u.heal_s.try_blk, h_count, hidden_count);
            collect_locals_block(cg, &s->u.heal_s.heal_blk, h_count, hidden_count);
        } else if (s->kind == STMT_ASSERT) {
            collect_locals_block(cg, &s->u.assert_s.fallback, h_count, hidden_count);
        }
    }
}

static int find_func_index(const ZaxProgram *prog, const char *name, uint32_t len) {
    for (uint32_t i = 0; i < prog->func_count; i++) {
        if (prog->funcs[i].name_len == len &&
            memcmp(prog->funcs[i].name, name, len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void emit_gui_call(CG *cg, int slot, int nargs) {
    uint32_t l_no = new_label(cg), l_done = new_label(cg);
    emit_cbz(cg, X22, l_no);
    for (int i = nargs - 1; i >= 0; i--) emit_pop(cg, (uint8_t)i);
    emit32(cg, 0xF94002C9u | ((uint32_t)slot << 10)); /* LDR X9, [X22, #slot*8] */
    emit32(cg, 0xD63F0120u); /* BLR X9 */
    emit_b(cg, l_done);
    bind_label(cg, l_no);
    for (int i = nargs - 1; i >= 0; i--) emit_pop(cg, (uint8_t)i);
    emit_mov_imm64(cg, X0, 0);
    bind_label(cg, l_done);
}

static void gen_expr(CG *cg, const ZaxExpr *e) {
    switch (e->kind) {
        case EXPR_INT:
            emit_mov_imm64(cg, X0, (uint64_t)e->u.ival);
            break;
        case EXPR_ERR:
            emit_mov_reg(cg, X0, X20);
            break;
        case EXPR_CLK:
            emit32(cg, 0xD53BE020u); /* MRS X0, CNTVCT_EL0 */
            break;
        case EXPR_RND:
            /* Fast splitmix64 mix on CNTVCT_EL0 */
            emit32(cg, 0xD53BE020u); /* MRS X0, CNTVCT_EL0 */
            emit_mov_imm64(cg, X9, 0x9E3779B97F4A7C15ULL);
            emit32(cg, 0x8B090000u); /* ADD X0, X0, X9 */
            emit32(cg, 0xD35ED009u); /* LSR X9, X0, #30 */
            emit32(cg, 0xCA090000u); /* EOR X0, X0, X9 */
            emit_mov_imm64(cg, X9, 0xBF58476D1CE4E5B9ULL);
            emit32(cg, 0x9B097C00u); /* MUL X0, X0, X9 */
            emit32(cg, 0xD35BD009u); /* LSR X9, X0, #27 */
            emit32(cg, 0xCA090000u); /* EOR X0, X0, X9 */
            break;
        case EXPR_STRLIT: {
            uint32_t slen = e->u.strlit.len;
            uint32_t l_str = new_label(cg);
            uint32_t l_after = new_label(cg);
            emit_mov_imm64(cg, X0, slen);
            emit_bl_offset(cg, cg->helper_alloc_b);
            emit_push(cg, X0); /* dst ptr */
            emit_adr_label(cg, X1, l_str); /* src ptr */
            emit_mov_imm64(cg, X2, 0); /* idx */
            uint32_t l_cp = new_label(cg);
            uint32_t l_cp_done = new_label(cg);
            bind_label(cg, l_cp);
            emit_mov_imm64(cg, X9, slen);
            emit32(cg, 0xEB09005Fu); /* CMP X2, X9 */
            emit_bcond(cg, COND_GE, l_cp_done);
            emit32(cg, 0x38626829u); /* LDRB W9, [X1, X2] */
            emit32(cg, 0x38226809u); /* STRB W9, [X0, X2] */
            emit_add_imm(cg, X2, X2, 1);
            emit_b(cg, l_cp);
            bind_label(cg, l_cp_done);
            emit_pop(cg, X0);
            emit_b(cg, l_after);
            bind_label(cg, l_str);
            emit_bytes(cg, e->u.strlit.str, slen);
            while (cg->buf->code_len & 3) {
                uint8_t z = 0;
                emit_bytes(cg, &z, 1);
            }
            bind_label(cg, l_after);
            break;
        }
        case EXPR_MEMEQ: {
            gen_expr(cg, e->u.mem.a); emit_push(cg, X0);
            gen_expr(cg, e->u.mem.b); emit_mov_reg(cg, X1, X0);
            emit_pop(cg, X0);
            /* X0 = a, X1 = b */
            uint32_t l_false = new_label(cg), l_true = new_label(cg), l_done = new_label(cg);
            emit_cbz(cg, X0, l_false);
            emit_cbz(cg, X1, l_false);
            emit32(cg, 0xF85F8002u); /* LDUR X2, [X0, #-8] */
            emit32(cg, 0xF85F8023u); /* LDUR X3, [X1, #-8] */
            emit32(cg, 0xEB03005Fu); /* CMP X2, X3 */
            emit_bcond(cg, COND_NE, l_false);
            emit_mov_imm64(cg, X3, 0); /* idx = 0 */
            uint32_t l_lp = new_label(cg);
            bind_label(cg, l_lp);
            emit32(cg, 0xEB02007Fu); /* CMP X3, X2 */
            emit_bcond(cg, COND_GE, l_true);
            emit32(cg, 0x38636809u); /* LDRB W9, [X0, X3] */
            emit32(cg, 0x3863682Au); /* LDRB W10, [X1, X3] */
            emit32(cg, 0xEB0A013Fu); /* CMP X9, X10 */
            emit_bcond(cg, COND_NE, l_false);
            emit_add_imm(cg, X3, X3, 1);
            emit_b(cg, l_lp);
            bind_label(cg, l_true);
            emit_mov_imm64(cg, X0, 1);
            emit_b(cg, l_done);
            bind_label(cg, l_false);
            emit_mov_imm64(cg, X0, 0);
            bind_label(cg, l_done);
            break;
        }
        case EXPR_READ_C:
            emit_bl_offset(cg, cg->helper_read_c);
            break;
        case EXPR_READ_I:
            emit_bl_offset(cg, cg->helper_read_i);
            break;
        case EXPR_VAR: {
            int32_t loff = find_local(cg, e->u.var.name, e->u.var.len);
            if (loff != 0) {
                emit_load_fp(cg, X0, loff);
            } else {
                int gi = find_global_index(cg->prog, e->u.var.name, e->u.var.len);
                if (gi >= 0) {
                    emit_mov_imm64(cg, X9, (uint64_t)gi * 8ULL);
                    emit32(cg, 0xF8696AA0u); /* LDR X0, [X21, X9] */
                } else {
                    emit_mov_imm64(cg, X0, 0);
                }
            }
            break;
        }
        case EXPR_UNOP:
            gen_expr(cg, e->u.un.sub);
            if (e->u.un.op == TOK_NEG) {
                emit32(cg, 0xCB0003E0u);
            } else if (e->u.un.op == TOK_BNOT) {
                emit32(cg, 0xAA2003E0u);
            } else if (e->u.un.op == TOK_NOT) {
                emit32(cg, 0xF100001Fu);
                emit32(cg, 0x9A9F17E0u);
            }
            break;
        case EXPR_ABS:
            gen_expr(cg, e->u.mem.a);
            emit32(cg, 0xF100001Fu); /* CMP X0, #0 */
            emit32(cg, 0xDA80A400u); /* CNEG X0, X0, LT */
            break;
        case EXPR_CLZ:
            gen_expr(cg, e->u.mem.a);
            emit32(cg, 0xDAC01000u); /* CLZ X0, X0 */
            break;
        case EXPR_CTZ:
            gen_expr(cg, e->u.mem.a);
            emit32(cg, 0xDAC00000u); /* RBIT X0, X0 */
            emit32(cg, 0xDAC01000u); /* CLZ X0, X0 */
            break;
        case EXPR_POPCNT: {
            gen_expr(cg, e->u.mem.a);
            emit_mov_imm64(cg, X9, 0);
            uint32_t l_pop = new_label(cg);
            uint32_t l_pop_done = new_label(cg);
            bind_label(cg, l_pop);
            emit_cbz(cg, X0, l_pop_done);
            emit_sub_imm(cg, X10, X0, 1);
            emit32(cg, 0x8A0A0000u); /* AND X0, X0, X10 */
            emit_add_imm(cg, X9, X9, 1);
            emit_b(cg, l_pop);
            bind_label(cg, l_pop_done);
            emit_mov_reg(cg, X0, X9);
            break;
        }
        case EXPR_MIN:
        case EXPR_MAX:
            gen_expr(cg, e->u.mem.a);
            emit_push(cg, X0);
            gen_expr(cg, e->u.mem.b);
            emit_mov_reg(cg, X1, X0);
            emit_pop(cg, X0);
            emit32(cg, 0xEB01001Fu); /* CMP X0, X1 */
            if (e->kind == EXPR_MIN) emit32(cg, 0x9A81B000u); /* CSEL X0, X0, X1, LT */
            else                     emit32(cg, 0x9A81C000u); /* CSEL X0, X0, X1, GT */
            break;
        case EXPR_CLAMP:
            gen_expr(cg, e->u.tri.a); /* x */
            emit_push(cg, X0);
            gen_expr(cg, e->u.tri.b); /* lo */
            emit_push(cg, X0);
            gen_expr(cg, e->u.tri.c); /* hi */
            emit_mov_reg(cg, X2, X0); /* hi */
            emit_pop(cg, X1);         /* lo */
            emit_pop(cg, X0);         /* x */
            emit32(cg, 0xEB01001Fu);  /* CMP X0, X1 */
            emit32(cg, 0x9A81C000u);  /* CSEL X0, X0, X1, GT (max(x, lo)) */
            emit32(cg, 0xEB02001Fu);  /* CMP X0, X2 */
            emit32(cg, 0x9A82B000u);  /* CSEL X0, X0, X2, LT (min(..., hi)) */
            break;
        case EXPR_TERNARY: {
            uint32_t l_false = new_label(cg);
            uint32_t l_done = new_label(cg);
            gen_expr(cg, e->u.tri.a);
            emit_cbz(cg, X0, l_false);
            gen_expr(cg, e->u.tri.b);
            emit_b(cg, l_done);
            bind_label(cg, l_false);
            gen_expr(cg, e->u.tri.c);
            bind_label(cg, l_done);
            break;
        }
        case EXPR_BINOP: {
            gen_expr(cg, e->u.bin.lhs);
            emit_push(cg, X0);
            gen_expr(cg, e->u.bin.rhs);
            emit_mov_reg(cg, X1, X0);
            emit_pop(cg, X0);
            switch (e->u.bin.op) {
                case TOK_PLUS:  emit32(cg, 0x8B010000u); break;
                case TOK_MINUS: emit32(cg, 0xCB010000u); break;
                case TOK_MUL:   emit32(cg, 0x9B017C00u); break;
                case TOK_DIV:
                case TOK_MOD: {
                    uint32_t l_ok = new_label(cg);
                    uint32_t l_done = new_label(cg);
                    emit_cbnz(cg, X1, l_ok);
                    emit_mov_imm64(cg, X0, 1);
                    emit_bl_offset(cg, cg->helper_trap);
                    emit_mov_imm64(cg, X0, 0);
                    emit_b(cg, l_done);
                    bind_label(cg, l_ok);
                    if (e->u.bin.op == TOK_DIV) {
                        emit32(cg, 0x9AC10C00u);
                    } else {
                        emit32(cg, 0x9AC10C02u);
                        emit32(cg, 0x9B018040u);
                    }
                    bind_label(cg, l_done);
                    break;
                }
                case TOK_AND: emit32(cg, 0x8A010000u); break;
                case TOK_OR:  emit32(cg, 0xAA010000u); break;
                case TOK_XOR: emit32(cg, 0xCA010000u); break;
                case TOK_SHL: emit32(cg, 0x9AC12000u); break;
                case TOK_SHR: emit32(cg, 0x9AC12800u); break;
                case TOK_EQ:
                case TOK_NEQ:
                case TOK_LT:
                case TOK_GT:
                case TOK_LTE:
                case TOK_GTE: {
                    emit32(cg, 0xEB01001Fu);
                    uint8_t c = COND_EQ;
                    if (e->u.bin.op == TOK_NEQ) c = COND_NE;
                    else if (e->u.bin.op == TOK_LT) c = COND_LT;
                    else if (e->u.bin.op == TOK_GT) c = COND_GT;
                    else if (e->u.bin.op == TOK_LTE) c = COND_LE;
                    else if (e->u.bin.op == TOK_GTE) c = COND_GE;
                    emit32(cg, 0x9A9F07E0u | ((uint32_t)(c ^ 1) << 12) | X0);
                    break;
                }
                case TOK_LAND:
                    emit32(cg, 0xF100001Fu);
                    emit32(cg, 0x9A9F07E0u);
                    emit32(cg, 0xF100003Fu);
                    emit32(cg, 0x9A9F07E1u);
                    emit32(cg, 0x8A010000u);
                    break;
                case TOK_LOR:
                    emit32(cg, 0xAA010000u);
                    emit32(cg, 0xF100001Fu);
                    emit32(cg, 0x9A9F07E0u);
                    break;
                default: break;
            }
            break;
        }
        case EXPR_ALLOC:
            gen_expr(cg, e->u.mem.a);
            emit_bl_offset(cg, cg->helper_alloc);
            break;
        case EXPR_ALLOC_B:
            gen_expr(cg, e->u.mem.a);
            emit_bl_offset(cg, cg->helper_alloc_b);
            break;
        case EXPR_LEN: {
            gen_expr(cg, e->u.mem.a);
            uint32_t l_done = new_label(cg);
            emit_cbz(cg, X0, l_done);
            emit32(cg, 0xF85F8000u);
            bind_label(cg, l_done);
            break;
        }
        case EXPR_LOAD:
        case EXPR_LOAD_B: {
            gen_expr(cg, e->u.mem.a);
            emit_push(cg, X0);
            gen_expr(cg, e->u.mem.b);
            emit_mov_reg(cg, X1, X0);
            emit_pop(cg, X0);
            uint32_t l_oob = new_label(cg);
            uint32_t l_done = new_label(cg);
            emit_cbz(cg, X0, l_oob);
            emit32(cg, 0xF100003Fu);
            emit_bcond(cg, COND_LT, l_oob);
            emit32(cg, 0xF85F8002u);
            emit32(cg, 0xEB02003Fu);
            emit_bcond(cg, COND_GE, l_oob);
            if (e->kind == EXPR_LOAD) emit32(cg, 0xF8617800u); /* LDR X0, [X0, X1, LSL #3] */
            else                      emit32(cg, 0x38616800u); /* LDRB W0, [X0, X1] */
            emit_b(cg, l_done);
            bind_label(cg, l_oob);
            emit_mov_imm64(cg, X0, 2);
            emit_bl_offset(cg, cg->helper_trap);
            emit_mov_imm64(cg, X0, 0);
            bind_label(cg, l_done);
            break;
        }
        case EXPR_WIN_POLL:
            emit_gui_call(cg, 2, 0);
            break;
        case EXPR_WIN_OPEN:
        case EXPR_WIN_KEY:
        case EXPR_WIN_MX:
        case EXPR_WIN_MY:
        case EXPR_WIN_MB: {
            gen_expr(cg, e->u.gui.args[0]);
            emit_push(cg, X0);
            int slot = (e->kind == EXPR_WIN_OPEN) ? 3
                     : (e->kind == EXPR_WIN_KEY)  ? 4
                     : (e->kind == EXPR_WIN_MX)   ? 5
                     : (e->kind == EXPR_WIN_MY)   ? 6 : 7;
            emit_gui_call(cg, slot, 1);
            break;
        }
        case EXPR_WIN_CREATE: {
            gen_expr(cg, e->u.gui.args[0]); emit_push(cg, X0); /* w */
            gen_expr(cg, e->u.gui.args[1]); emit_push(cg, X0); /* h */
            gen_expr(cg, e->u.gui.args[2]); /* title_buf */
            emit_push(cg, X0);
            uint32_t l_null = new_label(cg), l_len_ok = new_label(cg);
            emit_cbz(cg, X0, l_null);
            emit32(cg, 0xF85F8000u); /* LDUR X0, [X0, #-8] */
            emit_b(cg, l_len_ok);
            bind_label(cg, l_null);
            emit_mov_imm64(cg, X0, 0);
            bind_label(cg, l_len_ok);
            emit_push(cg, X0);
            emit_gui_call(cg, 0, 4);
            break;
        }
        case EXPR_CALL: {
            uint32_t n = e->u.call.nargs;
            if (n > 8) n = 8;
            for (uint32_t i = 0; i < n; i++) {
                gen_expr(cg, e->u.call.args[i]);
                emit_push(cg, X0);
            }
            for (int i = (int)n - 1; i >= 0; i--) {
                emit_pop(cg, (uint8_t)i);
            }
            int fidx = find_func_index(cg->prog, e->u.call.fn, e->u.call.fn_len);
            if (fidx >= 0) {
                Patch p = { (uint32_t)cg->buf->code_len, -(fidx + 1), false, 0, false, false, 0, false };
                add_patch(cg, p);
                emit32(cg, 0x94000000u);
            } else {
                emit_mov_imm64(cg, X0, 0);
            }
            break;
        }
    }
}

static void gen_block(CG *cg, const ZaxStmtBlock *blk, int32_t *heal_off_cursor, int32_t *hidden_cursor) {
    for (uint32_t i = 0; i < blk->count; i++) {
        const ZaxStmt *s = blk->items[i];
        switch (s->kind) {
            case STMT_LET:
            case STMT_SET: {
                gen_expr(cg, s->u.assign.val);
                int32_t loff = find_local(cg, s->u.assign.name, s->u.assign.len);
                if (loff != 0) {
                    emit_store_fp(cg, X0, loff);
                } else {
                    int gi = find_global_index(cg->prog, s->u.assign.name, s->u.assign.len);
                    if (gi >= 0) {
                        emit_mov_imm64(cg, X9, (uint64_t)gi * 8ULL);
                        emit32(cg, 0xF8296AA0u); /* STR X0, [X21, X9] */
                    }
                }
                break;
            }
            case STMT_RET:
                gen_expr(cg, s->u.ret.val);
                emit_b(cg, cg->ret_label);
                break;
            case STMT_IF: {
                uint32_t l_else = new_label(cg);
                uint32_t l_end = new_label(cg);
                gen_expr(cg, s->u.if_s.cond);
                emit_cbz(cg, X0, s->u.if_s.else_blk.count ? l_else : l_end);
                gen_block(cg, &s->u.if_s.then_blk, heal_off_cursor, hidden_cursor);
                if (s->u.if_s.else_blk.count) {
                    emit_b(cg, l_end);
                    bind_label(cg, l_else);
                    gen_block(cg, &s->u.if_s.else_blk, heal_off_cursor, hidden_cursor);
                }
                bind_label(cg, l_end);
                break;
            }
            case STMT_WHILE: {
                uint32_t l_top = new_label(cg);
                uint32_t l_end = new_label(cg);
                if (cg->loop_depth < 32) {
                    cg->loop_cont[cg->loop_depth] = l_top;
                    cg->loop_break[cg->loop_depth] = l_end;
                    cg->loop_depth++;
                }
                bind_label(cg, l_top);
                gen_expr(cg, s->u.while_s.cond);
                emit_cbz(cg, X0, l_end);
                gen_block(cg, &s->u.while_s.body, heal_off_cursor, hidden_cursor);
                emit_b(cg, l_top);
                bind_label(cg, l_end);
                if (cg->loop_depth > 0) cg->loop_depth--;
                break;
            }
            case STMT_WATCHDOG: {
                int32_t woff = *hidden_cursor;
                *hidden_cursor -= 8;
                gen_expr(cg, s->u.while_s.max_iters);
                emit_store_fp(cg, X0, woff);

                uint32_t l_top = new_label(cg);
                uint32_t l_end = new_label(cg);
                if (cg->loop_depth < 32) {
                    cg->loop_cont[cg->loop_depth] = l_top;
                    cg->loop_break[cg->loop_depth] = l_end;
                    cg->loop_depth++;
                }
                bind_label(cg, l_top);
                gen_expr(cg, s->u.while_s.cond);
                emit_cbz(cg, X0, l_end);
                emit_load_fp(cg, X9, woff);
                emit32(cg, 0xF100013Fu); /* CMP X9, #0 */
                uint32_t l_wok = new_label(cg);
                emit_bcond(cg, COND_GT, l_wok);
                emit_mov_imm64(cg, X0, 3); /* E=3 watchdog timeout */
                emit_bl_offset(cg, cg->helper_trap);
                emit_b(cg, l_end);
                bind_label(cg, l_wok);
                emit_sub_imm(cg, X9, X9, 1);
                emit_store_fp(cg, X9, woff);
                gen_block(cg, &s->u.while_s.body, heal_off_cursor, hidden_cursor);
                emit_b(cg, l_top);
                bind_label(cg, l_end);
                if (cg->loop_depth > 0) cg->loop_depth--;
                break;
            }
            case STMT_FOR: {
                int32_t voff = get_or_add_local(cg, s->u.for_s.var, s->u.for_s.var_len);
                int32_t eoff = *hidden_cursor;
                *hidden_cursor -= 8;
                gen_expr(cg, s->u.for_s.start);
                emit_store_fp(cg, X0, voff);
                gen_expr(cg, s->u.for_s.end);
                emit_store_fp(cg, X0, eoff);

                uint32_t l_top = new_label(cg);
                uint32_t l_cont = new_label(cg);
                uint32_t l_end = new_label(cg);
                if (cg->loop_depth < 32) {
                    cg->loop_cont[cg->loop_depth] = l_cont;
                    cg->loop_break[cg->loop_depth] = l_end;
                    cg->loop_depth++;
                }
                bind_label(cg, l_top);
                emit_load_fp(cg, X0, voff);
                emit_load_fp(cg, X1, eoff);
                emit32(cg, 0xEB01001Fu); /* CMP X0, X1 */
                emit_bcond(cg, COND_GE, l_end);
                gen_block(cg, &s->u.for_s.body, heal_off_cursor, hidden_cursor);
                bind_label(cg, l_cont);
                emit_load_fp(cg, X0, voff);
                emit_add_imm(cg, X0, X0, 1);
                emit_store_fp(cg, X0, voff);
                emit_b(cg, l_top);
                bind_label(cg, l_end);
                if (cg->loop_depth > 0) cg->loop_depth--;
                break;
            }
            case STMT_REPEAT: {
                int32_t roff = *hidden_cursor;
                *hidden_cursor -= 8;
                gen_expr(cg, s->u.while_s.cond);
                emit_store_fp(cg, X0, roff);
                uint32_t l_top = new_label(cg), l_cont = new_label(cg), l_end = new_label(cg);
                if (cg->loop_depth < 32) {
                    cg->loop_cont[cg->loop_depth] = l_cont;
                    cg->loop_break[cg->loop_depth] = l_end;
                    cg->loop_depth++;
                }
                bind_label(cg, l_top);
                emit_load_fp(cg, X0, roff);
                emit32(cg, 0xF100001Fu); /* CMP X0, #0 */
                emit_bcond(cg, COND_LE, l_end);
                gen_block(cg, &s->u.while_s.body, heal_off_cursor, hidden_cursor);
                bind_label(cg, l_cont);
                emit_load_fp(cg, X0, roff);
                emit_sub_imm(cg, X0, X0, 1);
                emit_store_fp(cg, X0, roff);
                emit_b(cg, l_top);
                bind_label(cg, l_end);
                if (cg->loop_depth > 0) cg->loop_depth--;
                break;
            }
            case STMT_SWITCH: {
                int32_t soff = *hidden_cursor;
                *hidden_cursor -= 8;
                gen_expr(cg, s->u.switch_s.val);
                emit_store_fp(cg, X0, soff);
                uint32_t l_end = new_label(cg);
                uint32_t *clbls = (uint32_t *)zax_arena_alloc(cg->arena, (s->u.switch_s.case_count + 1) * sizeof(uint32_t));
                for (uint32_t c = 0; c < s->u.switch_s.case_count; c++) {
                    clbls[c] = new_label(cg);
                    emit_load_fp(cg, X0, soff);
                    emit_mov_imm64(cg, X1, (uint64_t)s->u.switch_s.case_vals[c]);
                    emit32(cg, 0xEB01001Fu); /* CMP X0, X1 */
                    emit_bcond(cg, COND_EQ, clbls[c]);
                }
                gen_block(cg, &s->u.switch_s.def_blk, heal_off_cursor, hidden_cursor);
                emit_b(cg, l_end);
                for (uint32_t c = 0; c < s->u.switch_s.case_count; c++) {
                    bind_label(cg, clbls[c]);
                    gen_block(cg, &s->u.switch_s.case_blks[c], heal_off_cursor, hidden_cursor);
                    emit_b(cg, l_end);
                }
                bind_label(cg, l_end);
                break;
            }
            case STMT_PRINT_B: {
                gen_expr(cg, s->u.print_i.val);
                uint32_t l_skip = new_label(cg);
                emit_cbz(cg, X0, l_skip);
                emit32(cg, 0xF85F8001u); /* LDUR X1, [X0, #-8] */
                emit_bl_offset(cg, cg->helper_print_s);
                bind_label(cg, l_skip);
                break;
            }
            case STMT_MEMCPY: {
                gen_expr(cg, s->u.store.ptr); emit_push(cg, X0); /* dst */
                gen_expr(cg, s->u.store.idx); emit_push(cg, X0); /* src */
                gen_expr(cg, s->u.store.val); emit_mov_reg(cg, X2, X0); /* len */
                emit_pop(cg, X1); /* src */
                emit_pop(cg, X0); /* dst */
                uint32_t l_oob = new_label(cg), l_done = new_label(cg);
                emit_cbz(cg, X0, l_oob);
                emit_cbz(cg, X1, l_oob);
                emit32(cg, 0xF100005Fu); /* CMP X2, #0 */
                emit_bcond(cg, COND_LT, l_oob);
                emit32(cg, 0xF85F8009u); /* LDUR X9, [X0, #-8] */
                emit32(cg, 0xEB09005Fu); /* CMP X2, X9 */
                emit_bcond(cg, COND_GT, l_oob);
                emit32(cg, 0xF85F8029u); /* LDUR X9, [X1, #-8] */
                emit32(cg, 0xEB09005Fu); /* CMP X2, X9 */
                emit_bcond(cg, COND_GT, l_oob);
                emit_mov_imm64(cg, X3, 0);
                uint32_t l_mc = new_label(cg);
                bind_label(cg, l_mc);
                emit32(cg, 0xEB02007Fu); /* CMP X3, X2 */
                emit_bcond(cg, COND_GE, l_done);
                emit32(cg, 0x38636829u); /* LDRB W9, [X1, X3] */
                emit32(cg, 0x38236809u); /* STRB W9, [X0, X3] */
                emit_add_imm(cg, X3, X3, 1);
                emit_b(cg, l_mc);
                bind_label(cg, l_oob);
                emit_mov_imm64(cg, X0, 2);
                emit_bl_offset(cg, cg->helper_trap);
                bind_label(cg, l_done);
                break;
            }
                if (cg->loop_depth > 0) emit_b(cg, cg->loop_break[cg->loop_depth - 1]);
                break;
            case STMT_BREAK:
                if (cg->loop_depth > 0) emit_b(cg, cg->loop_break[cg->loop_depth - 1]);
                break;
            case STMT_CONTINUE:
                if (cg->loop_depth > 0) emit_b(cg, cg->loop_cont[cg->loop_depth - 1]);
                break;
            case STMT_HEAL: {
                int32_t hoff = *heal_off_cursor;
                *heal_off_cursor -= 32;
                uint32_t l_heal = new_label(cg);
                uint32_t l_end = new_label(cg);

                emit_mov_imm64(cg, X10, (uint64_t)(int64_t)hoff);
                emit32(cg, 0x8B0A03A9u);
                emit32(cg, 0xF9000133u);
                emit32(cg, 0x910003EAu);
                emit32(cg, 0xF900052Au);
                emit32(cg, 0xF900093Du);
                emit_adr_label(cg, X10, l_heal);
                emit32(cg, 0xF9000D2Au);
                emit_mov_reg(cg, X19, X9);

                gen_block(cg, &s->u.heal_s.try_blk, heal_off_cursor, hidden_cursor);

                emit32(cg, 0xF9400273u);
                emit_b(cg, l_end);

                bind_label(cg, l_heal);
                gen_block(cg, &s->u.heal_s.heal_blk, heal_off_cursor, hidden_cursor);
                bind_label(cg, l_end);
                break;
            }
            case STMT_THROW:
                gen_expr(cg, s->u.throw_s.code);
                emit_bl_offset(cg, cg->helper_trap);
                break;
            case STMT_EXIT:
                gen_expr(cg, s->u.throw_s.code);
                emit_mov_imm64(cg, X16, 1); /* SYS_exit */
                emit32(cg, 0xD4001001u);
                break;
            case STMT_ASSERT: {
                uint32_t l_ok = new_label(cg);
                gen_expr(cg, s->u.assert_s.cond);
                emit_cbnz(cg, X0, l_ok);
                gen_block(cg, &s->u.assert_s.fallback, heal_off_cursor, hidden_cursor);
                bind_label(cg, l_ok);
                break;
            }
            case STMT_PRINT_I:
                gen_expr(cg, s->u.print_i.val);
                emit_bl_offset(cg, cg->helper_print_i);
                break;
            case STMT_PRINT_C:
                gen_expr(cg, s->u.print_i.val);
                emit_sub_imm(cg, SP, SP, 16);
                emit32(cg, 0x390003E0u); /* STRB W0, [SP] */
                emit_mov_imm64(cg, X0, 1);
                emit32(cg, 0x910003E1u); /* MOV X1, SP */
                emit_mov_imm64(cg, X2, 1);
                emit_mov_imm64(cg, X16, 4);
                emit32(cg, 0xD4001001u);
                emit_add_imm(cg, SP, SP, 16);
                break;
            case STMT_PRINT_NL:
                emit_mov_imm64(cg, X0, '\n');
                emit_sub_imm(cg, SP, SP, 16);
                emit32(cg, 0x390003E0u);
                emit_mov_imm64(cg, X0, 1);
                emit32(cg, 0x910003E1u);
                emit_mov_imm64(cg, X2, 1);
                emit_mov_imm64(cg, X16, 4);
                emit32(cg, 0xD4001001u);
                emit_add_imm(cg, SP, SP, 16);
                break;
            case STMT_PRINT_S: {
                uint32_t l_str = new_label(cg);
                uint32_t l_after = new_label(cg);
                emit_adr_label(cg, X0, l_str);
                emit_mov_imm64(cg, X1, s->u.print_s.len);
                emit_bl_offset(cg, cg->helper_print_s);
                emit_b(cg, l_after);
                bind_label(cg, l_str);
                emit_bytes(cg, s->u.print_s.str, s->u.print_s.len);
                while (cg->buf->code_len & 3) {
                    uint8_t z = 0;
                    emit_bytes(cg, &z, 1);
                }
                bind_label(cg, l_after);
                break;
            }
            case STMT_STORE:
            case STMT_STORE_B: {
                gen_expr(cg, s->u.store.ptr);
                emit_push(cg, X0);
                gen_expr(cg, s->u.store.idx);
                emit_push(cg, X0);
                gen_expr(cg, s->u.store.val);
                emit_mov_reg(cg, X2, X0);
                emit_pop(cg, X1);
                emit_pop(cg, X0);

                uint32_t l_oob = new_label(cg);
                uint32_t l_done = new_label(cg);
                emit_cbz(cg, X0, l_oob);
                emit32(cg, 0xF100003Fu);
                emit_bcond(cg, COND_LT, l_oob);
                emit32(cg, 0xF85F8009u);
                emit32(cg, 0xEB09003Fu);
                emit_bcond(cg, COND_GE, l_oob);
                if (s->kind == STMT_STORE) emit32(cg, 0xF8217802u); /* STR X2, [X0, X1, LSL #3] */
                else                       emit32(cg, 0x38216802u); /* STRB W2, [X0, X1] */
                emit_b(cg, l_done);
                bind_label(cg, l_oob);
                emit_mov_imm64(cg, X0, 2);
                emit_bl_offset(cg, cg->helper_trap);
                bind_label(cg, l_done);
                break;
            }
            case STMT_WIN_CLOSE:
            case STMT_WIN_FLIP:
                gen_expr(cg, s->u.gui_s.args[0]);
                emit_push(cg, X0);
                emit_gui_call(cg, s->kind == STMT_WIN_CLOSE ? 1 : 13, 1);
                break;
            case STMT_WIN_CLS:
                gen_expr(cg, s->u.gui_s.args[0]); emit_push(cg, X0);
                gen_expr(cg, s->u.gui_s.args[1]); emit_push(cg, X0);
                emit_gui_call(cg, 8, 2);
                break;
            case STMT_WIN_PIX:
                for (int a = 0; a < 4; a++) { gen_expr(cg, s->u.gui_s.args[a]); emit_push(cg, X0); }
                emit_gui_call(cg, 9, 4);
                break;
            case STMT_WIN_RECT:
            case STMT_WIN_LINE:
                for (int a = 0; a < 6; a++) { gen_expr(cg, s->u.gui_s.args[a]); emit_push(cg, X0); }
                emit_gui_call(cg, s->kind == STMT_WIN_RECT ? 10 : 11, 6);
                break;
            case STMT_WIN_TEXT: {
                for (int a = 0; a < 4; a++) { gen_expr(cg, s->u.gui_s.args[a]); emit_push(cg, X0); }
                gen_expr(cg, s->u.gui_s.args[4]); /* str_buf */
                emit_push(cg, X0);
                uint32_t l_null = new_label(cg), l_len_ok = new_label(cg);
                emit_cbz(cg, X0, l_null);
                emit32(cg, 0xF85F8000u);
                emit_b(cg, l_len_ok);
                bind_label(cg, l_null);
                emit_mov_imm64(cg, X0, 0);
                bind_label(cg, l_len_ok);
                emit_push(cg, X0);
                emit_gui_call(cg, 12, 6);
                break;
            }
            case STMT_EXPR:
                gen_expr(cg, s->u.expr_s.expr);
                break;
        }
    }
}

bool zax_codegen_arm64(ZaxArena *arena, const ZaxProgram *prog,
                       ZaxCodeBuf *out, ZaxHealLog *log) {
    (void)log;
    memset(out, 0, sizeof(*out));
    CG cg = {0};
    cg.arena = arena;
    cg.prog = prog;
    cg.buf = out;
    cg.func_offsets = (uint32_t *)zax_arena_alloc(arena, prog->func_count * sizeof(uint32_t));

    emit_runtime_helpers(&cg);

    for (uint32_t fi = 0; fi < prog->func_count; fi++) {
        const ZaxFunc *f = &prog->funcs[fi];
        cg.func_offsets[fi] = (uint32_t)out->code_len;
        bool is_main = (f->name_len == 4 && memcmp(f->name, "main", 4) == 0);
        if (is_main) {
            out->entry_offset = cg.func_offsets[fi];
        }

        cg.local_count = 0;
        cg.next_fp_off = 0;
        cg.ret_label = new_label(&cg);
        cg.loop_depth = 0;

        if (is_main) {
            cg.next_fp_off -= 32; /* X19, X20, X21, X22 */
        }

        for (uint32_t p = 0; p < f->arity; p++) {
            get_or_add_local(&cg, f->params[p].name, f->params[p].len);
        }
        uint32_t h_count = 0;
        uint32_t hidden_count = 0;
        collect_locals_block(&cg, &f->body, &h_count, &hidden_count);

        int32_t frame_bytes = (-cg.next_fp_off + (int32_t)(hidden_count * 8 + h_count * 32) + 15) & ~15;
        if (frame_bytes == 0) frame_bytes = 16;

        /* Prologue */
        emit32(&cg, 0xA9BF7BFDu);
        emit32(&cg, 0x910003FDu);
        if (frame_bytes <= 4095) {
            emit_sub_imm(&cg, SP, SP, (uint16_t)frame_bytes);
        } else {
            emit_mov_imm64(&cg, X10, (uint64_t)frame_bytes);
            emit32(&cg, 0xCB2A63FFu);
        }

        if (is_main) {
            emit_store_fp(&cg, X19, -8);
            emit_store_fp(&cg, X20, -16);
            emit_store_fp(&cg, X21, -24);
            emit_store_fp(&cg, X22, -32);
            /* X22 = (X0 > 0x10000) ? X0 : 0 (JIT passes ZaxGuiVTable* in X0) */
            emit_mov_imm64(&cg, X9, 0x10000);
            emit32(&cg, 0xEB09001Fu); /* CMP X0, X9 */
            uint32_t l_has_vt = new_label(&cg), l_vt_done = new_label(&cg);
            emit_bcond(&cg, COND_GT, l_has_vt);
            emit_mov_imm64(&cg, X22, 0);
            emit_b(&cg, l_vt_done);
            bind_label(&cg, l_has_vt);
            emit_mov_reg(&cg, X22, X0);
            bind_label(&cg, l_vt_done);
            emit_mov_imm64(&cg, X19, 0);
            emit_mov_imm64(&cg, X20, 0);
            emit_mov_imm64(&cg, X21, 0);
            if (prog->global_count > 0) {
                emit_mov_imm64(&cg, X0, prog->global_count);
                emit_bl_offset(&cg, cg.helper_alloc);
                emit_mov_reg(&cg, X21, X0);
                for (uint32_t g = 0; g < prog->global_count; g++) {
                    if (prog->globals[g].init_val != 0) {
                        emit_mov_imm64(&cg, X0, (uint64_t)prog->globals[g].init_val);
                        emit_mov_imm64(&cg, X9, (uint64_t)g * 8ULL);
                        emit32(&cg, 0xF8296AA0u);
                    }
                }
            }
        }

        for (uint32_t p = 0; p < f->arity && p < 8; p++) {
            int32_t base = is_main ? -32 : 0;
            int32_t poff = base - (int32_t)((p + 1) * 8);
            emit_store_fp(&cg, (uint8_t)p, poff);
        }

        int32_t hc = cg.next_fp_off - 8;
        int32_t hfc = cg.next_fp_off - (int32_t)(hidden_count * 8) - 32;
        gen_block(&cg, &f->body, &hfc, &hc);

        bind_label(&cg, cg.ret_label);
        if (is_main) {
            emit_load_fp(&cg, X19, -8);
            emit_load_fp(&cg, X20, -16);
            emit_load_fp(&cg, X21, -24);
            emit_load_fp(&cg, X22, -32);
        }
        emit32(&cg, 0x910003BFu);
        emit32(&cg, 0xA8C17BFDu);
        emit32(&cg, 0xD65F03C0u);
    }

    for (uint32_t i = 0; i < cg.patch_count; i++) {
        Patch *p = &cg.patches[i];
        uint32_t target_off = (p->target_id < 0)
            ? cg.func_offsets[(-p->target_id) - 1]
            : cg.labels[p->target_id];
        int32_t byte_diff = (int32_t)target_off - (int32_t)p->offset;
        int32_t insn_diff = byte_diff / 4;
        uint32_t insn;
        memcpy(&insn, out->code + p->offset, 4);

        if (p->is_adr) {
            insn |= (((uint32_t)byte_diff & 3u) << 29) |
                    ((((uint32_t)byte_diff >> 2) & 0x7FFFFu) << 5);
        } else if (p->is_cond) {
            insn = 0x54000000u | (((uint32_t)insn_diff & 0x7FFFFu) << 5) | p->cond;
        } else if (p->is_cbz || p->is_cbnz) {
            insn = (p->is_cbz ? 0xB4000000u : 0xB5000000u) |
                   (((uint32_t)insn_diff & 0x7FFFFu) << 5) | p->reg;
        } else {
            insn = (insn & 0xFC000000u) | ((uint32_t)insn_diff & 0x03FFFFFFu);
        }
        memcpy(out->code + p->offset, &insn, 4);
    }

    free(cg.labels);
    free(cg.patches);
    return true;
}
