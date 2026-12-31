# ZAX — AI-Native Self-Healing Programming Language & Direct Machine-Code Compiler

**ZAX** is an ultra-dense, zero-precedence programming language and compiler written in **C11 and Objective-C** that compiles straight to **native machine code** (in-memory `--jit` and standalone signed Mach-O binaries) with **zero external assemblers, linkers, or LLVM**.

ZAX is intentionally designed **for AIs to read, write, and self-heal at maximum speed**—not for human readability.

> **For AI Agents**: Read [`AI_INSTRUCTIONS.md`](AI_INSTRUCTIONS.md) for the exact generation rules, opcode table, and compile-heal-verify loop.  
> **Project Handoff**: See [`HANDOFF.md`](HANDOFF.md) for architecture details, ABI notes, and next steps.

---

## Why ZAX?

| Feature | Traditional Languages | ZAX |
|---|---|---|
| **Syntax** | Infix + precedence + boilerplate | Zero-precedence prefix (`+ a * b c`), 1–2 char opcodes |
| **Parsing** | Multi-pass / backtracking | Single-pass `O(n)` (~50–140 µs compile times) |
| **Codegen** | LLVM / C transpiler / `as` + `ld` | Direct ARM64 machine code + Mach-O writer |
| **Compile-Time Healing** | Fails on first syntax/typo error | Auto-closes `}`/`)`, fuzzy-matches symbols, fixes arity, emits `HEAL` diffs |
| **Runtime Healing** | Crashes (`SIGFPE`, `SIGSEGV`, hang) | Safe `/`/`%`, bounds-checked `M`/`Mb`/`G`/`Gb`/`Q`/`Qb`, `Wl` watchdogs, `H { try } { heal }` |

---

## Installation

Prebuilt installers are published on **GitHub Releases** for all supported platforms and architectures (**no 32-bit on macOS**):

| OS | Architectures | Installer / Package |
|---|---|---|
| **macOS** | `arm64` (Apple Silicon), `x86_64` (Intel) *(64-bit only)* | `.pkg` installer & `.tar.gz` |
| **Windows** | `x64` (64-bit), `x86` (32-bit), `arm64` | `.msi` installer & `.zip` |
| **Linux** | `amd64` (64-bit), `i386` (32-bit), `arm64` (ARM 64-bit), `armhf` (ARM 32-bit) | `.deb`, `.rpm`, `.tar.gz` + `install.sh` |

### Quick Install (Linux / macOS)
Download the latest release archive or installer from GitHub Releases, or build from source:

```sh
# macOS (C11 + Objective-C + Foundation, supports --jit and Mach-O -o)
make

# Linux / Windows (portable C11 driver)
make portable
```

---

## CLI Usage

```sh
# Compile straight to memory and execute (JIT) with AI diagnostics
./zaxc program.zax --jit --ai-diag

# Compile straight to standalone signed Mach-O ARM64 executable
./zaxc program.zax -o program.out
./program.out

# Auto-heal broken code and write repaired source
./zaxc broken.zax --jit --ai-diag --emit-healed fixed.zax
```

---

## Complete Language Reference

### 1. Top-Level Declarations
- **Global Variable**: `@G <name> <init_int>`
  ```zax
  @G counter 0
  ```
- **Function**: `@F <name> <arity> <ret_type> [<type>:<param> ...] [#<hex16>] { <body> }`
  - `ret_type`: `i` (64-bit int), `p` (pointer), `v` (void)
  - Optional `#<hex16>`: FNV-16 structural checksum of the function body tokens.

