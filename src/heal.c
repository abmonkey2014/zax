#include "zax.h"
#include <stdarg.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static int levenshtein(const char *a, uint32_t alen, const char *b, uint32_t blen) {
    if (alen > 32 || blen > 32) return 99;
    int dp[33][33];
    for (uint32_t i = 0; i <= alen; i++) dp[i][0] = (int)i;
    for (uint32_t j = 0; j <= blen; j++) dp[0][j] = (int)j;
    for (uint32_t i = 1; i <= alen; i++) {
        for (uint32_t j = 1; j <= blen; j++) {
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            int del = dp[i - 1][j] + 1;
            int ins = dp[i][j - 1] + 1;
            int sub = dp[i - 1][j - 1] + cost;
            int m = del < ins ? del : ins;
            dp[i][j] = m < sub ? m : sub;
        }
    }
    return dp[alen][blen];
}

typedef struct {
    const char *names[256];
    uint32_t lens[256];
    uint32_t count;
} VarScope;

static bool scope_has(const VarScope *s, const char *name, uint32_t len) {
    for (uint32_t i = 0; i < s->count; i++) {
        if (s->lens[i] == len && memcmp(s->names[i], name, len) == 0) return true;
    }
    return false;
}

static void scope_add(VarScope *s, const char *name, uint32_t len) {
    if (scope_has(s, name, len) || s->count >= 256) return;
    s->names[s->count] = name;
    s->lens[s->count] = len;
    s->count++;
}

static const char *scope_fuzzy(const VarScope *s, const char *name, uint32_t len, uint32_t *out_len) {
    int best = 3;
    int best_idx = -1;
    for (uint32_t i = 0; i < s->count; i++) {
        int d = levenshtein(name, len, s->names[i], s->lens[i]);
        if (d < best) {
            best = d;
            best_idx = (int)i;
        }
    }
    if (best_idx >= 0) {
        *out_len = s->lens[best_idx];
        return s->names[best_idx];
    }
    return NULL;
}

static const ZaxFunc *find_func(const ZaxProgram *prog, const char *name, uint32_t len) {
    for (uint32_t i = 0; i < prog->func_count; i++) {
        if (prog->funcs[i].name_len == len &&
            memcmp(prog->funcs[i].name, name, len) == 0) {
            return &prog->funcs[i];
        }
    }
    return NULL;
}

static const ZaxFunc *fuzzy_func(const ZaxProgram *prog, const char *name, uint32_t len) {
    int best = 3;
    int best_idx = -1;
    for (uint32_t i = 0; i < prog->func_count; i++) {
        int d = levenshtein(name, len, prog->funcs[i].name, prog->funcs[i].name_len);
        if (d < best) {
            best = d;
            best_idx = (int)i;
        }
    }
    return best_idx >= 0 ? &prog->funcs[best_idx] : NULL;
}

