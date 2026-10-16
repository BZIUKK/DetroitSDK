"""Minimal Minidump reader: exception code/address, faulting module, stack scan.

The game writes its own crash dumps (the reason Windows WER never sees these
crashes), so this pulls the decisive facts out of them: what faulted, where, and
which module the fault address lands in.
"""
import struct
import sys

MODULE_LIST = 4
EXCEPTION = 6
THREAD_LIST = 3
MEMORY_LIST = 5  # MINIDUMP_MEMORY_LIST
MEMORY64_LIST = 9  # MINIDUMP_MEMORY64_LIST


class Dump:
    def __init__(self, path):
        self.b = open(path, "rb").read()
        sig, ver, nstreams, dir_rva, checksum, tds, flags = struct.unpack_from("<IIIIIIQ", self.b, 0)
        if sig != 0x504D444D:
            raise SystemExit(f"not a minidump (sig={sig:#x})")
        self.streams = {}
        for i in range(nstreams):
            stype, size, rva = struct.unpack_from("<III", self.b, dir_rva + i * 12)
            self.streams[stype] = (size, rva)
        self.time = tds

    def u(self, fmt, off):
        return struct.unpack_from("<" + fmt, self.b, off)

    def module_list(self):
        size, rva = self.streams[MODULE_LIST]
        (n,) = self.u("I", rva)
        mods = []
        for i in range(n):
            base = rva + 4 + i * 108
            (image_base,) = self.u("Q", base)
            (size_img, checksum, tds, name_rva) = self.u("IIII", base + 8)
            (nlen,) = self.u("I", name_rva)
            name = self.b[name_rva + 4:name_rva + 4 + nlen].decode("utf-16-le", "replace")
            mods.append((image_base, size_img, name))
        return mods

    def exception(self):
        size, rva = self.streams[EXCEPTION]
        (tid,) = self.u("I", rva)
        code, flags = self.u("II", rva + 8)
        (addr,) = self.u("Q", rva + 24)
        (nparams,) = self.u("I", rva + 32)
        info = self.u("15Q", rva + 40)
        # MINIDUMP_EXCEPTION_STREAM carries its own ThreadContext *after* the
        # 152-byte ExceptionRecord. That is the context at the fault; the copy in
        # the thread list is whatever the handler was doing when it wrote the
        # dump, which is a different frame entirely.
        (ctx_size, ctx_rva) = self.u("II", rva + 160)
        return tid, code, flags, addr, nparams, info, ctx_rva, ctx_size

    def threads(self):
        size, rva = self.streams[THREAD_LIST]
        (n,) = self.u("I", rva)
        out = []
        for i in range(n):
            p = rva + 4 + i * 48
            (tid, suspend, priclass, pri) = self.u("IIII", p)
            (teb,) = self.u("Q", p + 16)
            (stack_start,) = self.u("Q", p + 24)
            (stack_size, stack_rva) = self.u("II", p + 32)
            (ctx_size, ctx_rva) = self.u("II", p + 40)
            out.append((tid, stack_start, stack_size, stack_rva, ctx_rva, ctx_size))
        return out

    def context(self, ctx_rva, ctx_size):
        """AMD64 CONTEXT: the integer registers live at fixed offsets."""
        if not ctx_rva or ctx_size < 0x100:
            return None
        names = {
            "Rax": 0x78, "Rcx": 0x80, "Rdx": 0x88, "Rbx": 0x90,
            "Rsp": 0x98, "Rbp": 0xA0, "Rsi": 0xA8, "Rdi": 0xB0,
            "R8": 0xB8, "R9": 0xC0, "R10": 0xC8, "R11": 0xD0,
            "R12": 0xD8, "R13": 0xE0, "R14": 0xE8, "R15": 0xF0, "Rip": 0xF8,
        }
        out = {}
        for name, off in names.items():
            (out[name],) = struct.unpack_from("<Q", self.b, ctx_rva + off)
        return out


def module_for(mods, addr):
    for base, size, name in mods:
        if base <= addr < base + size:
            return name, addr - base
    return None, None


def tag_of(mods, v):
    """'  -> module + 0xoff' when v points into a loaded image, else ''."""
    n, o = module_for(mods, v)
    return f"  -> {n.split(chr(92))[-1]} + 0x{o:x}" if n else ""


