#include "zax.h"
#include <string.h>
#include <stdio.h>

typedef struct {
    ZaxArena *arena;
    const ZaxToken *toks;
    size_t count;
    size_t pos;
    ZaxHealLog *log;
} Parser;

static inline const ZaxToken *peek(Parser *p) {
    return p->pos < p->count ? &p->toks[p->pos] : &p->toks[p->count - 1];
}

static inline const ZaxToken *advance(Parser *p) {
    const ZaxToken *t = peek(p);
    if (p->pos + 1 < p->count) p->pos++;
    return t;
}

static inline bool tok_eq(const ZaxToken *t, const char *s) {
    size_t slen = strlen(s);
    return t->kind == TOK_IDENT && t->len == slen && memcmp(t->ptr, s, slen) == 0;
}

static bool is_stmt_start(const ZaxToken *t) {
    if (t->kind == TOK_AT_F || t->kind == TOK_AT_G ||
        t->kind == TOK_RBRACE || t->kind == TOK_EOF) return true;
    if (t->kind != TOK_IDENT) return false;
    return tok_eq(t, "L") || tok_eq(t, "S") || tok_eq(t, "R") ||
           tok_eq(t, "I") || tok_eq(t, "W") || tok_eq(t, "Wl") ||
           tok_eq(t, "F") || tok_eq(t, "Rep") || tok_eq(t, "J") ||
           tok_eq(t, "B") || tok_eq(t, "K") ||
           tok_eq(t, "H") || tok_eq(t, "T") || tok_eq(t, "A") ||
           tok_eq(t, "P") || tok_eq(t, "Pc") || tok_eq(t, "Pn") ||
           tok_eq(t, "Ps") || tok_eq(t, "Pb") || tok_eq(t, "Q") || tok_eq(t, "Qb") ||
           tok_eq(t, "Mc") || tok_eq(t, "Exit") || tok_eq(t, "X") ||
           tok_eq(t, "Wclose") || tok_eq(t, "Wcls") || tok_eq(t, "Wpix") ||
           tok_eq(t, "Wrect") || tok_eq(t, "Wline") || tok_eq(t, "Wtext") ||
           tok_eq(t, "Wflip") ||
           t->kind == TOK_PLUSEQ || t->kind == TOK_MINUSEQ || t->kind == TOK_MULEQ ||
           t->kind == TOK_INC || t->kind == TOK_DEC;
}

static ZaxExpr *make_int_expr(Parser *p, int64_t val, uint32_t line, uint32_t col) {
    ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
    e->kind = EXPR_INT;
    e->line = line;
    e->col = col;
    e->u.ival = val;
    return e;
}

static ZaxExpr *parse_expr(Parser *p);

static bool is_binop(ZaxTokKind k) {
    switch (k) {
        case TOK_PLUS: case TOK_MINUS: case TOK_MUL: case TOK_DIV: case TOK_MOD:
        case TOK_AND: case TOK_OR: case TOK_XOR: case TOK_SHL: case TOK_SHR:
        case TOK_EQ: case TOK_NEQ: case TOK_LT: case TOK_GT: case TOK_LTE: case TOK_GTE:
        case TOK_LAND: case TOK_LOR:
            return true;
        default:
            return false;
    }
}

static bool is_unop(ZaxTokKind k) {
    return k == TOK_NOT || k == TOK_BNOT || k == TOK_NEG;
}

