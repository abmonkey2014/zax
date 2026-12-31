#import <Foundation/Foundation.h>

@interface ZaxCompileResult : NSObject
@property (nonatomic, assign) BOOL success;
@property (nonatomic, assign) int64_t jitExitCode;
@property (nonatomic, assign) NSUInteger tokenCount;
@property (nonatomic, assign) NSUInteger funcCount;
@property (nonatomic, assign) NSUInteger healCount;
@property (nonatomic, assign) NSUInteger codeBytes;
@property (nonatomic, assign) uint64_t compileMicroseconds;
@end

@interface ZaxCompiler : NSObject

- (ZaxCompileResult * _Nonnull)compileFile:(NSString * _Nonnull)inputPath
                                outputPath:(NSString * _Nullable)outputPath
                            emitHealedPath:(NSString * _Nullable)healedPath
                                    target:(NSString * _Nullable)target
                                    aiDiag:(BOOL)aiDiag
                                    jitRun:(BOOL)jitRun;

@end
