#ifndef ZAX_H
#define ZAX_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Target Platforms
 * ========================================================================= */
typedef enum {
    ZAX_TARGET_MACOS_ARM64 = 0,
    ZAX_TARGET_MACOS_X86_64,
    ZAX_TARGET_LINUX_ARM64,
    ZAX_TARGET_LINUX_X86_64
} ZaxTarget;

/* =========================================================================
 * Arena Allocator
 * ========================================================================= */
typedef struct ZaxArenaBlock {
    struct ZaxArenaBlock *next;
    size_t cap;
    size_t used;
    uint8_t data[];
} ZaxArenaBlock;

typedef struct {
    ZaxArenaBlock *head;
    ZaxArenaBlock *curr;
} ZaxArena;

void  zax_arena_init(ZaxArena *a);
void *zax_arena_alloc(ZaxArena *a, size_t size);
char *zax_arena_strdup(ZaxArena *a, const char *s, size_t len);
void  zax_arena_free(ZaxArena *a);

/* =========================================================================
 * Lexer Tokens
 * ========================================================================= */
typedef enum {
    TOK_EOF = 0,
    TOK_AT_F,       /* @F */
    TOK_AT_G,       /* @G */
    TOK_LBRACE,     /* { */
    TOK_RBRACE,     /* } */
    TOK_LPAREN,     /* ( */
    TOK_RPAREN,     /* ) */
    TOK_COLON,      /* : */
    TOK_HASH,       /* #hex */
    TOK_QMARK,      /* ? */
    TOK_INT,        /* integer literal */
    TOK_STR,        /* "string" */
    TOK_IDENT,      /* identifier or keyword */

    /* Operators */
    TOK_PLUS,       /* + */
    TOK_MINUS,      /* - */
    TOK_MUL,        /* * */
    TOK_DIV,        /* / */
    TOK_MOD,        /* % */
    TOK_AND,        /* & */
    TOK_OR,         /* | */
    TOK_XOR,        /* ^ */
    TOK_SHL,        /* << */
    TOK_SHR,        /* >> */
    TOK_EQ,         /* = */
    TOK_NEQ,        /* != */
    TOK_LT,         /* < */
    TOK_GT,         /* > */
    TOK_LTE,        /* <= */
    TOK_GTE,        /* >= */
    TOK_LAND,       /* && */
    TOK_LOR,        /* || */
    TOK_NOT,        /* ! */
    TOK_BNOT,       /* ~ */
    TOK_NEG,        /* _ */
    TOK_PLUSEQ,     /* += */
    TOK_MINUSEQ,    /* -= */
    TOK_MULEQ,      /* *= */
    TOK_INC,        /* ++ */
    TOK_DEC,        /* -- */
    TOK_UNKNOWN
} ZaxTokKind;

typedef struct {
    ZaxTokKind kind;
    const char *ptr;
    uint32_t len;
    uint32_t line;
    uint32_t col;
    int64_t  ival;
} ZaxToken;

typedef struct {
    ZaxToken *items;
    size_t count;
    size_t cap;
} ZaxTokenList;

void zax_lex(ZaxArena *arena, const char *src, size_t len, ZaxTokenList *out);

/* =========================================================================
 * AST Nodes
 * ========================================================================= */
typedef enum {
    TY_I64 = 0,     /* i */
    TY_PTR = 1,     /* p */
    TY_VOID = 2     /* v */
} ZaxType;

typedef enum {
    EXPR_INT = 0,
    EXPR_VAR,
    EXPR_ERR,       /* E: current fault code inside H handler */
    EXPR_BINOP,
    EXPR_UNOP,
    EXPR_TERNARY,   /* ? cond t f */
    EXPR_MIN,       /* Mn a b */
    EXPR_MAX,       /* Mx a b */
    EXPR_ABS,       /* Ab a */
    EXPR_CLAMP,     /* Cl x lo hi */
    EXPR_POPCNT,    /* Pop a */
    EXPR_CLZ,       /* Clz a */
    EXPR_CTZ,       /* Ctz a */
    EXPR_CLK,       /* Clk */
    EXPR_RND,       /* Rnd */
    EXPR_READ_I,    /* Ri */
    EXPR_READ_C,    /* Rc */
    EXPR_CALL,
    EXPR_ALLOC,     /* M <count> */
    EXPR_ALLOC_B,   /* Mb <bytes> */
    EXPR_STRLIT,    /* Sl "str" */
    EXPR_LOAD,      /* G <ptr> <idx> */
    EXPR_LOAD_B,    /* Gb <ptr> <idx> */
    EXPR_MEMEQ,     /* Me a b */
    EXPR_LEN,       /* N <ptr> */
    EXPR_WIN_CREATE,/* Win w h title_buf */
    EXPR_WIN_POLL,  /* Wpoll */
    EXPR_WIN_OPEN,  /* Wopen id */
    EXPR_WIN_KEY,   /* Wkey id */
    EXPR_WIN_MX,    /* Wmx id */
    EXPR_WIN_MY,    /* Wmy id */
    EXPR_WIN_MB     /* Wmb id */
} ZaxExprKind;