static ZaxExpr *parse_expr(Parser *p) {
    const ZaxToken *t = peek(p);

    if (t->kind == TOK_EOF || t->kind == TOK_RBRACE || t->kind == TOK_RPAREN ||
        t->kind == TOK_AT_F || t->kind == TOK_AT_G) {
        zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, t->line, t->col,
                         "<missing>", "0", "synthesized missing operand 0");
        return make_int_expr(p, 0, t->line, t->col);
    }

    if (t->kind == TOK_INT) {
        advance(p);
        return make_int_expr(p, t->ival, t->line, t->col);
    }

    if (t->kind == TOK_QMARK) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = EXPR_TERNARY;
        e->line = t->line;
        e->col = t->col;
        e->u.tri.a = parse_expr(p);
        e->u.tri.b = parse_expr(p);
        e->u.tri.c = parse_expr(p);
        return e;
    }

    if (is_binop(t->kind)) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = EXPR_BINOP;
        e->line = t->line;
        e->col = t->col;
        e->u.bin.op = t->kind;
        e->u.bin.lhs = parse_expr(p);
        e->u.bin.rhs = parse_expr(p);
        return e;
    }

    if (is_unop(t->kind)) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = EXPR_UNOP;
        e->line = t->line;
        e->col = t->col;
        e->u.un.op = t->kind;
        e->u.un.sub = parse_expr(p);
        return e;
    }

    if (tok_eq(t, "Wpoll")) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = EXPR_WIN_POLL; e->line = t->line; e->col = t->col;
        return e;
    }

    if (tok_eq(t, "Wopen") || tok_eq(t, "Wkey") || tok_eq(t, "Wmx") || tok_eq(t, "Wmy") || tok_eq(t, "Wmb")) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        if (tok_eq(t, "Wopen")) e->kind = EXPR_WIN_OPEN;
        else if (tok_eq(t, "Wkey")) e->kind = EXPR_WIN_KEY;
        else if (tok_eq(t, "Wmx")) e->kind = EXPR_WIN_MX;
        else if (tok_eq(t, "Wmy")) e->kind = EXPR_WIN_MY;
        else e->kind = EXPR_WIN_MB;
        e->line = t->line; e->col = t->col;
        e->u.gui.args[0] = parse_expr(p);
        return e;
    }

    if (tok_eq(t, "Win")) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = EXPR_WIN_CREATE; e->line = t->line; e->col = t->col;
        e->u.gui.args[0] = parse_expr(p);
        e->u.gui.args[1] = parse_expr(p);
        e->u.gui.args[2] = parse_expr(p);
        return e;
    }

    if (tok_eq(t, "E") || tok_eq(t, "Clk") || tok_eq(t, "Rnd") || tok_eq(t, "Ri") || tok_eq(t, "Rc")) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        if (tok_eq(t, "E")) e->kind = EXPR_ERR;
        else if (tok_eq(t, "Clk")) e->kind = EXPR_CLK;
        else if (tok_eq(t, "Rnd")) e->kind = EXPR_RND;
        else if (tok_eq(t, "Ri")) e->kind = EXPR_READ_I;
        else e->kind = EXPR_READ_C;
        e->line = t->line;
        e->col = t->col;
        return e;
    }

    if (tok_eq(t, "Sl")) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = EXPR_STRLIT;
        e->line = t->line;
        e->col = t->col;
        const ZaxToken *st = peek(p);
        if (st->kind == TOK_STR) {
            e->u.strlit.str = st->ptr;
            e->u.strlit.len = st->len;
            advance(p);
        } else {
            e->u.strlit.str = "";
            e->u.strlit.len = 0;
        }
        return e;
    }

    if (tok_eq(t, "Mn") || tok_eq(t, "Mx")) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = tok_eq(t, "Mn") ? EXPR_MIN : EXPR_MAX;
        e->line = t->line;
        e->col = t->col;
        e->u.mem.a = parse_expr(p);
        e->u.mem.b = parse_expr(p);
        return e;
    }

    if (tok_eq(t, "Ab") || tok_eq(t, "Pop") || tok_eq(t, "Clz") || tok_eq(t, "Ctz")) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        if (tok_eq(t, "Ab")) e->kind = EXPR_ABS;
        else if (tok_eq(t, "Pop")) e->kind = EXPR_POPCNT;
        else if (tok_eq(t, "Clz")) e->kind = EXPR_CLZ;
        else e->kind = EXPR_CTZ;
        e->line = t->line;
        e->col = t->col;
        e->u.mem.a = parse_expr(p);
        return e;
    }

    if (tok_eq(t, "Cl")) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = EXPR_CLAMP;
        e->line = t->line;
        e->col = t->col;
        e->u.tri.a = parse_expr(p);
        e->u.tri.b = parse_expr(p);
        e->u.tri.c = parse_expr(p);
        return e;
    }

    if (tok_eq(t, "M") || tok_eq(t, "Mb") || tok_eq(t, "N")) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = tok_eq(t, "M") ? EXPR_ALLOC : (tok_eq(t, "Mb") ? EXPR_ALLOC_B : EXPR_LEN);
        e->line = t->line;
        e->col = t->col;
        e->u.mem.a = parse_expr(p);
        return e;
    }

    if (tok_eq(t, "G") || tok_eq(t, "Gb") || tok_eq(t, "Me")) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = tok_eq(t, "G") ? EXPR_LOAD : (tok_eq(t, "Gb") ? EXPR_LOAD_B : EXPR_MEMEQ);
        e->line = t->line;
        e->col = t->col;
        e->u.mem.a = parse_expr(p);
        e->u.mem.b = parse_expr(p);
        return e;
    }

    if (tok_eq(t, "C")) {
        advance(p);
        const ZaxToken *fn = peek(p);
        const char *fname = "0";
        uint32_t flen = 1;
        if (fn->kind == TOK_IDENT || fn->kind == TOK_INT) {
            fname = zax_arena_strdup(p->arena, fn->ptr, fn->len);
            flen = fn->len;
            advance(p);
        } else {
            zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, fn->line, fn->col,
                             "<missing>", "0", "synthesized missing call target");
        }

        if (peek(p)->kind == TOK_LPAREN) {
            advance(p);
        } else {
            zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, peek(p)->line, peek(p)->col,
                             "<missing>", "(", "inserted missing '(' in call");
        }

        ZaxExpr *args_tmp[16];
        uint32_t nargs = 0;
        while (peek(p)->kind != TOK_RPAREN &&
               peek(p)->kind != TOK_RBRACE &&
               peek(p)->kind != TOK_AT_F &&
               peek(p)->kind != TOK_AT_G &&
               peek(p)->kind != TOK_EOF) {
            if (is_stmt_start(peek(p))) break;
            if (nargs < 16) {
                args_tmp[nargs++] = parse_expr(p);
            } else {
                parse_expr(p);
            }
        }
        if (peek(p)->kind == TOK_RPAREN) {
            advance(p);
        } else {
            zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, peek(p)->line, peek(p)->col,
                             "<missing>", ")", "inserted missing ')' in call");
        }

        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = EXPR_CALL;
        e->line = t->line;
        e->col = t->col;
        e->u.call.fn = fname;
        e->u.call.fn_len = flen;
        e->u.call.nargs = nargs;
        if (nargs > 0) {
            e->u.call.args = (ZaxExpr **)zax_arena_alloc(p->arena, nargs * sizeof(ZaxExpr *));
            memcpy(e->u.call.args, args_tmp, nargs * sizeof(ZaxExpr *));
        }
        return e;
    }

    if (t->kind == TOK_IDENT) {
        advance(p);
        ZaxExpr *e = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
        e->kind = EXPR_VAR;
        e->line = t->line;
        e->col = t->col;
        e->u.var.name = zax_arena_strdup(p->arena, t->ptr, t->len);
        e->u.var.len = t->len;
        return e;
    }

    advance(p);
    zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, t->line, t->col,
                     zax_arena_strdup(p->arena, t->ptr, t->len), "0",
                     "replaced unexpected token in expression with 0");
    return make_int_expr(p, 0, t->line, t->col);
}