def main():
    path = sys.argv[1]
    d = Dump(path)
    mods = d.module_list()
    tid, code, flags, addr, nparams, info, ctx_rva, ctx_size = d.exception()

    print(f"dump      : {path}")
    print(f"streams   : {sorted(d.streams)}")
    print(f"modules   : {len(mods)}")
    print()
    print(f"EXCEPTION : code=0x{code:08x}  flags=0x{flags:x}  addr=0x{addr:x}  thread={tid}")
    name, off = module_for(mods, addr)
    print(f"fault in  : {name} + 0x{off:x}" if name else f"fault in  : <unmapped 0x{addr:x}>")
    print(f"params    : n={nparams}")
    if code == 0xC0000005 and nparams >= 2:
        access = ["read", "write", "execute", "DEP", "unknown"]
        kind = access[info[0]] if info[0] < 5 else str(info[0])
        bad = info[1]
        bname, boff = module_for(mods, bad)
        print(f"AV        : {kind} at 0x{bad:x}"
              + (f"  -> {bname} + 0x{boff:x}" if bname else "  -> not in any module"))
    elif code == 0xC0000409:
        print("          : STACK_BUFFER_OVERRUN / fastfail")
    elif code == 0xC00000FD:
        print("          : STACK_OVERFLOW")

    strike = None
    for (t, start, size, srva, crva, csize) in d.threads():
        if t == tid:
            strike = (start, size, srva, crva, csize)

    if strike is None:
        print("no exception thread record")
        return
    start, size, srva, crva, csize = strike

    # The exception stream's own context is the faulting one; the thread list's
    # is the crash handler's, so only fall back to it.
    ctx = d.context(ctx_rva, ctx_size)
    ctx_kind = "exception stream (at the fault)"
    if ctx is None:
        ctx = d.context(crva, csize)
        ctx_kind = "thread list (crash handler - NOT the fault)"
    print()
    if ctx:
        print(f"registers - {ctx_kind} (args: rcx, rdx, r8, r9):")
        for r in ("Rip", "Rsp", "Rbp", "Rax", "Rbx", "Rcx", "Rdx", "Rsi", "Rdi",
                  "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15"):
            v = ctx[r]
            n, o = module_for(mods, v)
            note = f"  -> {n.split(chr(92))[-1]} + 0x{o:x}" if n else ""
            print(f"  {r:4s} = 0x{v:016x}{note}")
    else:
        print("(no thread context in dump)")

    # Raw spill window: the first 0x100 bytes below the fault hold its
    # arguments/locals.
    rsp = ctx["Rsp"] if ctx else None
    if rsp is None or not (start <= rsp <= start + size):
        print("RSP not inside captured stack; falling back to whole-stack scan")
        rsp = start

    print()
    print(f"raw window at RSP=0x{rsp:x}:")
    base_rva = srva + (rsp - start)
    for i in range(0, 0x100, 16):
        off = base_rva + i
        if off + 16 > srva + size:
            break
        (a, b) = struct.unpack_from("<QQ", d.b, off)
        ta = tag_of(mods, a)
        tb = tag_of(mods, b)
        print(f"  [rsp+0x{i:03x}] 0x{a:016x}{ta}")
        print(f"            0x{b:016x}{tb}")

    # Walk outward. Every qword that lands in a module is either a return address
    # or a code/string pointer spilled in a local; the ordered list is the call
    # chain, innermost first, which is what says who called what.
    print()
    print("live stack, RSP outward (module pointers in address order = call chain):")
    seen = 0
    end = start + size
    a = rsp
    while a + 8 <= end:
        (v,) = struct.unpack_from("<Q", d.b, srva + (a - start))
        t = tag_of(mods, v)
        if t:
            print(f"  rsp+0x{a - rsp:05x}  0x{a:016x}: 0x{v:016x}{t}")
            seen += 1
        a += 8
    if seen == 0:
        print("  (none)")

    print()
    print("whole stack (includes pre-fault leftovers below RSP):")
    mem = d.b[srva:srva + size]
    seen = 0
    for i in range(0, len(mem) - 8, 8):
        (v,) = struct.unpack_from("<Q", mem, i)
        n, o = module_for(mods, v)
        if n and ("DetroitBecomeHuman" in n or "DBHook" in n):
            print(f"  [0x{start + i:x}] {n.split(chr(92))[-1]} + 0x{o:x}")
            seen += 1
            if seen > 120:
                break
    if seen == 0:
        print("  (none)")


main()
