"""Extract the DBH boot chunk from lua_bridge.cpp and structurally validate it.

Checks the things that would actually break the bridge: unbalanced block
keywords and unbalanced brackets/quotes outside strings and comments.
Not a Lua parser - a tripwire for a mistyped literal.
"""
import re
import sys

SRC = r"src\DBHook\src\lua\lua_bridge.cpp"

if len(sys.argv) > 1:
    # Check a plain .lua file directly instead of extracting an embedded chunk.
    chunk = open(sys.argv[1], encoding="utf-8").read()
    print(f"checking file {sys.argv[1]}")
else:
    text = open(SRC, encoding="utf-8").read()
    start = text.index("const char* const kBootSrc =")
    i = text.index("=", start) + 1

    out = []
    while True:
        ch = text[i]
        if ch == ";" and text[i - 1] != "\\":
            break
        if ch == "/" and text[i:i + 2] == "//":
            i = text.index("\n", i)
            continue
        if ch == "/" and text[i:i + 2] == "/*":
            i = text.index("*/", i) + 2
            continue
        if ch == '"':
            i += 1
            buf = []
            while text[i] != '"':
                if text[i] == "\\":
                    nxt = text[i + 1]
                    buf.append({"n": "\n", "t": "\t", "\\": "\\", '"': '"', "0": "\0"}.get(nxt, nxt))
                    i += 2
                else:
                    buf.append(text[i])
                    i += 1
            i += 1
            out.append("".join(buf))
        else:
            i += 1

    chunk = "".join(out)
    open("build/dbh_boot_check.lua", "w", encoding="ascii", newline="\n").write(chunk)

# --- structural check -------------------------------------------------------
lines = chunk.split("\n")
balance = 0
depth = 0  # bracket depth
issues = []
block_open = {"function", "if", "for", "while"}
expect_close = []


def strip_code(line):
    """Remove comments and string bodies so keyword scanning is safe."""
    res = []
    j = 0
    while j < len(line):
        c = line[j]
        if c == "-" and line[j:j + 2] == "--":
            break
        if c in "\"'":
            q = c
            j += 1
            while j < len(line) and line[j] != q:
                if line[j] == "\\":
                    j += 1
                j += 1
            j += 1
            res.append("STR")
            continue
        res.append(c)
        j += 1
    return "".join(res)


for ln, raw in enumerate(lines, 1):
    code = strip_code(raw)
    for tok in re.findall(r"[A-Za-z_]+|[(){}\[\]]", code):
        if tok in "(){}[]":
            depth += 1 if tok in "({[" else -1
            if depth < 0:
                issues.append(f"line {ln}: unbalanced '{tok}'")
                depth = 0
        elif tok in block_open:
            expect_close.append((ln, tok))
        elif tok == "then" and expect_close and expect_close[-1][1] == "if":
            pass
        elif tok == "end":
            if not expect_close:
                issues.append(f"line {ln}: 'end' with nothing open")
            else:
                expect_close.pop()
        elif tok == "repeat":
            expect_close.append((ln, "repeat"))
        elif tok == "until":
            if expect_close and expect_close[-1][1] == "repeat":
                expect_close.pop()

print(f"chunk: {len(chunk)} bytes, {len(lines)} lines")
print(f"bracket depth at EOF: {depth} (want 0)")
if expect_close:
    print("UNCLOSED blocks:")
    for ln, kw in expect_close:
        print(f"  line {ln}: {kw}")
else:
    print("blocks: balanced")
for x in issues:
    print("ISSUE:", x)
if depth == 0 and not expect_close and not issues:
    print("RESULT: OK")
    sys.exit(0)
print("RESULT: FAIL")
sys.exit(1)
