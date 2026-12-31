# ZAX AI Agent Instructions (`AI_INSTRUCTIONS.md`)

> **Purpose**: Paste this file into an AI agent's system prompt or context when generating, compiling, or repairing ZAX programs.

---

## 1. Core Rules for Generating ZAX
1. **Prefix-Only Expressions**: NEVER use infix notation (`a + b`). ALWAYS write operator first, then operands: `+ a b`, `* + a b c`.
2. **No Parentheses in Expressions**: Only function calls `C fn(arg1 arg2)` use `(` and `)`.
3. **Space-Separated Tokens**: Separate every token with whitespace (spaces or newlines). No commas, no semicolons.
4. **Top-Level Declarations Only**: Every top-level item MUST be `@G` (global) or `@F` (function).
5. **Entry Point**: Always define `@F main 0 i { ... }` returning an integer (`R 0`).
6. **Watchdog Loops**: When writing loops whose termination depends on runtime input or complex conditions, prefer `Wl <max_iters> <cond> { ... }` inside `H { ... } { ... }` so runaway loops trap with `E = 3` instead of hanging.
7. **Always Check Memory**: Use `M <count>` (64-bit word array) or `Mb <bytes>` (byte buffer), and access via `G`/`Q` or `Gb`/`Qb`. Wrap risky operations in `H { try } { heal }`.

---

## 2. Exact Grammar & Opcode Reference

### Top-Level
- `@G <name> <init_int>` — Declare 64-bit global variable initialized to `<init_int>`.
- `@F <name> <arity> <i|p|v> [<i|p>:<param> ...] [#<hex16>] { <stmts> }` — Declare function (`arity` `0..8`).

### Statements
| Opcode | Syntax | Semantics |
|---|---|---|
| `L` | `L <name> <expr>` | Declare local variable and assign `<expr>` |
| `S` | `S <name> <expr>` | Assign existing local or global variable |
| `+=` / `-=` / `*=` | `+= <var> <expr>` | Compound in-place add/sub/mul |
| `++` / `--` | `++ <var>` / `-- <var>` | Increment / decrement variable by 1 |
| `R` | `R <expr>` | Return `<expr>` from function |
| `I` | `I <cond> { <then> } [{ <else> }]` | Conditional branch |
| `J` | `J <expr> { <v1> { ... } _ { ... } }` | Switch / jump-table dispatch |
| `W` | `W <cond> { <body> }` | While loop |
| `Wl` | `Wl <max> <cond> { <body> }` | Watchdog while loop (traps `E=3` if iterations > `<max>`) |
| `F` | `F <var> <start> <end> { <body> }` | Counted loop: `for var = start; var < end; var++` |
| `Rep` | `Rep <count> { <body> }` | Repeat `<body>` `<count>` times |
| `B` | `B` | Break out of innermost `W`, `Wl`, or `F` |
| `K` | `K` | Continue to next iteration of innermost `W`, `Wl`, or `F` |
| `H` | `H { <try> } { <heal> }` | Self-healing try/recover block (`E` holds fault code in `<heal>`) |
| `T` | `T <expr>` | Trigger fault with code `<expr>` |
| `A` | `A <cond> { <fallback> }` | Guard: if `<cond> == 0`, execute `<fallback>` |
| `P` | `P <expr>` | Print signed 64-bit integer + newline |
| `Pc` | `Pc <expr>` | Print single ASCII byte (`expr & 0xFF`) |
| `Pn` | `Pn` | Print newline (`\n`) |
| `Ps` | `Ps "<text>"` | Print string literal |
| `Pb` | `Pb <ptr>` | Print byte buffer `ptr` (`N(ptr)` bytes) |
| `Q` | `Q <ptr> <idx> <val>` | Bounds-checked 64-bit store `ptr[idx] = val` |
| `Qb` | `Qb <ptr> <idx> <val>` | Bounds-checked byte store `ptr[idx] = val & 0xFF` |
| `Mc` | `Mc <dst> <src> <len>` | Bounds-checked byte copy (`E=2` on OOB) |
| `Exit` | `Exit <expr>` | Terminate process immediately with exit code `<expr>` |
| `X` | `X <expr>` | Evaluate `<expr>` and discard result |

