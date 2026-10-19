#!/usr/bin/env python3
"""comui.avm2dis - minimal AVM2 (ActionScript 3) bytecode disassembler.

Opcode numbers come from Ruffle's `swf/src/avm2/opcode.rs` (MIT/Apache); the
operand layout is the standard AVM2 one (u30 = LEB128 varint, s24 = signed
24-bit little-endian jump offset). This is what lets us find and patch the UI
logic inside the `MENU_OPTIONS_PC.gfx` ABC parsed by `tools/comui/as3abc.py`.

    py -3 tools/comui/avm2dis.py selftest            # every body must decode exactly
    py -3 tools/comui/avm2dis.py body 1904           # disassemble one method body
    py -3 tools/comui/avm2dis.py body 1904 --stack    # + resolved pool operands

Read-only.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "comui"))

import as3abc  # noqa: E402
import comcont  # noqa: E402

# --------------------------------------------------------------------------- #
# opcode names (name=value pairs, verbatim from ruffle swf/src/avm2/opcode.rs)
# --------------------------------------------------------------------------- #
_ENUM = (
    "Add=0xA0 AddI=0xC5 ApplyType=0x53 AsType=0x86 AsTypeLate=0x87 BitAnd=0xA8 "
    "BitNot=0x97 BitOr=0xa9 BitXor=0xaa Bkpt=0x01 BkptLine=0xf2 Call=0x41 "
    "CallMethod=0x43 CallProperty=0x46 CallPropLex=0x4c CallPropVoid=0x4f "
    "CallStatic=0x44 CallSuper=0x45 CallSuperVoid=0x4e CheckFilter=0x78 Coerce=0x80 "
    "CoerceA=0x82 CoerceB=0x81 CoerceD=0x84 CoerceI=0x83 CoerceO=0x89 CoerceS=0x85 "
    "CoerceU=0x88 Construct=0x42 ConstructProp=0x4a ConstructSuper=0x49 ConvertB=0x76 "
    "ConvertD=0x75 ConvertI=0x73 ConvertO=0x77 ConvertS=0x70 ConvertU=0x74 Debug=0xef "
    "DebugFile=0xf1 DebugLine=0xf0 DecLocal=0x94 DecLocalI=0xc3 Decrement=0x93 "
    "DecrementI=0xc1 DeleteProperty=0x6a Divide=0xa3 Dup=0x2a Dxns=0x06 DxnsLate=0x07 "
    "Equals=0xab EscXAttr=0x72 EscXElem=0x71 FindDef=0x5f FindProperty=0x5e "
    "FindPropStrict=0x5d GetDescendants=0x59 GetGlobalScope=0x64 GetGlobalSlot=0x6e "
    "GetLex=0x60 GetLocal=0x62 GetLocal0=0xd0 GetLocal1=0xd1 GetLocal2=0xd2 "
    "GetLocal3=0xd3 GetOuterScope=0x67 GetProperty=0x66 GetScopeObject=0x65 GetSlot=0x6c "
    "GetSuper=0x04 GreaterEquals=0xb0 GreaterThan=0xaf HasNext=0x1f HasNext2=0x32 "
    "IfEq=0x13 IfFalse=0x12 IfGe=0x18 IfGt=0x17 IfLe=0x16 IfLt=0x15 IfNe=0x14 "
    "IfNge=0x0f IfNgt=0x0e IfNle=0x0d IfNlt=0x0c IfStrictEq=0x19 IfStrictNe=0x1a "
    "IfTrue=0x11 In=0xb4 IncLocal=0x92 IncLocalI=0xc2 Increment=0x91 IncrementI=0xc0 "
    "InitProperty=0x68 InstanceOf=0xb1 IsType=0xb2 IsTypeLate=0xb3 Jump=0x10 Kill=0x08 "
    "Label=0x09 LessEquals=0xae LessThan=0xad Lf32=0x38 Lf64=0x39 Li16=0x36 Li32=0x37 "
    "Li8=0x35 LookupSwitch=0x1b LShift=0xa5 Modulo=0xa4 Multiply=0xa2 MultiplyI=0xc7 "
    "Negate=0x90 NegateI=0xc4 NewActivation=0x57 NewArray=0x56 NewCatch=0x5a "
    "NewClass=0x58 NewFunction=0x40 NewObject=0x55 NextName=0x1e NextValue=0x23 Nop=0x02 "
    "Not=0x96 Pop=0x29 PopScope=0x1d PushByte=0x24 PushDouble=0x2f PushFalse=0x27 "
    "PushInt=0x2d PushNamespace=0x31 PushNaN=0x28 PushNull=0x20 PushScope=0x30 "
    "PushShort=0x25 PushString=0x2c PushTrue=0x26 PushUint=0x2e PushUndefined=0x21 "
    "PushWith=0x1c ReturnValue=0x48 ReturnVoid=0x47 RShift=0xa6 SetGlobalSlot=0x6f "
    "SetLocal=0x63 SetLocal0=0xd4 SetLocal1=0xd5 SetLocal2=0xd6 SetLocal3=0xd7 "
    "SetProperty=0x61 SetSlot=0x6d SetSuper=0x05 Sf32=0x3d Sf64=0x3e Si16=0x3b "
    "Si32=0x3c Si8=0x3a StrictEquals=0xac Subtract=0xa1 SubtractI=0xc6 Swap=0x2b "
    "Sxi1=0x50 Sxi16=0x52 Sxi8=0x51 Throw=0x03 Timestamp=0xf3 TypeOf=0x95 URShift=0xa7"
)
OPNAMES = {int(v, 16): n for n, v in (t.split("=") for t in _ENUM.split())}

# operand shapes
OP_NONE = {
    0x01, 0x02, 0x03, 0x07, 0x09, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0x21, 0x23, 0x26, 0x27,
    0x28, 0x29, 0x2A, 0x2B, 0x30, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D,
    0x3E, 0x47, 0x48, 0x50, 0x51, 0x52, 0x57, 0x64, 0x67, 0x70, 0x71, 0x72, 0x73, 0x74,
    0x75, 0x76, 0x77, 0x78, 0x81, 0x82, 0x83, 0x84, 0x85, 0x87, 0x88, 0x89, 0x90, 0x91,
    0x93, 0x95, 0x96, 0x97, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9,
    0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF, 0xB0, 0xB1, 0xB3, 0xB4, 0xC0, 0xC1, 0xC4, 0xC5,
    0xC6, 0xC7, 0xD0, 0xD1, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xF3,
}
OP_U30 = {
    0x04, 0x05, 0x06, 0x08, 0x25, 0x2C, 0x2D, 0x2E, 0x2F, 0x31, 0x40, 0x41, 0x42, 0x49,
    0x53, 0x55, 0x56, 0x58, 0x59, 0x5A, 0x5D, 0x5E, 0x5F, 0x60, 0x61, 0x62, 0x63, 0x66,
    0x68, 0x6A, 0x6C, 0x6D, 0x6E, 0x6F, 0x80, 0x86, 0x92, 0x94, 0xB2, 0xC2, 0xC3, 0xF0,
    0xF1, 0xF2,
}
OP_U30X2 = {0x32, 0x43, 0x44, 0x45, 0x46, 0x4A, 0x4B, 0x4C, 0x4E, 0x4F}
OP_S24 = {0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18,
          0x19, 0x1A}
BRANCHES = OP_S24
BRANCH_IF = {0x0C, 0x0D, 0x0E, 0x0F, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18,
             0x19, 0x1A}


def u30(code: bytes, p: int):
    v = code[p]
    p += 1
    if v < 0x80:
        return v, p
    result = v & 0x7F
    shift = 7
    while True:
        b = code[p]
        p += 1
        result |= (b & 0x7F) << shift
        if not (b & 0x80):
            break
        shift += 7
    return result, p


def s24(code: bytes, p: int):
    v = code[p] | (code[p + 1] << 8) | (code[p + 2] << 16)
    if v & 0x800000:
        v -= 0x1000000
    return v, p + 3


class Instr:
    __slots__ = ("offset", "op", "operands", "size")

    def __init__(self, offset, op, operands, size):
        self.offset = offset
        self.op = op
        self.operands = operands
        self.size = size

    @property
    def name(self):
        return OPNAMES.get(self.op, f"op_{self.op:02x}")

    def __repr__(self):
        args = " ".join(str(a) for a in self.operands)
        return f"{self.offset:5d}  {self.op:02x} {self.name:<16} {args}"


def disasm(code: bytes) -> list[Instr]:
    """Decode a method body's `code` blob. Raises ValueError on anything unknown."""
    out = []
    p = 0
    n = len(code)
    while p < n:
        start = p
        op = code[p]
        p += 1
        ops = []
        if op in OP_NONE:
            pass
        elif op in OP_U30:
            v, p = u30(code, p)
            ops.append(v)
        elif op in OP_U30X2:
            v, p = u30(code, p)
            ops.append(v)
            v, p = u30(code, p)
            ops.append(v)
        elif op in OP_S24:
            v, p = s24(code, p)
            ops.append(v)
        elif op == 0x24:                      # PushByte: 1 signed byte
            ops.append(code[p])
            p += 1
        elif op == 0x65:                      # GetScopeObject: 1 byte
            ops.append(code[p])
            p += 1
        elif op == 0x1B:                      # LookupSwitch
            v, p = s24(code, p)
            ops.append(v)
            cnt, p = u30(code, p)
            ops.append(cnt)
            for _ in range(cnt + 1):
                v, p = s24(code, p)
                ops.append(v)
        elif op == 0xEF:                      # Debug: u8, u30, u8, u30
            ops.append(code[p])
            p += 1
            v, p = u30(code, p)
            ops.append(v)
            ops.append(code[p])
            p += 1
            v, p = u30(code, p)
            ops.append(v)
        else:
            raise ValueError(f"unknown opcode 0x{op:02x} at {start}")
        out.append(Instr(start, op, ops, p - start))
    return out


