#import "ZaxCompiler.h"
#include "zax.h"
#include "zax_gui.h"
#include <sys/mman.h>
#include <pthread.h>
#include <libkern/OSCacheControl.h>
#include <time.h>

@implementation ZaxCompileResult
@end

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

@implementation ZaxCompiler

- (BOOL)codesignBinary:(NSString *)path {
    NSTask *task = [[NSTask alloc] init];
    task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/codesign"];
    task.arguments = @[@"-s", @"-", @"-f", path];
    NSPipe *devNull = [NSPipe pipe];
    task.standardOutput = devNull;
    task.standardError = devNull;
    NSError *err = nil;
    if (![task launchAndReturnError:&err]) {
        return NO;
    }
    [task waitUntilExit];
    return task.terminationStatus == 0;
}

- (int64_t)executeJit:(const ZaxCodeBuf *)codeBuf {
    size_t pageSize = (size_t)getpagesize();
    size_t mapSize = (codeBuf->code_len + pageSize - 1) & ~(pageSize - 1);
    if (mapSize == 0) mapSize = pageSize;

    void *mem = mmap(NULL, mapSize, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    if (mem == MAP_FAILED) {
        return -1;
    }

    pthread_jit_write_protect_np(0);
    memcpy(mem, codeBuf->code, codeBuf->code_len);
    pthread_jit_write_protect_np(1);
    sys_icache_invalidate(mem, codeBuf->code_len);

    typedef int64_t (*ZaxEntryFn)(const ZaxGuiVTable *);
    ZaxEntryFn fn = (ZaxEntryFn)((uint8_t *)mem + codeBuf->entry_offset);
    int64_t rc = fn(zax_gui_get_vtable());

    munmap(mem, mapSize);
    return rc;
}

- (ZaxCompileResult * _Nonnull)compileFile:(NSString * _Nonnull)inputPath
                                outputPath:(NSString * _Nullable)outputPath
                            emitHealedPath:(NSString * _Nullable)healedPath
                                    target:(NSString * _Nullable)target
                                    aiDiag:(BOOL)aiDiag
                                    jitRun:(BOOL)jitRun {
    ZaxCompileResult *res = [[ZaxCompileResult alloc] init];

    ZaxTarget tgt = ZAX_TARGET_MACOS_ARM64;
    if (target) {
        if ([target isEqualToString:@"macos-x86_64"]) tgt = ZAX_TARGET_MACOS_X86_64;
        else if ([target isEqualToString:@"linux-arm64"]) tgt = ZAX_TARGET_LINUX_ARM64;
        else if ([target isEqualToString:@"linux-x86_64"]) tgt = ZAX_TARGET_LINUX_X86_64;
        else if ([target isEqualToString:@"macos-arm64"]) tgt = ZAX_TARGET_MACOS_ARM64;
    }

    NSError *readErr = nil;
    NSData *data = [NSData dataWithContentsOfFile:inputPath options:0 error:&readErr];
    if (!data) {
        fprintf(stderr, "ERR|IO|cannot read %s: %s\n",
                inputPath.UTF8String, readErr.localizedDescription.UTF8String);
        res.success = NO;
        return res;
    }

    uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);

    ZaxArena arena;
    zax_arena_init(&arena);

    ZaxTokenList tokens = {0};
    zax_lex(&arena, (const char *)data.bytes, data.length, &tokens);

    ZaxProgram prog = {0};
    ZaxHealLog log = {0};
    zax_parse(&arena, &tokens, &prog, &log);
    zax_heal_program(&arena, &prog, &log);

    ZaxCodeBuf code = {0};
    BOOL ok = NO;
    if (tgt == ZAX_TARGET_MACOS_ARM64 || tgt == ZAX_TARGET_LINUX_ARM64) {
        ok = zax_codegen_arm64(&arena, &prog, &code, &log);
    } else {
        ok = zax_codegen_x86_64(&arena, &prog, &code, &log, tgt == ZAX_TARGET_MACOS_X86_64);
    }

    uint64_t t1 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    res.compileMicroseconds = (t1 - t0) / 1000ULL;
    res.tokenCount = tokens.count;
    res.funcCount = prog.func_count;
    res.healCount = log.count;
    res.codeBytes = code.code_len;

    if (aiDiag) {
        for (uint32_t i = 0; i < log.count; i++) {
            const ZaxHealEvent *ev = &log.events[i];
            fprintf(stderr, "HEAL|%u:%u|%s|%s->%s|%s\n",
                    ev->line, ev->col, heal_kind_str(ev->kind),
                    ev->orig, ev->fixed, ev->msg);
        }
        fprintf(stderr, "STATS|tok=%lu|fn=%u|heal=%u|bytes=%zu|us=%llu\n",
                (unsigned long)tokens.count, prog.func_count, log.count,
                code.code_len, (unsigned long long)res.compileMicroseconds);
    }

    if (healedPath) {
        char *hbuf = NULL;
        size_t hlen = 0;
        zax_emit_healed_source(&prog, &hbuf, &hlen);
        if (hbuf) {
            NSData *hdata = [NSData dataWithBytes:hbuf length:hlen];
            [hdata writeToFile:healedPath atomically:YES];
            free(hbuf);
        }
    }

    if (ok && outputPath) {
        if (tgt == ZAX_TARGET_MACOS_ARM64 || tgt == ZAX_TARGET_MACOS_X86_64) {
            BOOL w = (tgt == ZAX_TARGET_MACOS_ARM64)
                ? zax_write_macho_arm64(outputPath.UTF8String, &code)
                : zax_write_macho_x86_64(outputPath.UTF8String, &code);
            if (!w) {
                fprintf(stderr, "ERR|MACHO|failed writing %s\n", outputPath.UTF8String);
                ok = NO;
            } else if (![self codesignBinary:outputPath]) {
                fprintf(stderr, "ERR|CODESIGN|failed signing %s\n", outputPath.UTF8String);
                ok = NO;
            }
        } else {
            if (!zax_write_elf64(outputPath.UTF8String, &code, tgt == ZAX_TARGET_LINUX_ARM64)) {
                fprintf(stderr, "ERR|ELF|failed writing %s\n", outputPath.UTF8String);
                ok = NO;
            }
        }
    }

    if (ok && jitRun) {
        res.jitExitCode = [self executeJit:&code];
    }

    free(tokens.items);
    free(code.code);
    zax_arena_free(&arena);

    res.success = ok;
    return res;
}

@end
