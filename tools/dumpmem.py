"""Read memory out of the game's minidumps.

dumpinfo.py answers "what faulted, where"; this answers "what was the engine
being handed" - the dumps carry a small set of memory ranges, and when the Lua
stack or a service object is inside one of them the arguments of the faulting
call can be read directly instead of inferred.

  dumpmem.py <dump> list
  dumpmem.py <dump> read <hex-addr> <len>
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

    def ranges(self):
        """[(start, size, file_off)] for every captured memory range."""
        out = []
        if MEMORY64_LIST in self.streams:
            size, rva = self.streams[MEMORY64_LIST]
            (n,) = struct.unpack_from("<Q", self.b, rva)
            (base_rva,) = struct.unpack_from("<Q", self.b, rva + 8)
            off = base_rva
            for i in range(n):
                (start, dsize) = struct.unpack_from("<QQ", self.b, rva + 16 + i * 16)
                out.append((start, dsize, off))
                off += dsize
        if MEMORY_LIST in self.streams:
            size, rva = self.streams[MEMORY_LIST]
            (n,) = struct.unpack_from("<I", self.b, rva)
            for i in range(n):
                (start, dsize, drva) = struct.unpack_from("<QII", self.b, rva + 4 + i * 16)
                out.append((start, dsize, drva))
        return sorted(out)

    def find(self, addr):
        for start, size, off in self.ranges():
            if start <= addr < start + size:
                return start, size, off + (addr - start)
        return None


def main():
    d = Dump(sys.argv[1])
    cmd = sys.argv[2] if len(sys.argv) > 2 else "list"
    if cmd == "list":
        rs = d.ranges()
        print(f"{len(rs)} captured range(s), {sum(r[1] for r in rs)} bytes total")
        for start, size, off in rs:
            print(f"  0x{start:016x}  {size:#010x}  file+0x{off:x}")
    elif cmd == "read":
        addr = int(sys.argv[3], 16)
        n = int(sys.argv[4], 16) if len(sys.argv) > 4 else 0x100
        hit = d.find(addr)
        if hit is None:
            print(f"0x{addr:x} is not in any captured range")
            print("(the dump captured only a subset of memory - see `list`)")
            return
        start, size, off = hit
        n = min(n, start + size - addr)
        data = d.b[off:off + n]
        for i in range(0, n, 16):
            chunk = data[i:i + 16]
            hexs = " ".join(f"{c:02x}" for c in chunk)
            txt = "".join(chr(c) if 0x20 <= c < 0x7f else "." for c in chunk)
            print(f"  0x{addr + i:016x}  {hexs:<47}  {txt}")


main()
