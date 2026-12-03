# QDLuaTool defect journal (archived)

> **Historical document.** These are the dated defect analyses that used to live
> in [`../qdlua-tool.md`](../qdlua-tool.md) S13. They are kept for provenance:
> the fixes are shipped and the current decompiler behaviour is described in
> `qdlua-tool.md` S13.1-S13.5. Section numbers match the original document.

## 13.6 Short-circuit initializers (`local x = a or b`) — fixed 2026-11-08

The emitter used to drop the assignment and print the *condition* instead:

```lua
-- bytecode shape:  local x = t[k] or t.Default
-- old output:      if _switch_table_[_switch_expression_] or _switch_case_ then
--                    _switch_case_(instance)          -- _switch_case_ is never assigned
```

This is the idiom the QD compiler emits for its `switch` construct, so the
lost initializer made every extracted switch read as a call to an undefined
global. Two defects fed it:

1. `cond_branch` (TEST/TESTSET) preferred the local's name as soon as its
   scope started at the test instruction. But that register still holds the
   *initializer value* at that pc; the name is not assigned yet. It now uses
   `test_operand()`, which returns the tracked register value for a local that
   starts exactly at `pc`.
2. `emit_if` merged the short-circuit pairs into the `if` condition and
   consumed the merge pc, where `declare` would have emitted `local x = ...`.
   It now detects that the tested register becomes a local at the merge pc,
   rebuilds the value from the pair operands (`or` when the first test jumps on
   true, `and` when it jumps on false), and emits
   `local name = <value>` before `if name then`.

TESTSET was also misclassified: `run()` treated it as a value instruction only
when `sbx == 0`, but sBx is meaningless for TEST/TESTSET and is never zero, so
`emit_if` hijacked it and `step()`'s pending-merge branch was dead. TESTSET now
always goes through `step()`, which produces `local x = a or b` /
`local x = a and b` again.

Validation (2026-11-08): `local x = a or b`, `local x = a and b`, `local x = a`,
`if a or b`, and the four-way switch all round-trip correctly. All 18 extracted
scripts that contained the broken switch idiom (44 sites, including
`ZInterrogationDoor`, `ZInterrogationChair`, `ZChoice`, `Storyboard map`,
`GM fGestionOptions`) now decompile to valid Lua with the case local declared
and zero occurrences of the old pattern.

## 13.7 Table constructors and duplicated calls — fixed 2026-11-09

Two more defects surfaced when a whole shipped script (`ZInterrogationDoor`)
was recompiled and its instruction stream diffed against the original. Both
were silent at the source level: the output looked plausible and compiled.

1. **SETLIST off-by-one.** `values(a, b, pc)` walks `b - 1` registers, which is
   right for `CALL`/`RETURN` (B counts the function plus arguments) but wrong
   for `SETLIST`, whose B *is* the element count. The last array element was
   always dropped: `{ "a", "b", "c" }` became `{ "a", "b" }`, and the game's
   `table.concat({ uuid, uuid })` sites became `table.concat({})`. `SETLIST`
   now asks for `b + 1` values (`b == 0` still takes the count from the next
   word).
2. **`consumed()` only looked one instruction ahead.** When a call result was
   used after some intervening `LOADK`s (the common
   `f(..., g(...))` argument shape), the call was emitted both as a statement
   *and* inline, so the callee ran twice. This duplicated
   `CppCall(..., "GetCI")` at 4 sites, `CppCall(..., "GetVariableInt", ...)` at
   6 sites, and - the dangerous one - `NewOS("", 4288, 6367/6370)`. `consumed()`
   is now a forward liveness scan: it walks until the register is read
   (consumed), overwritten, or the block ends, using a new `writes_reg()`
   helper. `reads_reg(TESTSET)` was also corrected to read B only.

Validation (2026-11-09): the recompiled `ZInterrogationDoor` was compared
instruction-by-instruction with the shipped chunk. Both have 138 prototypes
after the chunk wrapper and the injected helper; only 7 differ, all explained:
4 are the intended flag injection (body, `IF.Test`, the `topJauge_Hanksave`
case body, plus one upvalue-binding instruction in the switch table), 2 are
unused-result calls compiled as 0 rather than 1 result (C=1 vs C=2, with no
read of that register afterwards), and 1 is a constant-table reorder (same
values, shifted indices). Decompiling the recompiled chunk reproduces the
original source exactly except for the 3 injection hunks. The 18-script
corpus still decompiles to valid Lua.

## 13.11 Chunk-wrapper detection and multi-result declarations — fixed 2026-11-09

Two more defects, both found by the new self-test:

1. **The chunk wrapper was matched too loosely.** Shipped chunks begin with
   `CLOSURE 0 0; CALL 0 1 1; RETURN` and the decompiler unwraps them. The test
   was "starts with CLOSURE and has at most four instructions", which also
   matches a genuine main chunk such as
   `local function f(a) if a then end end` (`CLOSURE 0 0; RETURN`). That chunk
   was decompiled as the *closure body* instead of the chunk. The wrapper test
   now also requires the following `CALL` with `A == 0`. The same fix is in
   `verify.py`, which strips the wrapper before comparing trees.
2. **`local a, b = f()` dropped `b`.** The call stores a `Multi` in `R[a]` and
   nothing in `R[b]`, so `declare` emitted `local a, b` and then `a = f()` -
   `b` always nil. It now detects a `Multi` initializer whose following locals
   have no value and emits a single `local a, b = f()`, letting Lua assign the
   extra results. Assignments to *existing* locals are still lossy (13.4).

Validation: `local function f(a) if a then end end` now decompiles to the
function (was empty), and `local a, b = f()` keeps both names. The shipped
`ZInterrogationDoor` source is byte-identical to the previous decompile apart
from the injection hunks.

## 13.13 Return epilogues and empty else branches — fixed 2026-11-10

The annotation self-test compiles the decompiled output, and that caught a
construct the text-only checks missed: `return` was emitted twice.

```lua
return CppCall(...)        -- from TAILCALL
return CppCall, ...        -- from the RETURN that follows TAILCALL
```

`return f(x)` compiles to `TAILCALL` plus a `RETURN`, and every function ends
with `RETURN 0 1`. Both trailing returns are unreachable, but Lua 5.1 requires
`return` to be the last statement of its block, so the source was a syntax
error (`luac -p`: `'end' expected ... near 'return'`). `run()` now drops a
`RETURN` that directly follows `TAILCALL` or another `RETURN`; the existing
TAILCALL handler already prints the return.

One cosmetic asymmetry also remained in `roundtrip`: a guard whose branches
were both empty rendered as three lines in the first pass and one line in the
second (`if cond then` / `else` / `end` vs `if cond then end`). `emit_if` now
collapses that layout to the one-line form, so the sole remaining round-trip
noise is comparison operand order (`x > 0` vs `0 < x`), which is equivalent
Lua.

Validation: `selftest` 16/16; the 18-script corpus still decompiles to valid
Lua (all `broken=0`); the 24-chunk round-trip sample is unchanged in pass/fail
counts while one script's diff shrank from 13 to 8 lines; and the shipped
`ZInterrogationDoor` source still differs from a fresh decompile only by the
three injection hunks.
