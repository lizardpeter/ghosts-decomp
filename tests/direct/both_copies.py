"""An engine function exists twice once src/ has it: the exe's, and the enhanced DLL's own copy, which enhanced code calls.
A test that fakes one by its address in the exe means both."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import symbols  # noqa: E402

_names = {}
for _name, (_va, _kind) in symbols.table("iw6mp64_MSStore_ship").items():
    if _kind == "function":
        _names.setdefault(_va, []).append(_name)


def both(dll, fakes):
    """fakes ({address in the exe: function}) with the DLL's copies of the same functions added."""
    out = dict(fakes or {})
    for va, fn in (fakes or {}).items():
        for name in _names.get(va, ()):
            if name in dll.exports:
                out.setdefault(dll.exports[name], fn)
    return out