### Expressions (Prefix, Fixed Arity)
- **Literals & Registers**:
  - `<int>` (decimal or `0x...` hex, e.g. `42`, `-7`, `0xFF`)
  - `<var>` (local, parameter, or `@G` global)
  - `E` (fault code inside `H` heal block: `1`=div/mod0, `2`=OOB/null, `3`=watchdog, other=`T <code>`)
  - `Clk` (monotonic hardware tick counter)
  - `Rnd` (fast 64-bit pseudo-random integer)
  - `Ri` (read signed 64-bit integer from stdin)
  - `Rc` (read 1 byte from stdin, `0..255` or `-1` on EOF)
- **Arithmetic & Bitwise (arity 2)**: `+`, `-`, `*`, `/`, `%`, `&`, `|`, `^`, `<<`, `>>`
- **Comparison & Logic (arity 2, returns `1` or `0`)**: `=`, `!=`, `<`, `>`, `<=`, `>=`, `&&`, `||`
- **Unary (arity 1)**: `!` (logical not), `~` (bitwise not), `_` (negate)
- **Ternary (arity 3)**: `? <cond> <true_expr> <false_expr>`
- **Math & Bit Intrinsics**:
  - `Mn a b` (min), `Mx a b` (max), `Ab a` (abs), `Cl x lo hi` (clamp)
  - `Pop a` (popcount), `Clz a` (leading zeros), `Ctz a` (trailing zeros)
- **Memory**:
  - `M <count>` — Allocate `<count>` 64-bit words (zeroed, length-tagged)
  - `Mb <bytes>` — Allocate `<bytes>` byte buffer (zeroed, length-tagged)
  - `Sl "<text>"` — Allocate byte buffer initialized with string literal
  - `G <ptr> <idx>` — Bounds-checked 64-bit word load (`E=2` on OOB)
  - `Gb <ptr> <idx>` — Bounds-checked byte load (`0..255`, `E=2` on OOB)
  - `Me <a> <b>` — Buffer equality (`1` if `N(a)==N(b)` and bytes match, else `0`)
  - `N <ptr>` — Buffer length (`0` if null)
- **Calls**: `C <fn>(<arg1> <arg2> ...)`
- **Multi-Window GUI**:
  - `Win <w> <h> <title_buf>` (create window, returns `id`), `Wclose <id>`, `Wpoll` (`1` while any window open), `Wopen <id>`, `Wkey <id>`, `Wmx <id>`, `Wmy <id>`, `Wmb <id>`
  - `Wcls <id> <rgb>`, `Wpix <id> <x> <y> <rgb>`, `Wrect <id> <x> <y> <w> <h> <rgb>`, `Wline <id> <x0> <y0> <x1> <y1> <rgb>`, `Wtext <id> <x> <y> <rgb> <str_buf>`, `Wflip <id>`

---

## 3. Exact AI Compile-Heal-Verify Loop
1. **Write** `<file>.zax`.
2. **Compile & Run in 1 step** with AI diagnostics:
   ```sh
   zaxc <file>.zax --jit --ai-diag --emit-healed <file>.healed
   ```
3. **Read `stderr` output**:
   - `HEAL|<line>:<col>|<kind>|<orig>-><fixed>|<msg>` — Every auto-repair performed by the compiler.
   - `STATS|tok=<N>|fn=<N>|heal=<N>|bytes=<N>|us=<N>` — Total tokens, functions, heals, machine code size, compile time in microseconds.
4. **If `heal > 0`**: Replace `<file>.zax` with `<file>.healed` (or apply the exact `HEAL` diffs) and verify output matches intent.
5. **Emit Standalone Binary** (when ready for distribution):
   ```sh
   zaxc <file>.zax -o <binary>
   ```