typedef struct ZaxExpr ZaxExpr;
struct ZaxExpr {
    ZaxExprKind kind;
    uint32_t line;
    uint32_t col;
    union {
        int64_t ival;
        struct {
            const char *name;
            uint32_t len;
        } var;
        struct {
            ZaxTokKind op;
            ZaxExpr *lhs;
            ZaxExpr *rhs;
        } bin;
        struct {
            ZaxTokKind op;
            ZaxExpr *sub;
        } un;
        struct {
            ZaxExpr *a;
            ZaxExpr *b;
            ZaxExpr *c;
        } tri;
        struct {
            const char *fn;
            uint32_t fn_len;
            ZaxExpr **args;
            uint32_t nargs;
        } call;
        struct {
            const char *str;
            uint32_t len;
        } strlit;
        struct {
            ZaxExpr *a;
            ZaxExpr *b;
        } mem;
        struct {
            ZaxExpr *args[6];
        } gui;
    } u;
};

typedef enum {
    STMT_LET = 0,   /* L name expr */
    STMT_SET,       /* S name expr */
    STMT_RET,       /* R expr */
    STMT_IF,        /* I cond { then } [ { else } ] */
    STMT_WHILE,     /* W cond { body } */
    STMT_WATCHDOG,  /* Wl max_iters cond { body } */
    STMT_FOR,       /* F var start end { body } */
    STMT_REPEAT,    /* Rep count { body } */
    STMT_SWITCH,    /* J expr { case { ... } ... _ { ... } } */
    STMT_BREAK,     /* B */
    STMT_CONTINUE,  /* K */
    STMT_HEAL,      /* H { try } { recover } */
    STMT_THROW,     /* T expr */
    STMT_ASSERT,    /* A cond { fallback } */
    STMT_PRINT_I,   /* P expr */
    STMT_PRINT_C,   /* Pc expr */
    STMT_PRINT_NL,  /* Pn */
    STMT_PRINT_S,   /* Ps "str" */
    STMT_PRINT_B,   /* Pb ptr */
    STMT_STORE,     /* Q ptr idx val */
    STMT_STORE_B,   /* Qb ptr idx val */
    STMT_MEMCPY,    /* Mc dst src len */
    STMT_WIN_CLOSE, /* Wclose id */
    STMT_WIN_CLS,   /* Wcls id rgb */
    STMT_WIN_PIX,   /* Wpix id x y rgb */
    STMT_WIN_RECT,  /* Wrect id x y w h rgb */
    STMT_WIN_LINE,  /* Wline id x0 y0 x1 y1 rgb */
    STMT_WIN_TEXT,  /* Wtext id x y rgb str_buf */
    STMT_WIN_FLIP,  /* Wflip id */
    STMT_EXIT,      /* Exit expr */
    STMT_EXPR       /* X expr */
} ZaxStmtKind;

typedef struct ZaxStmt ZaxStmt;
typedef struct {
    ZaxStmt **items;
    uint32_t count;
    uint32_t cap;
} ZaxStmtBlock;

