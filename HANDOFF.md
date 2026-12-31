# ZAX Project Handoff (`HANDOFF.md`)

**Repository**: `https://github.com/abmonkey2014/zax`  
**Release Tag**: `v1.0.0` (18 release assets uploaded manually via `gh release upload`)  
**Local Workspace**: `/Users/aaron/.gemini/antigravity/scratch/zax`

---

## 1. Architecture Overview
ZAX is an AI-native, zero-precedence, self-healing programming language with direct machine-code backends (no LLVM, no external assembler or linker).

### Core Compiler (`src/`)
| File | Role |
|---|---|
| `src/zax.h` | Shared types, arena allocator, tokens, AST, `ZaxTarget`, `ZaxHealLog` |
| `src/arena.c` | Bulk arena allocator & heal-event logger |
| `src/lexer.c` | Single-pass zero-copy lexer (`@F`, `@G`, `#hex`, `+=`, `-=`, `*=`, `++`, `--`, `?`, etc.) |
| `src/parser.c` | Single-pass prefix parser with structural error recovery & FNV-16 checksums |
| `src/heal.c` | Semantic self-healer (Levenshtein fuzzy symbol/fn matching, arity repair, `S`->`L`, `R 0`, `main` promotion) + `--emit-healed` |
| `src/codegen_arm64.c` | Direct AArch64 machine code emitter (syscalls, `H` frame-unwinding via `X19`/`X20`, globals via `X21`, GUI vtable via `X22`) |
| `src/codegen_x86_64.c` | Direct x86_64 machine code emitter (macOS & Linux SysV ABI, `H` via `R12`/`R13`, globals via `R14`, GUI vtable via `R15`) |
| `src/macho.c` | Mach-O 64-bit executable writer (`arm64` & `x86_64`, 64-byte header pad for `codesign`) |
| `src/elf.c` | Static ELF64 executable writer (`aarch64` & `x86_64`, 16-byte `_start` trampoline) |
| `src/ZaxCompiler.h/.m`, `src/main.m` | macOS Objective-C + Foundation driver (`--jit`, `-o`, `--target`, `--ai-diag`, `--emit-healed`) |
| `src/main_portable.c` | Portable C11 driver for Linux & Windows (`make portable`) |

### Cross-Platform Multi-Window GUI Runtime
| File | Role |
|---|---|
| `src/zax_gui.h` | `ZaxGuiVTable` ABI (14 slots, passed in `X0`/`RDI` to `main`, cached in `X22`/`R15`) |
| `src/zax_gui_common.c` | Software framebuffer primitives (pixel, rect, Bresenham line, built-in 5x7 ASCII bitmap font) |
| `src/zax_gui_macos.m` | macOS Cocoa/AppKit backend (`NSWindow`, `NSView`, `CGBitmapContext`, mouse/keyboard events, up to 16 simultaneous windows) |
| `src/zax_gui_portable.c` | Linux X11 backend (via `dlopen("libX11.so.6")`, zero build-time X11 dev deps) & Windows Win32 backend (`CreateWindowExA` + `StretchDIBits`) |

---

## 2. GUI Language Opcodes
- `Win <w> <h> <title_buf>` -> returns `win_id` (`1..16`, or `0` headless)
- `Wclose <id>` — close window
- `Wpoll` -> polls OS events across all windows; returns `1` if any window is open, `0` if all closed
- `Wopen <id>`, `Wkey <id>`, `Wmx <id>`, `Wmy <id>`, `Wmb <id>` — window state & input
- `Wcls <id> <rgb>`, `Wpix <id> <x> <y> <rgb>`, `Wrect <id> <x> <y> <w> <h> <rgb>`, `Wline <id> <x0> <y0> <x1> <y1> <rgb>`, `Wtext <id> <x> <y> <rgb> <str_buf>`, `Wflip <id>`

---

## 3. Verified Targets & Tests
All tests in `tests/` (`fib.zax`, `heal_runtime.zax`, `heal_broken.zax`, `primes.zax`, `expanded.zax`, `expanded2.zax`, `sieve_collatz.zax`, `gui_multi.zax`) pass on macOS ARM64 (`--jit` and `-o`), and compiled binaries run on `macos-x86_64` via Rosetta 2 (`arch -x86_64`).

---

## 4. Next Steps / Open Items
1. **Windows PE32+ Writer (`src/pe.c`)**: Add direct PE32+ emission in `zaxc` so `--target windows-x64` produces native `.exe` binaries without an external linker.
2. **Standalone `-o` GUI Linking**: Currently GUI opcodes execute via `ZaxGuiVTable` in `--jit` mode (and safely no-op in headless `-o` binaries). To support standalone `-o` GUI executables, emit a small `libzaxgui` dylib/so import or bundle stub.
3. **32-bit Codegen Backends**: Add `codegen_x86.c` and `codegen_arm32.c` if compiling ZAX programs to 32-bit Linux/Windows targets is desired (note: `zaxc` compiler itself already cross-compiles for 32-bit Linux `i386`/`armhf` and Windows `x86`).
4. **Refresh `v1.0.0` / `v1.1.0` Release Assets**: Re-run `scripts/build_linux_debs.sh` and `wixl` + `pkgbuild` and upload via `gh release create v1.1.0` when ready to ship GUI + expanded features in prebuilt binaries.