### 2. Statements
- `L <var> <expr>` — Declare local variable
- `S <var> <expr>` — Assign local or `@G` global variable (auto-heals undeclared locals)
- `+= <var> <expr>`, `-= <var> <expr>`, `*= <var> <expr>`, `++ <var>`, `-- <var>` — Compound in-place mutations
- `R <expr>` — Return from function
- `I <cond> { <then> }` or `I <cond> { <then> } { <else> }` — If / If-Else
- `J <expr> { <v1> { ... } _ { ... } }` — Switch / jump-table dispatch
- `W <cond> { <body> }` — While loop
- `Wl <max_iters> <cond> { <body> }` — Watchdog while loop (traps with `E=3` if iterations exceed `<max_iters>`)
- `F <var> <start> <end> { <body> }` — Counted loop (`start <= var < end`)
- `Rep <count> { <body> }` — Repeat `<body>` `<count>` times
- `B` / `K` — Break / Continue innermost loop
- `H { <try> } { <heal> }` — Structured self-healing block (`E` holds fault code in `<heal>`)
- `T <expr>` — Trigger fault with code `<expr>`
- `A <cond> { <fallback> }` — Inline guard: runs `<fallback>` if `<cond> == 0`
- `P <expr>` — Print 64-bit signed integer + newline
- `Pc <expr>` — Print single ASCII character
- `Pn` — Print newline
- `Ps "<text>"` — Print string literal
- `Pb <ptr>` — Print byte buffer `ptr`
- `Q <ptr> <idx> <val>` — Bounds-checked 64-bit word store
- `Qb <ptr> <idx> <val>` — Bounds-checked byte store
- `Mc <dst> <src> <len>` — Bounds-checked byte copy (`E=2` on OOB)
- `Exit <expr>` — Exit process immediately with `<expr>`
- `X <expr>` — Evaluate expression and discard result

### 3. Expressions (Prefix, Fixed Arity)
- **Literals & Builtins**: `<int>`, `<var>`, `E` (fault code), `Clk` (hardware tick counter), `Rnd` (64-bit PRNG), `Ri` (read int64 from stdin), `Rc` (read byte from stdin, `-1` on EOF)
- **Arithmetic**: `+ a b`, `- a b`, `* a b`, `/ a b` (safe div-by-0), `% a b` (safe mod-by-0)
- **Bitwise**: `& a b`, `| a b`, `^ a b`, `<< a b`, `>> a b`
- **Comparison & Logic**: `= a b`, `!= a b`, `< a b`, `> a b`, `<= a b`, `>= a b`, `&& a b`, `|| a b`
- **Unary**: `! a` (logical not), `~ a` (bitwise not), `_ a` (negate)
- **Ternary**: `? <cond> <true_expr> <false_expr>`
- **Math & Bit Intrinsics**: `Mn a b` (min), `Mx a b` (max), `Ab a` (abs), `Cl x lo hi` (clamp), `Pop a` (popcount), `Clz a` (leading zeros), `Ctz a` (trailing zeros)
- **Heap Memory & Strings**: `M <words>` (alloc i64 array), `Mb <bytes>` (alloc byte buffer), `Sl "<text>"` (string literal buffer), `G <ptr> <idx>` (load i64), `Gb <ptr> <idx>` (load byte), `Me <a> <b>` (buffer equality), `N <ptr>` (length)
- **Cross-Platform Multi-Window GUI** (Cocoa on macOS, X11 on Linux, Win32 on Windows):
  - `Win <w> <h> <title_buf>` -> `win_id` (`1..16`), `Wclose <id>`, `Wpoll` -> `1|0`, `Wopen <id>`, `Wkey <id>`, `Wmx <id>`, `Wmy <id>`, `Wmb <id>`
  - `Wcls <id> <rgb>`, `Wpix <id> <x> <y> <rgb>`, `Wrect <id> <x> <y> <w> <h> <rgb>`, `Wline <id> <x0> <y0> <x1> <y1> <rgb>`, `Wtext <id> <x> <y> <rgb> <str_buf>`, `Wflip <id>`
- **Function Call**: `C <name>(<arg1> <arg2> ...)`

---

## Self-Healing Architecture

### Runtime Fault Codes (`E` inside `H { try } { heal }`)
- `E = 1`: Division or modulo by zero (`/` or `%`)
- `E = 2`: Out-of-bounds or null pointer access (`G`, `Gb`, `Q`, `Qb`)
- `E = 3`: Loop watchdog timeout (`Wl`)
- `E = <code>`: Explicit fault (`T <code>`)

### Compile-Time Self-Healing (`--ai-diag`)
When ZAX encounters malformed AI-generated code, it repairs it in-place and logs compact `HEAL` records:
```
HEAL|8:3|STRUCT|<missing>->)|inserted missing ')' in call
HEAL|7:15|SYMBOL|coumt->count|fuzzy-matched undeclared variable
HEAL|7:9|ARITY|1 args->2 args|repaired call arity mismatch
STATS|tok=35|fn=2|heal=8|bytes=468|us=54
```

---

## License
MIT
