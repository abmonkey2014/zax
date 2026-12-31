#include "zax.h"
#include <stdlib.h>
#include <string.h>

#define ARENA_DEFAULT_CAP (64 * 1024)

void zax_arena_init(ZaxArena *a) {
    a->head = NULL;
    a->curr = NULL;
}

void *zax_arena_alloc(ZaxArena *a, size_t size) {
    if (size == 0) size = 8;
    size = (size + 7) & ~(size_t)7;
    if (!a->curr || a->curr->used + size > a->curr->cap) {
        size_t cap = size > ARENA_DEFAULT_CAP ? size + 64 : ARENA_DEFAULT_CAP;
        ZaxArenaBlock *blk = (ZaxArenaBlock *)malloc(sizeof(ZaxArenaBlock) + cap);
        blk->next = NULL;
        blk->cap = cap;
        blk->used = 0;
        if (!a->head) {
            a->head = blk;
        } else {
            a->curr->next = blk;
        }
        a->curr = blk;
    }
    void *ptr = a->curr->data + a->curr->used;
    a->curr->used += size;
    memset(ptr, 0, size);
    return ptr;
}

char *zax_arena_strdup(ZaxArena *a, const char *s, size_t len) {
    char *p = (char *)zax_arena_alloc(a, len + 1);
    if (len > 0) memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

void zax_arena_free(ZaxArena *a) {
    ZaxArenaBlock *b = a->head;
    while (b) {
        ZaxArenaBlock *nxt = b->next;
        free(b);
        b = nxt;
    }
    a->head = NULL;
    a->curr = NULL;
}

void zax_heal_log_add(ZaxArena *a, ZaxHealLog *log, ZaxHealKind kind,
                      uint32_t line, uint32_t col,
                      const char *orig, const char *fixed, const char *msg) {
    if (log->count >= log->cap) {
        uint32_t new_cap = log->cap ? log->cap * 2 : 32;
        ZaxHealEvent *nev = (ZaxHealEvent *)zax_arena_alloc(a, new_cap * sizeof(ZaxHealEvent));
        if (log->count) memcpy(nev, log->events, log->count * sizeof(ZaxHealEvent));
        log->events = nev;
        log->cap = new_cap;
    }
    ZaxHealEvent *ev = &log->events[log->count++];
    ev->kind = kind;
    ev->line = line;
    ev->col = col;
    ev->orig = orig ? zax_arena_strdup(a, orig, strlen(orig)) : "";
    ev->fixed = fixed ? zax_arena_strdup(a, fixed, strlen(fixed)) : "";
    ev->msg = msg ? zax_arena_strdup(a, msg, strlen(msg)) : "";
}