static void heal_expr(ZaxArena *arena, ZaxProgram *prog, VarScope *scope,
                      ZaxExpr *e, ZaxHealLog *log) {
    if (!e) return;
    switch (e->kind) {
        case EXPR_INT:
        case EXPR_ERR:
        case EXPR_CLK:
        case EXPR_RND:
        case EXPR_STRLIT:
        case EXPR_READ_I:
        case EXPR_READ_C:
        case EXPR_WIN_POLL:
            break;
        case EXPR_WIN_OPEN:
        case EXPR_WIN_KEY:
        case EXPR_WIN_MX:
        case EXPR_WIN_MY:
        case EXPR_WIN_MB:
            heal_expr(arena, prog, scope, e->u.gui.args[0], log);
            break;
        case EXPR_WIN_CREATE:
            for (int a = 0; a < 3; a++) heal_expr(arena, prog, scope, e->u.gui.args[a], log);
            break;
        case EXPR_VAR: {
            if (!scope_has(scope, e->u.var.name, e->u.var.len)) {
                uint32_t flen = 0;
                const char *match = scope_fuzzy(scope, e->u.var.name, e->u.var.len, &flen);
                if (match) {
                    zax_heal_log_add(arena, log, HEAL_SYMBOL, e->line, e->col,
                                     e->u.var.name, match, "fuzzy-matched undeclared variable");
                    e->u.var.name = match;
                    e->u.var.len = flen;
                } else {
                    zax_heal_log_add(arena, log, HEAL_SYMBOL, e->line, e->col,
                                     e->u.var.name, "0", "replaced undeclared variable with 0");
                    e->kind = EXPR_INT;
                    e->u.ival = 0;
                }
            }
            break;
        }
        case EXPR_BINOP:
            heal_expr(arena, prog, scope, e->u.bin.lhs, log);
            heal_expr(arena, prog, scope, e->u.bin.rhs, log);
            break;
        case EXPR_UNOP:
            heal_expr(arena, prog, scope, e->u.un.sub, log);
            break;
        case EXPR_TERNARY:
        case EXPR_CLAMP:
            heal_expr(arena, prog, scope, e->u.tri.a, log);
            heal_expr(arena, prog, scope, e->u.tri.b, log);
            heal_expr(arena, prog, scope, e->u.tri.c, log);
            break;
        case EXPR_MIN:
        case EXPR_MAX:
        case EXPR_LOAD:
        case EXPR_LOAD_B:
        case EXPR_MEMEQ:
            heal_expr(arena, prog, scope, e->u.mem.a, log);
            heal_expr(arena, prog, scope, e->u.mem.b, log);
            break;
        case EXPR_ABS:
        case EXPR_POPCNT:
        case EXPR_CLZ:
        case EXPR_CTZ:
        case EXPR_ALLOC:
        case EXPR_ALLOC_B:
        case EXPR_LEN:
            heal_expr(arena, prog, scope, e->u.mem.a, log);
            break;
        case EXPR_CALL: {
            for (uint32_t i = 0; i < e->u.call.nargs; i++) {
                heal_expr(arena, prog, scope, e->u.call.args[i], log);
            }
            const ZaxFunc *f = find_func(prog, e->u.call.fn, e->u.call.fn_len);
            if (!f) {
                f = fuzzy_func(prog, e->u.call.fn, e->u.call.fn_len);
                if (f) {
                    zax_heal_log_add(arena, log, HEAL_SYMBOL, e->line, e->col,
                                     e->u.call.fn, f->name, "fuzzy-matched undefined function");
                    e->u.call.fn = f->name;
                    e->u.call.fn_len = f->name_len;
                } else {
                    zax_heal_log_add(arena, log, HEAL_SYMBOL, e->line, e->col,
                                     e->u.call.fn, "0", "replaced undefined function call with 0");
                    e->kind = EXPR_INT;
                    e->u.ival = 0;
                    break;
                }
            }
            if (e->u.call.nargs != f->arity) {
                char obuf[32], fbuf[32];
                snprintf(obuf, sizeof(obuf), "%u args", e->u.call.nargs);
                snprintf(fbuf, sizeof(fbuf), "%u args", f->arity);
                zax_heal_log_add(arena, log, HEAL_ARITY, e->line, e->col,
                                 obuf, fbuf, "repaired call arity mismatch");
                if (e->u.call.nargs < f->arity) {
                    ZaxExpr **nargs = (ZaxExpr **)zax_arena_alloc(arena, f->arity * sizeof(ZaxExpr *));
                    for (uint32_t i = 0; i < e->u.call.nargs; i++) nargs[i] = e->u.call.args[i];
                    for (uint32_t i = e->u.call.nargs; i < f->arity; i++) {
                        ZaxExpr *z = (ZaxExpr *)zax_arena_alloc(arena, sizeof(ZaxExpr));
                        z->kind = EXPR_INT;
                        z->u.ival = 0;
                        nargs[i] = z;
                    }
                    e->u.call.args = nargs;
                }
                e->u.call.nargs = f->arity;
            }
            break;
        }
    }
}