static void block_push(ZaxArena *a, ZaxStmtBlock *blk, ZaxStmt *s) {
    if (blk->count >= blk->cap) {
        uint32_t ncap = blk->cap ? blk->cap * 2 : 16;
        ZaxStmt **items = (ZaxStmt **)zax_arena_alloc(a, ncap * sizeof(ZaxStmt *));
        if (blk->count) memcpy(items, blk->items, blk->count * sizeof(ZaxStmt *));
        blk->items = items;
        blk->cap = ncap;
    }
    blk->items[blk->count++] = s;
}

static ZaxStmtBlock parse_block(Parser *p) {
    ZaxStmtBlock blk = {0};
    if (peek(p)->kind == TOK_LBRACE) {
        advance(p);
    } else {
        zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, peek(p)->line, peek(p)->col,
                         "<missing>", "{", "inserted missing '{'");
    }

    while (peek(p)->kind != TOK_RBRACE &&
           peek(p)->kind != TOK_AT_F &&
           peek(p)->kind != TOK_AT_G &&
           peek(p)->kind != TOK_EOF) {
        const ZaxToken *t = peek(p);
        ZaxStmt *s = (ZaxStmt *)zax_arena_alloc(p->arena, sizeof(ZaxStmt));
        s->line = t->line;
        s->col = t->col;

        if (tok_eq(t, "L") || tok_eq(t, "S")) {
            s->kind = tok_eq(t, "L") ? STMT_LET : STMT_SET;
            advance(p);
            const ZaxToken *v = peek(p);
            if (v->kind == TOK_IDENT) {
                s->u.assign.name = zax_arena_strdup(p->arena, v->ptr, v->len);
                s->u.assign.len = v->len;
                advance(p);
            } else {
                s->u.assign.name = "_v";
                s->u.assign.len = 2;
                zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, v->line, v->col,
                                 "<missing>", "_v", "synthesized missing variable name");
            }
            s->u.assign.val = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "R")) {
            s->kind = STMT_RET;
            advance(p);
            if (peek(p)->kind == TOK_RBRACE || peek(p)->kind == TOK_EOF ||
                peek(p)->kind == TOK_AT_F || peek(p)->kind == TOK_AT_G) {
                s->u.ret.val = make_int_expr(p, 0, t->line, t->col);
            } else {
                s->u.ret.val = parse_expr(p);
            }
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "I")) {
            s->kind = STMT_IF;
            advance(p);
            s->u.if_s.cond = parse_expr(p);
            s->u.if_s.then_blk = parse_block(p);
            if (peek(p)->kind == TOK_LBRACE) {
                s->u.if_s.else_blk = parse_block(p);
            }
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "W")) {
            s->kind = STMT_WHILE;
            advance(p);
            s->u.while_s.cond = parse_expr(p);
            s->u.while_s.body = parse_block(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Wl")) {
            s->kind = STMT_WATCHDOG;
            advance(p);
            s->u.while_s.max_iters = parse_expr(p);
            s->u.while_s.cond = parse_expr(p);
            s->u.while_s.body = parse_block(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "F")) {
            s->kind = STMT_FOR;
            advance(p);
            const ZaxToken *v = peek(p);
            if (v->kind == TOK_IDENT) {
                s->u.for_s.var = zax_arena_strdup(p->arena, v->ptr, v->len);
                s->u.for_s.var_len = v->len;
                advance(p);
            } else {
                s->u.for_s.var = "_i";
                s->u.for_s.var_len = 2;
            }
            s->u.for_s.start = parse_expr(p);
            s->u.for_s.end = parse_expr(p);
            s->u.for_s.body = parse_block(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "B")) {
            s->kind = STMT_BREAK;
            advance(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "K")) {
            s->kind = STMT_CONTINUE;
            advance(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "H")) {
            s->kind = STMT_HEAL;
            advance(p);
            s->u.heal_s.try_blk = parse_block(p);
            if (peek(p)->kind == TOK_LBRACE) {
                s->u.heal_s.heal_blk = parse_block(p);
            }
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "T")) {
            s->kind = STMT_THROW;
            advance(p);
            s->u.throw_s.code = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "A")) {
            s->kind = STMT_ASSERT;
            advance(p);
            s->u.assert_s.cond = parse_expr(p);
            s->u.assert_s.fallback = parse_block(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "P")) {
            s->kind = STMT_PRINT_I;
            advance(p);
            s->u.print_i.val = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Pc")) {
            s->kind = STMT_PRINT_C;
            advance(p);
            s->u.print_i.val = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Pn")) {
            s->kind = STMT_PRINT_NL;
            advance(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Ps")) {
            s->kind = STMT_PRINT_S;
            advance(p);
            const ZaxToken *st = peek(p);
            if (st->kind == TOK_STR) {
                s->u.print_s.str = st->ptr;
                s->u.print_s.len = st->len;
                advance(p);
            } else {
                s->u.print_s.str = "";
                s->u.print_s.len = 0;
                zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, st->line, st->col,
                                 "<missing>", "\"\"", "synthesized missing string literal");
            }
            block_push(p->arena, &blk, s);
        } else if (t->kind == TOK_PLUSEQ || t->kind == TOK_MINUSEQ || t->kind == TOK_MULEQ ||
                   t->kind == TOK_INC || t->kind == TOK_DEC) {
            /* Desugar += x e -> S x (+ x e), ++ x -> S x (+ x 1) */
            ZaxTokKind opk = t->kind;
            advance(p);
            const ZaxToken *v = peek(p);
            const char *vname = "_v";
            uint32_t vlen = 2;
            if (v->kind == TOK_IDENT) {
                vname = zax_arena_strdup(p->arena, v->ptr, v->len);
                vlen = v->len;
                advance(p);
            }
            ZaxExpr *lhs = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
            lhs->kind = EXPR_VAR; lhs->line = t->line; lhs->col = t->col;
            lhs->u.var.name = vname; lhs->u.var.len = vlen;

            ZaxExpr *rhs = (opk == TOK_INC || opk == TOK_DEC)
                ? make_int_expr(p, 1, t->line, t->col)
                : parse_expr(p);

            ZaxExpr *bin = (ZaxExpr *)zax_arena_alloc(p->arena, sizeof(ZaxExpr));
            bin->kind = EXPR_BINOP; bin->line = t->line; bin->col = t->col;
            bin->u.bin.op = (opk == TOK_PLUSEQ || opk == TOK_INC) ? TOK_PLUS
                          : (opk == TOK_MULEQ ? TOK_MUL : TOK_MINUS);
            bin->u.bin.lhs = lhs;
            bin->u.bin.rhs = rhs;

            s->kind = STMT_SET;
            s->u.assign.name = vname;
            s->u.assign.len = vlen;
            s->u.assign.val = bin;
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Rep")) {
            s->kind = STMT_REPEAT;
            advance(p);
            s->u.while_s.cond = parse_expr(p); /* count */
            s->u.while_s.body = parse_block(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "J")) {
            s->kind = STMT_SWITCH;
            advance(p);
            s->u.switch_s.val = parse_expr(p);
            if (peek(p)->kind == TOK_LBRACE) advance(p);
            int64_t cvals[64];
            ZaxStmtBlock cblks[64];
            uint32_t ccnt = 0;
            while (peek(p)->kind != TOK_RBRACE && peek(p)->kind != TOK_EOF && peek(p)->kind != TOK_AT_F) {
                if (peek(p)->kind == TOK_NEG) {
                    advance(p);
                    s->u.switch_s.def_blk = parse_block(p);
                } else if (peek(p)->kind == TOK_INT) {
                    int64_t cv = peek(p)->ival;
                    advance(p);
                    ZaxStmtBlock cb = parse_block(p);
                    if (ccnt < 64) { cvals[ccnt] = cv; cblks[ccnt] = cb; ccnt++; }
                } else {
                    advance(p);
                }
            }
            if (peek(p)->kind == TOK_RBRACE) advance(p);
            s->u.switch_s.case_count = ccnt;
            if (ccnt > 0) {
                s->u.switch_s.case_vals = (int64_t *)zax_arena_alloc(p->arena, ccnt * sizeof(int64_t));
                s->u.switch_s.case_blks = (ZaxStmtBlock *)zax_arena_alloc(p->arena, ccnt * sizeof(ZaxStmtBlock));
                memcpy(s->u.switch_s.case_vals, cvals, ccnt * sizeof(int64_t));
                memcpy(s->u.switch_s.case_blks, cblks, ccnt * sizeof(ZaxStmtBlock));
            }
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Pb")) {
            s->kind = STMT_PRINT_B;
            advance(p);
            s->u.print_i.val = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Wclose") || tok_eq(t, "Wflip")) {
            s->kind = tok_eq(t, "Wclose") ? STMT_WIN_CLOSE : STMT_WIN_FLIP;
            advance(p);
            s->u.gui_s.args[0] = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Wcls")) {
            s->kind = STMT_WIN_CLS;
            advance(p);
            s->u.gui_s.args[0] = parse_expr(p);
            s->u.gui_s.args[1] = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Wpix")) {
            s->kind = STMT_WIN_PIX;
            advance(p);
            for (int a = 0; a < 4; a++) s->u.gui_s.args[a] = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Wrect")) {
            s->kind = STMT_WIN_RECT;
            advance(p);
            for (int a = 0; a < 6; a++) s->u.gui_s.args[a] = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Wline") || tok_eq(t, "Wtext")) {
            s->kind = tok_eq(t, "Wline") ? STMT_WIN_LINE : STMT_WIN_TEXT;
            advance(p);
            int n = (s->kind == STMT_WIN_LINE) ? 6 : 5;
            for (int a = 0; a < n; a++) s->u.gui_s.args[a] = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Mc")) {
            s->kind = STMT_MEMCPY;
            advance(p);
            s->u.store.ptr = parse_expr(p);
            s->u.store.idx = parse_expr(p);
            s->u.store.val = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Q") || tok_eq(t, "Qb")) {
            s->kind = tok_eq(t, "Q") ? STMT_STORE : STMT_STORE_B;
            advance(p);
            s->u.store.ptr = parse_expr(p);
            s->u.store.idx = parse_expr(p);
            s->u.store.val = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "Exit")) {
            s->kind = STMT_EXIT;
            advance(p);
            s->u.throw_s.code = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else if (tok_eq(t, "X")) {
            s->kind = STMT_EXPR;
            advance(p);
            s->u.expr_s.expr = parse_expr(p);
            block_push(p->arena, &blk, s);
        } else {
            if (tok_eq(t, "C")) {
                s->kind = STMT_EXPR;
                s->u.expr_s.expr = parse_expr(p);
                block_push(p->arena, &blk, s);
                zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, t->line, t->col,
                                 "C", "X C", "wrapped bare call in X statement");
            } else {
                advance(p);
                zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, t->line, t->col,
                                 zax_arena_strdup(p->arena, t->ptr, t->len), "",
                                 "skipped unexpected statement token");
            }
        }
    }

    if (peek(p)->kind == TOK_RBRACE) {
        advance(p);
    } else {
        zax_heal_log_add(p->arena, p->log, HEAL_STRUCTURAL, peek(p)->line, peek(p)->col,
                         "<missing>", "}", "inserted missing '}'");
    }
    return blk;
}