struct ZaxStmt {
    ZaxStmtKind kind;
    uint32_t line;
    uint32_t col;
    union {
        struct {
            const char *name;
            uint32_t len;
            ZaxExpr *val;
        } assign;
        struct {
            ZaxExpr *val;
        } ret;
        struct {
            ZaxExpr *cond;
            ZaxStmtBlock then_blk;
            ZaxStmtBlock else_blk;
        } if_s;
        struct {
            ZaxExpr *cond;
            ZaxExpr *max_iters;
            ZaxStmtBlock body;
        } while_s;
        struct {
            const char *var;
            uint32_t var_len;
            ZaxExpr *start;
            ZaxExpr *end;
            ZaxStmtBlock body;
        } for_s;
        struct {
            ZaxStmtBlock try_blk;
            ZaxStmtBlock heal_blk;
        } heal_s;
        struct {
            ZaxExpr *code;
        } throw_s;
        struct {
            ZaxExpr *cond;
            ZaxStmtBlock fallback;
        } assert_s;
        struct {
            ZaxExpr *val;
        } print_i;
        struct {
            const char *str;
            uint32_t len;
        } print_s;
        struct {
            ZaxExpr *ptr;
            ZaxExpr *idx;
            ZaxExpr *val;
        } store;
        struct {
            ZaxExpr *val;
            int64_t *case_vals;
            ZaxStmtBlock *case_blks;
            uint32_t case_count;
            ZaxStmtBlock def_blk;
        } switch_s;
        struct {
            ZaxExpr *args[6];
        } gui_s;
        struct {
            ZaxExpr *expr;
        } expr_s;
    } u;
};

typedef struct {
    const char *name;
    uint32_t len;
    ZaxType type;
} ZaxParam;

typedef struct {
    const char *name;
    uint32_t len;
    int64_t init_val;
    uint32_t line;
    uint32_t col;
} ZaxGlobal;

typedef struct {
    const char *name;
    uint32_t name_len;
    uint32_t arity;
    ZaxType ret_type;
    ZaxParam *params;
    ZaxStmtBlock body;
    bool has_checksum;
    uint16_t expected_checksum;
    uint16_t actual_checksum;
    uint32_t line;
    uint32_t col;
} ZaxFunc;

typedef struct {
    ZaxGlobal *globals;
    uint32_t global_count;
    uint32_t global_cap;
    ZaxFunc *funcs;
    uint32_t func_count;
    uint32_t func_cap;
} ZaxProgram;

/* =========================================================================
 * Self-Healing Diagnostics
 * ========================================================================= */
typedef enum {
    HEAL_STRUCTURAL = 0,
    HEAL_SYMBOL,
    HEAL_ARITY,
    HEAL_RETURN,
    HEAL_CHECKSUM,
    HEAL_ENTRY
} ZaxHealKind;

typedef struct {
    ZaxHealKind kind;
    uint32_t line;
    uint32_t col;
    const char *orig;
    const char *fixed;
    const char *msg;
} ZaxHealEvent;

typedef struct {
    ZaxHealEvent *events;
    uint32_t count;
    uint32_t cap;
    bool has_fatal;
} ZaxHealLog;

void zax_heal_log_add(ZaxArena *a, ZaxHealLog *log, ZaxHealKind kind,
                      uint32_t line, uint32_t col,
                      const char *orig, const char *fixed, const char *msg);

/* =========================================================================
 * Parser & Self-Healer
 * ========================================================================= */
void zax_parse(ZaxArena *arena, const ZaxTokenList *tokens,
               ZaxProgram *prog, ZaxHealLog *log);

void zax_heal_program(ZaxArena *arena, ZaxProgram *prog, ZaxHealLog *log);

void zax_emit_healed_source(const ZaxProgram *prog, char **out_buf, size_t *out_len);

/* =========================================================================
 * Machine Code Emitters & Binary Writers
 * ========================================================================= */
typedef struct {
    uint8_t *code;
    size_t code_len;
    size_t code_cap;
    uint32_t entry_offset;
} ZaxCodeBuf;

bool zax_codegen_arm64(ZaxArena *arena, const ZaxProgram *prog,
                       ZaxCodeBuf *out, ZaxHealLog *log);

bool zax_codegen_x86_64(ZaxArena *arena, const ZaxProgram *prog,
                        ZaxCodeBuf *out, ZaxHealLog *log, bool is_macos);

bool zax_write_macho_arm64(const char *path, const ZaxCodeBuf *code);
bool zax_write_macho_x86_64(const char *path, const ZaxCodeBuf *code);
bool zax_write_elf64(const char *path, const ZaxCodeBuf *code, bool is_arm64);

#ifdef __cplusplus
}
#endif

#endif /* ZAX_H */