static void heal_block(ZaxArena *arena, ZaxProgram *prog, VarScope *scope,
                       ZaxStmtBlock *blk, ZaxHealLog *log) {
    for (uint32_t i = 0; i < blk->count; i++) {
        ZaxStmt *s = blk->items[i];
        switch (s->kind) {
            case STMT_LET:
                heal_expr(arena, prog, scope, s->u.assign.val, log);
                scope_add(scope, s->u.assign.name, s->u.assign.len);
                break;
            case STMT_SET:
                heal_expr(arena, prog, scope, s->u.assign.val, log);
                if (!scope_has(scope, s->u.assign.name, s->u.assign.len)) {
                    uint32_t flen = 0;
                    const char *match = scope_fuzzy(scope, s->u.assign.name, s->u.assign.len, &flen);
                    if (match && levenshtein(s->u.assign.name, s->u.assign.len, match, flen) == 1) {
                        zax_heal_log_add(arena, log, HEAL_SYMBOL, s->line, s->col,
                                         s->u.assign.name, match, "fuzzy-matched assignment target");
                        s->u.assign.name = match;
                        s->u.assign.len = flen;
                    } else {
                        zax_heal_log_add(arena, log, HEAL_SYMBOL, s->line, s->col,
                                         "S", "L", "auto-declared undeclared variable in S");
                        s->kind = STMT_LET;
                        scope_add(scope, s->u.assign.name, s->u.assign.len);
                    }
                }
                break;
            case STMT_RET:
                heal_expr(arena, prog, scope, s->u.ret.val, log);
                break;
            case STMT_IF:
                heal_expr(arena, prog, scope, s->u.if_s.cond, log);
                heal_block(arena, prog, scope, &s->u.if_s.then_blk, log);
                heal_block(arena, prog, scope, &s->u.if_s.else_blk, log);
                break;
            case STMT_WHILE:
                heal_expr(arena, prog, scope, s->u.while_s.cond, log);
                heal_block(arena, prog, scope, &s->u.while_s.body, log);
                break;
            case STMT_WATCHDOG:
            case STMT_REPEAT:
                if (s->kind == STMT_WATCHDOG) heal_expr(arena, prog, scope, s->u.while_s.max_iters, log);
                heal_expr(arena, prog, scope, s->u.while_s.cond, log);
                heal_block(arena, prog, scope, &s->u.while_s.body, log);
                break;
            case STMT_SWITCH:
                heal_expr(arena, prog, scope, s->u.switch_s.val, log);
                for (uint32_t c = 0; c < s->u.switch_s.case_count; c++) {
                    heal_block(arena, prog, scope, &s->u.switch_s.case_blks[c], log);
                }
                heal_block(arena, prog, scope, &s->u.switch_s.def_blk, log);
                break;
            case STMT_FOR:
                heal_expr(arena, prog, scope, s->u.for_s.start, log);
                heal_expr(arena, prog, scope, s->u.for_s.end, log);
                scope_add(scope, s->u.for_s.var, s->u.for_s.var_len);
                heal_block(arena, prog, scope, &s->u.for_s.body, log);
                break;
            case STMT_BREAK:
            case STMT_CONTINUE:
            case STMT_PRINT_NL:
            case STMT_PRINT_S:
                break;
            case STMT_HEAL:
                heal_block(arena, prog, scope, &s->u.heal_s.try_blk, log);
                heal_block(arena, prog, scope, &s->u.heal_s.heal_blk, log);
                break;
            case STMT_THROW:
            case STMT_EXIT:
                heal_expr(arena, prog, scope, s->u.throw_s.code, log);
                break;
            case STMT_ASSERT:
                heal_expr(arena, prog, scope, s->u.assert_s.cond, log);
                heal_block(arena, prog, scope, &s->u.assert_s.fallback, log);
                break;
            case STMT_PRINT_I:
            case STMT_PRINT_C:
            case STMT_PRINT_B:
                heal_expr(arena, prog, scope, s->u.print_i.val, log);
                break;
            case STMT_STORE:
            case STMT_STORE_B:
            case STMT_MEMCPY:
                heal_expr(arena, prog, scope, s->u.store.ptr, log);
                heal_expr(arena, prog, scope, s->u.store.idx, log);
                heal_expr(arena, prog, scope, s->u.store.val, log);
                break;
            case STMT_WIN_CLOSE:
            case STMT_WIN_FLIP:
                heal_expr(arena, prog, scope, s->u.gui_s.args[0], log);
                break;
            case STMT_WIN_CLS:
                heal_expr(arena, prog, scope, s->u.gui_s.args[0], log);
                heal_expr(arena, prog, scope, s->u.gui_s.args[1], log);
                break;
            case STMT_WIN_PIX:
                for (int a = 0; a < 4; a++) heal_expr(arena, prog, scope, s->u.gui_s.args[a], log);
                break;
            case STMT_WIN_TEXT:
                for (int a = 0; a < 5; a++) heal_expr(arena, prog, scope, s->u.gui_s.args[a], log);
                break;
            case STMT_WIN_RECT:
            case STMT_WIN_LINE:
                for (int a = 0; a < 6; a++) heal_expr(arena, prog, scope, s->u.gui_s.args[a], log);
                break;
            case STMT_EXPR:
                heal_expr(arena, prog, scope, s->u.expr_s.expr, log);
                break;
        }
    }
}