static ZaxType parse_type(const ZaxToken *t) {
    if (tok_eq(t, "p")) return TY_PTR;
    if (tok_eq(t, "v")) return TY_VOID;
    return TY_I64;
}

static uint16_t compute_fnv16(const ZaxToken *toks, size_t start, size_t end) {
    uint32_t h = 2166136261u;
    for (size_t i = start; i < end; i++) {
        for (uint32_t j = 0; j < toks[i].len; j++) {
            h ^= (uint8_t)toks[i].ptr[j];
            h *= 16777619u;
        }
    }
    return (uint16_t)((h >> 16) ^ (h & 0xFFFFu));
}

void zax_parse(ZaxArena *arena, const ZaxTokenList *tokens,
               ZaxProgram *prog, ZaxHealLog *log) {
    Parser p = { arena, tokens->items, tokens->count, 0, log };
    memset(prog, 0, sizeof(*prog));

    while (peek(&p)->kind != TOK_EOF) {
        const ZaxToken *t = peek(&p);
        if (t->kind == TOK_AT_G) {
            advance(&p);
            ZaxGlobal g = {0};
            g.line = t->line;
            g.col = t->col;
            const ZaxToken *nt = peek(&p);
            if (nt->kind == TOK_IDENT) {
                g.name = zax_arena_strdup(arena, nt->ptr, nt->len);
                g.len = nt->len;
                advance(&p);
            } else {
                g.name = "_g";
                g.len = 2;
            }
            if (peek(&p)->kind == TOK_INT) {
                g.init_val = peek(&p)->ival;
                advance(&p);
            }
            if (prog->global_count >= prog->global_cap) {
                uint32_t ncap = prog->global_cap ? prog->global_cap * 2 : 16;
                ZaxGlobal *ng = (ZaxGlobal *)zax_arena_alloc(arena, ncap * sizeof(ZaxGlobal));
                if (prog->global_count) memcpy(ng, prog->globals, prog->global_count * sizeof(ZaxGlobal));
                prog->globals = ng;
                prog->global_cap = ncap;
            }
            prog->globals[prog->global_count++] = g;
            continue;
        }

        if (t->kind != TOK_AT_F) {
            advance(&p);
            zax_heal_log_add(arena, log, HEAL_STRUCTURAL, t->line, t->col,
                             zax_arena_strdup(arena, t->ptr, t->len), "",
                             "skipped stray top-level token outside @F/@G");
            continue;
        }
        advance(&p); /* @F */

        ZaxFunc fn;
        memset(&fn, 0, sizeof(fn));
        fn.line = t->line;
        fn.col = t->col;

        const ZaxToken *nt = peek(&p);
        if (nt->kind == TOK_IDENT || nt->kind == TOK_INT) {
            fn.name = zax_arena_strdup(arena, nt->ptr, nt->len);
            fn.name_len = nt->len;
            advance(&p);
        } else {
            char tmp[32];
            snprintf(tmp, sizeof(tmp), "f%u", prog->func_count);
            fn.name = zax_arena_strdup(arena, tmp, strlen(tmp));
            fn.name_len = (uint32_t)strlen(fn.name);
            zax_heal_log_add(arena, log, HEAL_STRUCTURAL, nt->line, nt->col,
                             "<missing>", fn.name, "synthesized missing function name");
        }

        const ZaxToken *at = peek(&p);
        if (at->kind == TOK_INT) {
            fn.arity = (uint32_t)(at->ival < 0 ? 0 : (at->ival > 8 ? 8 : at->ival));
            advance(&p);
        } else {
            fn.arity = 0;
            zax_heal_log_add(arena, log, HEAL_STRUCTURAL, at->line, at->col,
                             "<missing>", "0", "synthesized missing arity 0");
        }

        const ZaxToken *rt = peek(&p);
        if (rt->kind == TOK_IDENT && (tok_eq(rt, "i") || tok_eq(rt, "p") || tok_eq(rt, "v"))) {
            fn.ret_type = parse_type(rt);
            advance(&p);
        } else {
            fn.ret_type = TY_I64;
        }

        if (fn.arity > 0) {
            fn.params = (ZaxParam *)zax_arena_alloc(arena, fn.arity * sizeof(ZaxParam));
            for (uint32_t i = 0; i < fn.arity; i++) {
                const ZaxToken *pt = peek(&p);
                if (pt->kind == TOK_LBRACE || pt->kind == TOK_HASH || pt->kind == TOK_EOF) {
                    char pbuf[16];
                    snprintf(pbuf, sizeof(pbuf), "p%u", i);
                    fn.params[i].type = TY_I64;
                    fn.params[i].name = zax_arena_strdup(arena, pbuf, strlen(pbuf));
                    fn.params[i].len = (uint32_t)strlen(fn.params[i].name);
                    zax_heal_log_add(arena, log, HEAL_ARITY, pt->line, pt->col,
                                     "<missing>", fn.params[i].name, "synthesized missing parameter");
                    continue;
                }
                fn.params[i].type = TY_I64;
                if (pt->kind == TOK_IDENT && p.pos + 1 < p.count && p.toks[p.pos + 1].kind == TOK_COLON) {
                    fn.params[i].type = parse_type(pt);
                    advance(&p);
                    advance(&p);
                    const ZaxToken *pn = peek(&p);
                    if (pn->kind == TOK_IDENT) {
                        fn.params[i].name = zax_arena_strdup(arena, pn->ptr, pn->len);
                        fn.params[i].len = pn->len;
                        advance(&p);
                    } else {
                        char pbuf[16];
                        snprintf(pbuf, sizeof(pbuf), "p%u", i);
                        fn.params[i].name = zax_arena_strdup(arena, pbuf, strlen(pbuf));
                        fn.params[i].len = (uint32_t)strlen(fn.params[i].name);
                    }
                } else if (pt->kind == TOK_IDENT) {
                    fn.params[i].name = zax_arena_strdup(arena, pt->ptr, pt->len);
                    fn.params[i].len = pt->len;
                    advance(&p);
                } else {
                    advance(&p);
                    char pbuf[16];
                    snprintf(pbuf, sizeof(pbuf), "p%u", i);
                    fn.params[i].name = zax_arena_strdup(arena, pbuf, strlen(pbuf));
                    fn.params[i].len = (uint32_t)strlen(fn.params[i].name);
                }
            }
        }

        if (peek(&p)->kind == TOK_HASH) {
            fn.has_checksum = true;
            fn.expected_checksum = (uint16_t)peek(&p)->ival;
            advance(&p);
        }

        size_t body_start = p.pos;
        fn.body = parse_block(&p);
        size_t body_end = p.pos;
        fn.actual_checksum = compute_fnv16(p.toks, body_start, body_end);

        if (prog->func_count >= prog->func_cap) {
            uint32_t ncap = prog->func_cap ? prog->func_cap * 2 : 16;
            ZaxFunc *nf = (ZaxFunc *)zax_arena_alloc(arena, ncap * sizeof(ZaxFunc));
            if (prog->func_count) memcpy(nf, prog->funcs, prog->func_count * sizeof(ZaxFunc));
            prog->funcs = nf;
            prog->func_cap = ncap;
        }
        prog->funcs[prog->func_count++] = fn;
    }
}
