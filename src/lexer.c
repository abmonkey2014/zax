#include "zax.h"
#include <stdlib.h>
#include <string.h>

static inline bool is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static inline bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static inline bool is_hex(char c) {
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static inline bool is_ident_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '$';
}

static inline bool is_ident_cont(char c) {
    return is_ident_start(c) || is_digit(c) || c == '_';
}

static void push_tok(ZaxTokenList *out, ZaxTokKind kind, const char *ptr,
                     uint32_t len, uint32_t line, uint32_t col, int64_t ival) {
    if (out->count >= out->cap) {
        size_t ncap = out->cap ? out->cap * 2 : 256;
        ZaxToken *n = (ZaxToken *)realloc(out->items, ncap * sizeof(ZaxToken));
        out->items = n;
        out->cap = ncap;
    }
    ZaxToken *t = &out->items[out->count++];
    t->kind = kind;
    t->ptr = ptr;
    t->len = len;
    t->line = line;
    t->col = col;
    t->ival = ival;
}

void zax_lex(ZaxArena *arena, const char *src, size_t len, ZaxTokenList *out) {
    out->items = NULL;
    out->count = 0;
    out->cap = 0;

    size_t i = 0;
    uint32_t line = 1;
    uint32_t col = 1;

    while (i < len) {
        char c = src[i];

        if (is_ws(c)) {
            if (c == '\n') { line++; col = 1; }
            else { col++; }
            i++;
            continue;
        }

        /* Comment ; ... */
        if (c == ';') {
            while (i < len && src[i] != '\n') i++;
            continue;
        }

        uint32_t tline = line, tcol = col;

        /* @F / @G */
        if (c == '@' && i + 1 < len && (src[i + 1] == 'F' || src[i + 1] == 'G')) {
            push_tok(out, src[i + 1] == 'F' ? TOK_AT_F : TOK_AT_G, src + i, 2, tline, tcol, 0);
            i += 2; col += 2;
            continue;
        }

        /* #hex checksum */
        if (c == '#') {
            size_t start = i;
            i++; col++;
            int64_t val = 0;
            while (i < len && is_hex(src[i])) {
                char h = src[i];
                int d = is_digit(h) ? (h - '0') : ((h | 32) - 'a' + 10);
                val = (val << 4) | d;
                i++; col++;
            }
            push_tok(out, TOK_HASH, src + start, (uint32_t)(i - start), tline, tcol, val);
            continue;
        }

        /* String literal "..." */
        if (c == '"') {
            i++; col++;
            size_t start = i;
            char *buf = (char *)zax_arena_alloc(arena, 256);
            size_t blen = 0, bcap = 256;
            while (i < len && src[i] != '"' && src[i] != '\n') {
                char ch = src[i];
                if (ch == '\\' && i + 1 < len) {
                    i++; col++;
                    char esc = src[i];
                    if (esc == 'n') ch = '\n';
                    else if (esc == 't') ch = '\t';
                    else if (esc == 'r') ch = '\r';
                    else if (esc == '\\') ch = '\\';
                    else if (esc == '"') ch = '"';
                    else ch = esc;
                }
                if (blen + 1 >= bcap) {
                    size_t ncap = bcap * 2;
                    char *nb = (char *)zax_arena_alloc(arena, ncap);
                    memcpy(nb, buf, blen);
                    buf = nb;
                    bcap = ncap;
                }
                buf[blen++] = ch;
                i++; col++;
            }
            buf[blen] = '\0';
            if (i < len && src[i] == '"') { i++; col++; }
            (void)start;
            push_tok(out, TOK_STR, buf, (uint32_t)blen, tline, tcol, 0);
            continue;
        }

        /* Integer literal (positive or negative like -42 when followed by digit) */
        if (is_digit(c) || (c == '-' && i + 1 < len && is_digit(src[i + 1]))) {
            size_t start = i;
            bool neg = false;
            if (c == '-') { neg = true; i++; col++; }
            uint64_t v = 0;
            if (i + 1 < len && src[i] == '0' && (src[i + 1] == 'x' || src[i + 1] == 'X')) {
                i += 2; col += 2;
                while (i < len && is_hex(src[i])) {
                    char h = src[i];
                    int d = is_digit(h) ? (h - '0') : ((h | 32) - 'a' + 10);
                    v = (v << 4) | (uint64_t)d;
                    i++; col++;
                }
            } else {
                while (i < len && is_digit(src[i])) {
                    v = v * 10 + (uint64_t)(src[i] - '0');
                    i++; col++;
                }
            }
            int64_t sv = neg ? -(int64_t)v : (int64_t)v;
            push_tok(out, TOK_INT, src + start, (uint32_t)(i - start), tline, tcol, sv);
            continue;
        }

        /* Identifier / Keyword */
        if (is_ident_start(c)) {
            size_t start = i;
            while (i < len && is_ident_cont(src[i])) { i++; col++; }
            push_tok(out, TOK_IDENT, src + start, (uint32_t)(i - start), tline, tcol, 0);
            continue;
        }

        /* Two-char operators */
        if (i + 1 < len) {
            char c2 = src[i + 1];
            ZaxTokKind k2 = TOK_UNKNOWN;
            if (c == '<' && c2 == '<') k2 = TOK_SHL;
            else if (c == '>' && c2 == '>') k2 = TOK_SHR;
            else if (c == '!' && c2 == '=') k2 = TOK_NEQ;
            else if (c == '<' && c2 == '=') k2 = TOK_LTE;
            else if (c == '>' && c2 == '=') k2 = TOK_GTE;
            else if (c == '&' && c2 == '&') k2 = TOK_LAND;
            else if (c == '|' && c2 == '|') k2 = TOK_LOR;
            else if (c == '+' && c2 == '=') k2 = TOK_PLUSEQ;
            else if (c == '-' && c2 == '=') k2 = TOK_MINUSEQ;
            else if (c == '*' && c2 == '=') k2 = TOK_MULEQ;
            else if (c == '+' && c2 == '+') k2 = TOK_INC;
            else if (c == '-' && c2 == '-') k2 = TOK_DEC;
            if (k2 != TOK_UNKNOWN) {
                push_tok(out, k2, src + i, 2, tline, tcol, 0);
                i += 2; col += 2;
                continue;
            }
        }

        /* Single-char tokens */
        ZaxTokKind k1 = TOK_UNKNOWN;
        switch (c) {
            case '{': k1 = TOK_LBRACE; break;
            case '}': k1 = TOK_RBRACE; break;
            case '(': k1 = TOK_LPAREN; break;
            case ')': k1 = TOK_RPAREN; break;
            case ':': k1 = TOK_COLON; break;
            case '?': k1 = TOK_QMARK; break;
            case '+': k1 = TOK_PLUS; break;
            case '-': k1 = TOK_MINUS; break;
            case '*': k1 = TOK_MUL; break;
            case '/': k1 = TOK_DIV; break;
            case '%': k1 = TOK_MOD; break;
            case '&': k1 = TOK_AND; break;
            case '|': k1 = TOK_OR; break;
            case '^': k1 = TOK_XOR; break;
            case '=': k1 = TOK_EQ; break;
            case '<': k1 = TOK_LT; break;
            case '>': k1 = TOK_GT; break;
            case '!': k1 = TOK_NOT; break;
            case '~': k1 = TOK_BNOT; break;
            case '_': k1 = TOK_NEG; break;
            default: k1 = TOK_UNKNOWN; break;
        }
        push_tok(out, k1, src + i, 1, tline, tcol, 0);
        i++; col++;
    }

    push_tok(out, TOK_EOF, src + len, 0, line, col, 0);
}