def branch_targets(code: bytes):
    """Return the set of code offsets that are branch targets (for patch safety)."""
    targets = set()
    for ins in disasm(code):
        if ins.op in OP_S24:
            targets.add(ins.offset + ins.size + ins.operands[0])
        elif ins.op == 0x1B:
            targets.add(ins.offset + ins.size + ins.operands[0])
            # case offsets are relative to the instruction after the switch table
            end = ins.offset + ins.size
            for off in ins.operands[2 + ins.operands[1]:]:
                targets.add(end + off)
    return targets


# --------------------------------------------------------------------------- #
# CLI
# --------------------------------------------------------------------------- #
def load_abc(args):
    if args.abc_file:
        raw = args.abc_file.read_bytes()
    else:
        raw = as3abc.extract_abc(comcont.load(args.file_id, args.idx))
    return as3abc.ABC.read(raw), raw


def cmd_selftest(abc) -> int:
    ok = bad = 0
    for i, b in enumerate(abc.method_bodies):
        try:
            ins = disasm(b.code)
            if sum(x.size for x in ins) != len(b.code):
                raise ValueError("size mismatch")
            ok += 1
        except Exception as e:
            bad += 1
            if bad <= 10:
                print(f"  body[{i}] method={b.method} len={len(b.code)}: {e}")
    print(f"disasm: ok={ok} bad={bad} total={len(abc.method_bodies)}")
    return 1 if bad else 0