void zax_heal_program(ZaxArena *arena, ZaxProgram *prog, ZaxHealLog *log) {
    if (prog->func_count == 0) {
        ZaxFunc *f = (ZaxFunc *)zax_arena_alloc(arena, sizeof(ZaxFunc));
        f->name = "main";
        f->name_len = 4;
        f->arity = 0;
        f->ret_type = TY_I64;
        ZaxStmt *ret = (ZaxStmt *)zax_arena_alloc(arena, sizeof(ZaxStmt));
        ret->kind = STMT_RET;
        ret->u.ret.val = (ZaxExpr *)zax_arena_alloc(arena, sizeof(ZaxExpr));
        ret->u.ret.val->kind = EXPR_INT;
        ret->u.ret.val->u.ival = 0;
        f->body.items = (ZaxStmt **)zax_arena_alloc(arena, sizeof(ZaxStmt *));
        f->body.items[0] = ret;
        f->body.count = 1;
        f->body.cap = 1;
        prog->funcs = f;
        prog->func_count = 1;
        prog->func_cap = 1;
        zax_heal_log_add(arena, log, HEAL_ENTRY, 1, 1, "<empty>", "@F main 0 i { R 0 }",
                         "synthesized empty main entry");
        return;
    }

    bool has_main = false;
    for (uint32_t i = 0; i < prog->func_count; i++) {
        ZaxFunc *f = &prog->funcs[i];
        if (f->name_len == 4 && memcmp(f->name, "main", 4) == 0) {
            has_main = true;
        }
        if (f->has_checksum && f->expected_checksum != f->actual_checksum) {
            char obuf[16], fbuf[16];
            snprintf(obuf, sizeof(obuf), "#%04x", f->expected_checksum);
            snprintf(fbuf, sizeof(fbuf), "#%04x", f->actual_checksum);
            zax_heal_log_add(arena, log, HEAL_CHECKSUM, f->line, f->col,
                             obuf, fbuf, "block checksum mismatch (updated)");
            f->expected_checksum = f->actual_checksum;
        }

        VarScope scope = {0};
        for (uint32_t g = 0; g < prog->global_count; g++) {
            scope_add(&scope, prog->globals[g].name, prog->globals[g].len);
        }
        for (uint32_t p = 0; p < f->arity; p++) {
            scope_add(&scope, f->params[p].name, f->params[p].len);
        }
        heal_block(arena, prog, &scope, &f->body, log);

        if (f->body.count == 0 || f->body.items[f->body.count - 1]->kind != STMT_RET) {
            ZaxStmt *ret = (ZaxStmt *)zax_arena_alloc(arena, sizeof(ZaxStmt));
            ret->kind = STMT_RET;
            ret->line = f->line;
            ret->col = f->col;
            ret->u.ret.val = (ZaxExpr *)zax_arena_alloc(arena, sizeof(ZaxExpr));
            ret->u.ret.val->kind = EXPR_INT;
            ret->u.ret.val->u.ival = 0;
            uint32_t ncap = f->body.count + 1;
            ZaxStmt **items = (ZaxStmt **)zax_arena_alloc(arena, ncap * sizeof(ZaxStmt *));
            if (f->body.count) memcpy(items, f->body.items, f->body.count * sizeof(ZaxStmt *));
            items[f->body.count++] = ret;
            f->body.items = items;
            f->body.cap = ncap;
            zax_heal_log_add(arena, log, HEAL_RETURN, f->line, f->col,
                             "<missing>", "R 0", "appended missing return statement");
        }
    }

    if (!has_main) {
        ZaxFunc *last = &prog->funcs[prog->func_count - 1];
        zax_heal_log_add(arena, log, HEAL_ENTRY, last->line, last->col,
                         last->name, "main", "promoted function to main entry");
        last->name = "main";
        last->name_len = 4;
    }
}

