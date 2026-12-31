#include "zax.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *heal_kind_str(ZaxHealKind k) {
    switch (k) {
        case HEAL_STRUCTURAL: return "STRUCT";
        case HEAL_SYMBOL:     return "SYMBOL";
        case HEAL_ARITY:      return "ARITY";
        case HEAL_RETURN:     return "RETURN";
        case HEAL_CHECKSUM:   return "CKSUM";
        case HEAL_ENTRY:      return "ENTRY";
        default:              return "HEAL";
    }
}

static char *read_entire_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 0) { fclose(fp); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(fp); return NULL; }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    buf[n] = '\0';
    fclose(fp);
    *out_len = n;
    return buf;
}

static ZaxTarget default_host_target(void) {
#if defined(__linux__) && defined(__x86_64__)
    return ZAX_TARGET_LINUX_X86_64;
#elif defined(__linux__) && defined(__aarch64__)
    return ZAX_TARGET_LINUX_ARM64;
#elif defined(__APPLE__) && defined(__x86_64__)
    return ZAX_TARGET_MACOS_X86_64;
#elif defined(__x86_64__) || defined(_M_X64)
    return ZAX_TARGET_LINUX_X86_64;
#else
    return ZAX_TARGET_LINUX_ARM64;
#endif
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "zaxc - ZAX AI-Native Self-Healing Compiler\n"
                        "usage: zaxc <input.zax> [-o <bin>] [--target <linux-x86_64|linux-arm64>] [--ai-diag] [--emit-healed <file>]\n");
        return 1;
    }

    const char *input_path = NULL;
    const char *output_path = NULL;
    const char *healed_path = NULL;
    const char *target_str = NULL;
    bool ai_diag = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            output_path = argv[++i];
        } else if (strcmp(argv[i], "--emit-healed") == 0 && i + 1 < argc) {
            healed_path = argv[++i];
        } else if (strcmp(argv[i], "--target") == 0 && i + 1 < argc) {
            target_str = argv[++i];
        } else if (strcmp(argv[i], "--ai-diag") == 0) {
            ai_diag = true;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            fprintf(stderr, "usage: zaxc <input.zax> [-o <bin>] [--target <linux-x86_64|linux-arm64>] [--ai-diag] [--emit-healed <file>]\n");
            return 0;
        } else if (argv[i][0] != '-') {
            input_path = argv[i];
        }
    }

    if (!input_path) return 1;
    if (!output_path) output_path = "a.out";

    ZaxTarget tgt = default_host_target();
    if (target_str) {
        if (strcmp(target_str, "linux-x86_64") == 0) tgt = ZAX_TARGET_LINUX_X86_64;
        else if (strcmp(target_str, "linux-arm64") == 0) tgt = ZAX_TARGET_LINUX_ARM64;
        else if (strcmp(target_str, "macos-x86_64") == 0) tgt = ZAX_TARGET_MACOS_X86_64;
        else if (strcmp(target_str, "macos-arm64") == 0) tgt = ZAX_TARGET_MACOS_ARM64;
    }

    size_t src_len = 0;
    char *src = read_entire_file(input_path, &src_len);
    if (!src) {
        fprintf(stderr, "ERR|IO|cannot read %s\n", input_path);
        return 1;
    }

    clock_t t0 = clock();
    ZaxArena arena;
    zax_arena_init(&arena);

    ZaxTokenList tokens = {0};
    zax_lex(&arena, src, src_len, &tokens);

    ZaxProgram prog = {0};
    ZaxHealLog log = {0};
    zax_parse(&arena, &tokens, &prog, &log);
    zax_heal_program(&arena, &prog, &log);

    ZaxCodeBuf code = {0};
    bool ok = false;
    if (tgt == ZAX_TARGET_LINUX_ARM64 || tgt == ZAX_TARGET_MACOS_ARM64) {
        ok = zax_codegen_arm64(&arena, &prog, &code, &log);
    } else {
        ok = zax_codegen_x86_64(&arena, &prog, &code, &log, tgt == ZAX_TARGET_MACOS_X86_64);
    }
    clock_t t1 = clock();

    if (ai_diag) {
        for (uint32_t i = 0; i < log.count; i++) {
            const ZaxHealEvent *ev = &log.events[i];
            fprintf(stderr, "HEAL|%u:%u|%s|%s->%s|%s\n",
                    ev->line, ev->col, heal_kind_str(ev->kind),
                    ev->orig, ev->fixed, ev->msg);
        }
        double us = ((double)(t1 - t0) / (double)CLOCKS_PER_SEC) * 1e6;
        fprintf(stderr, "STATS|tok=%zu|fn=%u|heal=%u|bytes=%zu|us=%.0f\n",
                tokens.count, prog.func_count, log.count, code.code_len, us);
    }

    if (healed_path) {
        char *hbuf = NULL;
        size_t hlen = 0;
        zax_emit_healed_source(&prog, &hbuf, &hlen);
        if (hbuf) {
            FILE *hf = fopen(healed_path, "wb");
            if (hf) { fwrite(hbuf, 1, hlen, hf); fclose(hf); }
            free(hbuf);
        }
    }

    if (ok && output_path) {
        if (!zax_write_elf64(output_path, &code, tgt == ZAX_TARGET_LINUX_ARM64 || tgt == ZAX_TARGET_MACOS_ARM64)) {
            fprintf(stderr, "ERR|ELF|failed writing %s\n", output_path);
            ok = false;
        }
    }

    free(src);
    free(tokens.items);
    free(code.code);
    zax_arena_free(&arena);
    return ok ? 0 : 1;
}