def cmd_body(abc, idx, stack) -> int:
    b = abc.method_bodies[idx]
    print(f"body[{idx}] method={b.method} len={len(b.code)} "
          f"max_stack={b.max_stack} locals={b.local_count} "
          f"scope={b.init_scope_depth}/{b.max_scope_depth} "
          f"exceptions={len(b.exceptions)} traits={len(b.traits)}")
    for ins in disasm(b.code):
        extra = ""
        if stack and ins.operands:
            if ins.op in (0x2C, 0x2D, 0x2E, 0x2F, 0x25, 0x31):
                extra = f"   ; {str_val(abc, ins.operands[0])}"
            elif ins.op in (0x5D, 0x5E, 0x5F, 0x60, 0x61, 0x66, 0x68, 0x6A, 0x6C, 0x6D,
                            0x6E, 0x6F, 0x40, 0x41, 0x42, 0x49, 0x53, 0x55, 0x56, 0x58,
                            0x59, 0x5A, 0x80, 0x86, 0xB2, 0x04, 0x05, 0x06, 0x08):
                extra = f"   ; {mn_val(abc, ins.operands[0])}"
            elif ins.op in OP_U30X2:
                extra = (f"   ; {mn_val(abc, ins.operands[0])}"
                         f" argc={ins.operands[1]}")
        print(f"{ins!r}{extra}")
    return 0


def str_val(abc, idx):
    if idx == 0:
        return "<null>"
    return repr(abc.string(idx))


def mn_val(abc, idx):
    if idx == 0:
        return "<null>"
    if idx > len(abc.multinames):
        return f"<mn #{idx} out of range>"
    mn = abc.multinames[idx - 1]
    return f"mn[{idx}] {abc.string(mn.name)!r} (kind 0x{mn.kind:02x})"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--file-id", type=int, default=comcont.DEFAULT_FILE_ID)
    ap.add_argument("--idx", type=Path, default=comcont.DEFAULT_IDX)
    ap.add_argument("--abc-file", type=Path, default=None)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("selftest")
    sb = sub.add_parser("body")
    sb.add_argument("index", type=int)
    sb.add_argument("--stack", action="store_true",
                    help="resolve pool operands (strings / multinames)")
    args = ap.parse_args()

    abc, _ = load_abc(args)
    if args.cmd == "selftest":
        return cmd_selftest(abc)
    return cmd_body(abc, args.index, args.stack)


if __name__ == "__main__":
    raise SystemExit(main())
