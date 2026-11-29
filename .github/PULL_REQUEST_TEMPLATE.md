## Summary

<!-- What changes, and why. Link the issue if there is one. -->

## Testing

- [ ] `cmake --build build`
- [ ] `ctest --test-dir build --output-on-failure`
- [ ] `python tools/check_boot_chunk.py`
- [ ] `python tools/check_docs.py`
- [ ] `python tools/qdlua/qdlua.py selftest`
- [ ] `bash tools/check_lua_syntax.sh`

Game build tested (SHA-256 from `DBHook.log`):

```
bootstrap: host sha256=
```

Behaviour notes / log excerpts:

```
```

## Checklist

- [ ] No game-derived data (executable, extracted or decompiled scripts, assets)
      is included.
- [ ] Lua API or behaviour changes are reflected in `docs/dbh-namespace.md` and
      `docs/status.md`.
- [ ] New engine addresses are version-keyed in the version DB, not hardcoded.
- [ ] Tests were added or updated for behaviour changes.