/* =========================================================================
 * Canonical ZAX Source Emitter (for --emit-healed)
 * ========================================================================= */
typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_append(StrBuf *sb, const char *s, size_t n) {
    if (sb->len + n + 1 > sb->cap) {
        size_t ncap = sb->cap ? sb->cap * 2 : 1024;
        while (ncap < sb->len + n + 1) ncap *= 2;
        sb->buf = (char *)realloc(sb->buf, ncap);
        sb->cap = ncap;
    }
    memcpy(sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = '\0';
}

static void sb_printf(StrBuf *sb, const char *fmt, ...) {
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0) sb_append(sb, tmp, (size_t)n);
}

static const char *op_str(ZaxTokKind k) {
    switch (k) {
        case TOK_PLUS: return "+"; case TOK_MINUS: return "-";
        case TOK_MUL: return "*"; case TOK_DIV: return "/"; case TOK_MOD: return "%";
        case TOK_AND: return "&"; case TOK_OR: return "|"; case TOK_XOR: return "^";
        case TOK_SHL: return "<<"; case TOK_SHR: return ">>";
        case TOK_EQ: return "="; case TOK_NEQ: return "!=";
        case TOK_LT: return "<"; case TOK_GT: return ">";
        case TOK_LTE: return "<="; case TOK_GTE: return ">=";
        case TOK_LAND: return "&&"; case TOK_LOR: return "||";
        case TOK_NOT: return "!"; case TOK_BNOT: return "~"; case TOK_NEG: return "_";
        default: return "+";
    }
}

