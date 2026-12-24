"""Fakes that log: a function of the original replaced, for both runs, by one that records its arguments and returns what
the test says. `begin(w.m)` in an input's setup says which machine the log belongs to."""
from win32_display import CURRENT, log_value


def begin(machine):
    CURRENT["m"] = machine


def text_at(mu, va, most=16384):
    """The whole C string at an address, wherever its memory ends."""
    out = b""
    while va and len(out) < most:
        chunk = bytes(mu.mem_read(va, 64 - va % 64))
        end = chunk.find(b"\0")
        if end >= 0:
            return out + chunk[:end]
        out, va = out + chunk, va + len(chunk)
    return out


def log(name, sig, result=None, after=None):
    """sig: a letter an argument, as win32_display.log_value takes them. result: a value or a function of mu. after:
    called with (machine, mu) once the call is logged; what it returns, if anything, is logged as well."""
    def run(mu):
        m = CURRENT.get("m")
        if m is not None:
            m.observed.append(("call", name, *(log_value(mu, c, i) for i, c in enumerate(sig))))
            if after:
                more = after(m, mu)
                if more is not None:
                    m.observed.append(("call", name, *more))
        return result(mu) if callable(result) else result
    return run
