#import <Foundation/Foundation.h>
#import "ZaxCompiler.h"

static void print_usage(void) {
    fprintf(stderr,
        "zaxc - ZAX AI-Native Self-Healing Compiler (C + ObjC)\n"
        "usage: zaxc <input.zax> [-o <bin>] [--target <macos-arm64|macos-x86_64|linux-arm64|linux-x86_64>] [--jit] [--ai-diag] [--emit-healed <file>]\n");
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc < 2) {
            print_usage();
            return 1;
        }

        NSString *inputPath = nil;
        NSString *outputPath = nil;
        NSString *healedPath = nil;
        NSString *target = nil;
        BOOL aiDiag = NO;
        BOOL jitRun = NO;

        for (int i = 1; i < argc; i++) {
            NSString *arg = [NSString stringWithUTF8String:argv[i]];
            if ([arg isEqualToString:@"-o"] && i + 1 < argc) {
                outputPath = [NSString stringWithUTF8String:argv[++i]];
            } else if ([arg isEqualToString:@"--emit-healed"] && i + 1 < argc) {
                healedPath = [NSString stringWithUTF8String:argv[++i]];
            } else if ([arg isEqualToString:@"--target"] && i + 1 < argc) {
                target = [NSString stringWithUTF8String:argv[++i]];
            } else if ([arg isEqualToString:@"--ai-diag"]) {
                aiDiag = YES;
            } else if ([arg isEqualToString:@"--jit"]) {
                jitRun = YES;
            } else if ([arg isEqualToString:@"-h"] || [arg isEqualToString:@"--help"]) {
                print_usage();
                return 0;
            } else if (![arg hasPrefix:@"-"]) {
                inputPath = arg;
            }
        }

        if (!inputPath) {
            print_usage();
            return 1;
        }

        if (!outputPath && !jitRun) {
            outputPath = @"a.out";
        }

        ZaxCompiler *compiler = [[ZaxCompiler alloc] init];
        ZaxCompileResult *res = [compiler compileFile:inputPath
                                           outputPath:outputPath
                                       emitHealedPath:healedPath
                                               target:target
                                               aiDiag:aiDiag
                                               jitRun:jitRun];
        if (!res.success) {
            return 1;
        }
        if (jitRun) {
            return (int)res.jitExitCode;
        }
        return 0;
    }
}