static void emit_expr(StrBuf *sb, const ZaxExpr *e) {
    switch (e->kind) {
        case EXPR_INT: sb_printf(sb, "%lld", (long long)e->u.ival); break;
        case EXPR_ERR: sb_append(sb, "E", 1); break;
        case EXPR_CLK: sb_append(sb, "Clk", 3); break;
        case EXPR_WIN_POLL: sb_append(sb, "Wpoll", 5); break;
        case EXPR_WIN_OPEN: sb_append(sb, "Wopen ", 6); emit_expr(sb, e->u.gui.args[0]); break;
        case EXPR_WIN_KEY:  sb_append(sb, "Wkey ", 5);  emit_expr(sb, e->u.gui.args[0]); break;
        case EXPR_WIN_MX:   sb_append(sb, "Wmx ", 4);   emit_expr(sb, e->u.gui.args[0]); break;
        case EXPR_WIN_MY:   sb_append(sb, "Wmy ", 4);   emit_expr(sb, e->u.gui.args[0]); break;
        case EXPR_WIN_MB:   sb_append(sb, "Wmb ", 4);   emit_expr(sb, e->u.gui.args[0]); break;
        case EXPR_WIN_CREATE:
            sb_append(sb, "Win ", 4);
            emit_expr(sb, e->u.gui.args[0]); sb_append(sb, " ", 1);
            emit_expr(sb, e->u.gui.args[1]); sb_append(sb, " ", 1);
            emit_expr(sb, e->u.gui.args[2]);
            break;
        case EXPR_RND: sb_append(sb, "Rnd", 3); break;
        case EXPR_STRLIT:
            sb_append(sb, "Sl \"", 4);
            sb_append(sb, e->u.strlit.str, e->u.strlit.len);
            sb_append(sb, "\"", 1);
            break;
        case EXPR_MEMEQ:
            sb_append(sb, "Me ", 3);
            emit_expr(sb, e->u.mem.a); sb_append(sb, " ", 1); emit_expr(sb, e->u.mem.b);
            break;
        case EXPR_READ_I: sb_append(sb, "Ri", 2); break;
        case EXPR_READ_C: sb_append(sb, "Rc", 2); break;
        case EXPR_VAR: sb_append(sb, e->u.var.name, e->u.var.len); break;
        case EXPR_TERNARY:
            sb_append(sb, "? ", 2);
            emit_expr(sb, e->u.tri.a); sb_append(sb, " ", 1);
            emit_expr(sb, e->u.tri.b); sb_append(sb, " ", 1);
            emit_expr(sb, e->u.tri.c);
            break;
        case EXPR_CLAMP:
            sb_append(sb, "Cl ", 3);
            emit_expr(sb, e->u.tri.a); sb_append(sb, " ", 1);
            emit_expr(sb, e->u.tri.b); sb_append(sb, " ", 1);
            emit_expr(sb, e->u.tri.c);
            break;
        case EXPR_MIN:
            sb_append(sb, "Mn ", 3);
            emit_expr(sb, e->u.mem.a); sb_append(sb, " ", 1); emit_expr(sb, e->u.mem.b);
            break;
        case EXPR_MAX:
            sb_append(sb, "Mx ", 3);
            emit_expr(sb, e->u.mem.a); sb_append(sb, " ", 1); emit_expr(sb, e->u.mem.b);
            break;
        case EXPR_ABS: sb_append(sb, "Ab ", 3); emit_expr(sb, e->u.mem.a); break;
        case EXPR_POPCNT: sb_append(sb, "Pop ", 4); emit_expr(sb, e->u.mem.a); break;
        case EXPR_CLZ: sb_append(sb, "Clz ", 4); emit_expr(sb, e->u.mem.a); break;
        case EXPR_CTZ: sb_append(sb, "Ctz ", 4); emit_expr(sb, e->u.mem.a); break;
        case EXPR_ALLOC_B: sb_append(sb, "Mb ", 3); emit_expr(sb, e->u.mem.a); break;
        case EXPR_LOAD_B:
            sb_append(sb, "Gb ", 3);
            emit_expr(sb, e->u.mem.a); sb_append(sb, " ", 1); emit_expr(sb, e->u.mem.b);
            break;
        case EXPR_BINOP:
            sb_printf(sb, "%s ", op_str(e->u.bin.op));
            emit_expr(sb, e->u.bin.lhs);
            sb_append(sb, " ", 1);
            emit_expr(sb, e->u.bin.rhs);
            break;
        case EXPR_UNOP:
            sb_printf(sb, "%s ", op_str(e->u.un.op));
            emit_expr(sb, e->u.un.sub);
            break;
        case EXPR_ALLOC:
            sb_append(sb, "M ", 2);
            emit_expr(sb, e->u.mem.a);
            break;
        case EXPR_LEN:
            sb_append(sb, "N ", 2);
            emit_expr(sb, e->u.mem.a);
            break;
        case EXPR_LOAD:
            sb_append(sb, "G ", 2);
            emit_expr(sb, e->u.mem.a);
            sb_append(sb, " ", 1);
            emit_expr(sb, e->u.mem.b);
            break;
        case EXPR_CALL:
            sb_append(sb, "C ", 2);
            sb_append(sb, e->u.call.fn, e->u.call.fn_len);
            sb_append(sb, "(", 1);
            for (uint32_t i = 0; i < e->u.call.nargs; i++) {
                if (i) sb_append(sb, " ", 1);
                emit_expr(sb, e->u.call.args[i]);
            }
            sb_append(sb, ")", 1);
            break;
    }
}

static void emit_block(StrBuf *sb, const ZaxStmtBlock *blk, int indent) {
    sb_append(sb, "{\n", 2);
    for (uint32_t i = 0; i < blk->count; i++) {
        for (int k = 0; k < indent + 2; k++) sb_append(sb, " ", 1);
        const ZaxStmt *s = blk->items[i];
        switch (s->kind) {
            case STMT_LET:
                sb_append(sb, "L ", 2);
                sb_append(sb, s->u.assign.name, s->u.assign.len);
                sb_append(sb, " ", 1);
                emit_expr(sb, s->u.assign.val);
                break;
            case STMT_SET:
                sb_append(sb, "S ", 2);
                sb_append(sb, s->u.assign.name, s->u.assign.len);
                sb_append(sb, " ", 1);
                emit_expr(sb, s->u.assign.val);
                break;
            case STMT_RET:
                sb_append(sb, "R ", 2);
                emit_expr(sb, s->u.ret.val);
                break;
            case STMT_IF:
                sb_append(sb, "I ", 2);
                emit_expr(sb, s->u.if_s.cond);
                sb_append(sb, " ", 1);
                emit_block(sb, &s->u.if_s.then_blk, indent + 2);
                if (s->u.if_s.else_blk.count > 0) {
                    sb_append(sb, " ", 1);
                    emit_block(sb, &s->u.if_s.else_blk, indent + 2);
                }
                break;
            case STMT_WHILE:
                sb_append(sb, "W ", 2);
                emit_expr(sb, s->u.while_s.cond);
                sb_append(sb, " ", 1);
                emit_block(sb, &s->u.while_s.body, indent + 2);
                break;
            case STMT_WATCHDOG:
                sb_append(sb, "Wl ", 3);
                emit_expr(sb, s->u.while_s.max_iters);
                sb_append(sb, " ", 1);
                emit_expr(sb, s->u.while_s.cond);
                sb_append(sb, " ", 1);
                emit_block(sb, &s->u.while_s.body, indent + 2);
                break;
            case STMT_REPEAT:
                sb_append(sb, "Rep ", 4);
                emit_expr(sb, s->u.while_s.cond);
                sb_append(sb, " ", 1);
                emit_block(sb, &s->u.while_s.body, indent + 2);
                break;
            case STMT_SWITCH:
                sb_append(sb, "J ", 2);
                emit_expr(sb, s->u.switch_s.val);
                sb_append(sb, " {\n", 3);
                for (uint32_t c = 0; c < s->u.switch_s.case_count; c++) {
                    for (int k = 0; k < indent + 4; k++) sb_append(sb, " ", 1);
                    sb_printf(sb, "%lld ", (long long)s->u.switch_s.case_vals[c]);
                    emit_block(sb, &s->u.switch_s.case_blks[c], indent + 4);
                    sb_append(sb, "\n", 1);
                }
                if (s->u.switch_s.def_blk.count > 0) {
                    for (int k = 0; k < indent + 4; k++) sb_append(sb, " ", 1);
                    sb_append(sb, "_ ", 2);
                    emit_block(sb, &s->u.switch_s.def_blk, indent + 4);
                    sb_append(sb, "\n", 1);
                }
                for (int k = 0; k < indent + 2; k++) sb_append(sb, " ", 1);
                sb_append(sb, "}", 1);
                break;
            case STMT_PRINT_B:
                sb_append(sb, "Pb ", 3);
                emit_expr(sb, s->u.print_i.val);
                break;
            case STMT_MEMCPY:
                sb_append(sb, "Mc ", 3);
                emit_expr(sb, s->u.store.ptr); sb_append(sb, " ", 1);
                emit_expr(sb, s->u.store.idx); sb_append(sb, " ", 1);
                emit_expr(sb, s->u.store.val);
                break;
            case STMT_WIN_CLOSE: sb_append(sb, "Wclose ", 7); emit_expr(sb, s->u.gui_s.args[0]); break;
            case STMT_WIN_FLIP:  sb_append(sb, "Wflip ", 6);  emit_expr(sb, s->u.gui_s.args[0]); break;
            case STMT_WIN_CLS:
                sb_append(sb, "Wcls ", 5);
                emit_expr(sb, s->u.gui_s.args[0]); sb_append(sb, " ", 1);
                emit_expr(sb, s->u.gui_s.args[1]);
                break;
            case STMT_WIN_PIX:
                sb_append(sb, "Wpix", 4);
                for (int a = 0; a < 4; a++) { sb_append(sb, " ", 1); emit_expr(sb, s->u.gui_s.args[a]); }
                break;
            case STMT_WIN_TEXT:
                sb_append(sb, "Wtext", 5);
                for (int a = 0; a < 5; a++) { sb_append(sb, " ", 1); emit_expr(sb, s->u.gui_s.args[a]); }
                break;
            case STMT_WIN_RECT:
                sb_append(sb, "Wrect", 5);
                for (int a = 0; a < 6; a++) { sb_append(sb, " ", 1); emit_expr(sb, s->u.gui_s.args[a]); }
                break;
            case STMT_WIN_LINE:
                sb_append(sb, "Wline", 5);
                for (int a = 0; a < 6; a++) { sb_append(sb, " ", 1); emit_expr(sb, s->u.gui_s.args[a]); }
                break;
            case STMT_FOR:
                sb_append(sb, "F ", 2);
                sb_append(sb, s->u.for_s.var, s->u.for_s.var_len);
                sb_append(sb, " ", 1);
                emit_expr(sb, s->u.for_s.start);
                sb_append(sb, " ", 1);
                emit_expr(sb, s->u.for_s.end);
                sb_append(sb, " ", 1);
                emit_block(sb, &s->u.for_s.body, indent + 2);
                break;
            case STMT_BREAK: sb_append(sb, "B", 1); break;
            case STMT_CONTINUE: sb_append(sb, "K", 1); break;
            case STMT_PRINT_C:
                sb_append(sb, "Pc ", 3);
                emit_expr(sb, s->u.print_i.val);
                break;
            case STMT_PRINT_NL: sb_append(sb, "Pn", 2); break;
            case STMT_STORE_B:
                sb_append(sb, "Qb ", 3);
                emit_expr(sb, s->u.store.ptr);
                sb_append(sb, " ", 1);
                emit_expr(sb, s->u.store.idx);
                sb_append(sb, " ", 1);
                emit_expr(sb, s->u.store.val);
                break;
            case STMT_EXIT:
                sb_append(sb, "Exit ", 5);
                emit_expr(sb, s->u.throw_s.code);
                break;
            case STMT_HEAL:
                sb_append(sb, "H ", 2);
                emit_block(sb, &s->u.heal_s.try_blk, indent + 2);
                sb_append(sb, " ", 1);
                emit_block(sb, &s->u.heal_s.heal_blk, indent + 2);
                break;
            case STMT_THROW:
                sb_append(sb, "T ", 2);
                emit_expr(sb, s->u.throw_s.code);
                break;
            case STMT_ASSERT:
                sb_append(sb, "A ", 2);
                emit_expr(sb, s->u.assert_s.cond);
                sb_append(sb, " ", 1);
                emit_block(sb, &s->u.assert_s.fallback, indent + 2);
                break;
            case STMT_PRINT_I:
                sb_append(sb, "P ", 2);
                emit_expr(sb, s->u.print_i.val);
                break;
            case STMT_PRINT_S:
                sb_append(sb, "Ps \"", 4);
                sb_append(sb, s->u.print_s.str, s->u.print_s.len);
                sb_append(sb, "\"", 1);
                break;
            case STMT_STORE:
                sb_append(sb, "Q ", 2);
                emit_expr(sb, s->u.store.ptr);
                sb_append(sb, " ", 1);
                emit_expr(sb, s->u.store.idx);
                sb_append(sb, " ", 1);
                emit_expr(sb, s->u.store.val);
                break;
            case STMT_EXPR:
                sb_append(sb, "X ", 2);
                emit_expr(sb, s->u.expr_s.expr);
                break;
        }
        sb_append(sb, "\n", 1);
    }
    for (int k = 0; k < indent; k++) sb_append(sb, " ", 1);
    sb_append(sb, "}", 1);
}

void zax_emit_healed_source(const ZaxProgram *prog, char **out_buf, size_t *out_len) {
    StrBuf sb = {0};
    for (uint32_t g = 0; g < prog->global_count; g++) {
        sb_printf(&sb, "@G %.*s %lld\n", (int)prog->globals[g].len,
                  prog->globals[g].name, (long long)prog->globals[g].init_val);
    }
    for (uint32_t i = 0; i < prog->func_count; i++) {
        const ZaxFunc *f = &prog->funcs[i];
        const char *rty = f->ret_type == TY_PTR ? "p" : (f->ret_type == TY_VOID ? "v" : "i");
        sb_printf(&sb, "@F %.*s %u %s", (int)f->name_len, f->name, f->arity, rty);
        for (uint32_t p = 0; p < f->arity; p++) {
            const char *pty = f->params[p].type == TY_PTR ? "p" : "i";
            sb_printf(&sb, " %s:%.*s", pty, (int)f->params[p].len, f->params[p].name);
        }
        sb_append(&sb, " ", 1);
        emit_block(&sb, &f->body, 0);
        sb_append(&sb, "\n", 1);
    }
    *out_buf = sb.buf;
    *out_len = sb.len;
}
