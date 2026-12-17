"""Differential cases for the AMD CrossFire check against the Store build: sub_140631850 (gfx_d3d/r_init.cpp).

agsInit succeeds or not. A random set of up to 18 display devices: EnumDisplayDevicesA fails past the last; each
has StateFlags with or without DISPLAY_DEVICE_ATTACHED_TO_DESKTOP, an EnumDisplaySettingsExA that succeeds or not
and a position, which MonitorFromPoint turns into one of a few monitor handles (or NULL). The adapter is a COM model
whose EnumOutputs hands out a few outputs and then DXGI_ERROR_NOT_FOUND; each output's GetDesc writes a description
whose monitor is one of the handles, another or NULL. agsCrossfireGetGPUCount returns success or not and a GPU count
per display index. Every import call is logged with its arguments, the buffers handed to EnumDisplayDevicesA and
EnumDisplaySettingsExA by the content they come in with (cb and dmSize set, the rest zero), and the COM calls (with
the Releases) are compared, so are the result and the outputs left unreleased.
"""
import random
import struct

from unicorn.x86_const import UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9

from com import ComModel

STORE = "iw6mp64_MSStore_ship"
ADAPTER, OUTPUT = "IDXGIAdapter", "IDXGIOutput"
NOT_FOUND = 0x887A0002
HMONITORS = (0x6D0000, 0x6D0010, 0x6D0020, 0x6D0030)
DD_SIZE, DM_SIZE = 0x1A8, 0x9C

M = {}


def _ret(mu, v):
    mu.reg_write(UC_X86_REG_RAX, v & 0xFFFFFFFFFFFFFFFF)


def _input(r):
    ags = r.random() < 0.9
    devices = [(r.choice([0, 1, 1, 1, 2, 3, 0x80000000, 0x80000001]), r.random() < 0.85,
                (r.randrange(-4000, 8000), r.randrange(-2000, 4000)), r.choice(HMONITORS + (0,)))
               for _ in range(r.choice([0, 1, 2, 3, 5, 16, 17, 18]))]
    outputs = [r.choice(HMONITORS + (0, 0x6D0040)) for _ in range(r.choice([0, 1, 1, 2, 3, 5]))]
    gpus = {i: (r.random() < 0.8, r.choice([0, 1, 1, 2, 2, 4, -1])) for i in range(18)}

    def setup(w):
        M["m"] = m = w.m

        def log(*a):
            m.observed.append(a)

        def ags_init(mu):
            log("agsInit")
            _ret(mu, 1 if ags else 0)

        def ags_deinit(mu):
            log("agsDeInit")
            _ret(mu, 1)

        def enum_devices(mu):
            i, dd = mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF, mu.reg_read(UC_X86_REG_R8)
            log("EnumDisplayDevicesA", mu.reg_read(UC_X86_REG_RCX), i, bytes(mu.mem_read(dd, DD_SIZE)),
                mu.reg_read(UC_X86_REG_R9) & 0xFFFFFFFF)
            if i >= len(devices):
                return _ret(mu, 0)
            name = f"\\\\.\\DISPLAY{i + 1}".encode()
            mu.mem_write(dd + 4, name + b"\0")
            mu.mem_write(dd + 0xA4, struct.pack("<I", devices[i][0]))
            _ret(mu, 1)

        def enum_settings(mu):
            name, dm = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_R8)
            text = bytes(mu.mem_read(name, 32)).split(b"\0")[0]
            log("EnumDisplaySettingsExA", text, mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF, bytes(mu.mem_read(dm, DM_SIZE)),
                mu.reg_read(UC_X86_REG_R9) & 0xFFFFFFFF)
            i = int(text[len(b"\\\\.\\DISPLAY"):]) - 1
            if not devices[i][1]:
                return _ret(mu, 0)
            mu.mem_write(dm + 0x2C, struct.pack("<ii", *devices[i][2]))
            _ret(mu, 1)

        def monitor_from_point(mu):
            pt = mu.reg_read(UC_X86_REG_RCX)
            x, y = struct.unpack("<ii", struct.pack("<Q", pt))
            log("MonitorFromPoint", x, y, mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF)
            match = [d[3] for d in devices if d[2] == (x, y)]
            _ret(mu, match[0] if match else 0)

        def gpu_count(mu):
            i, out = mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF, mu.reg_read(UC_X86_REG_RDX)
            log("agsCrossfireGetGPUCount", i)
            ok, n = gpus.get(i, (False, 0))
            if ok:
                mu.mem_write(out, struct.pack("<i", n))
            _ret(mu, 1 if ok else 0)

        for name, fn in {"user32.dll!EnumDisplayDevicesA": enum_devices,
                         "user32.dll!EnumDisplaySettingsExA": enum_settings,
                         "user32.dll!MonitorFromPoint": monitor_from_point,
                         "amd_ags64.dll!agsInit": ags_init, "amd_ags64.dll!agsDeInit": ags_deinit,
                         "amd_ags64.dll!agsCrossfireGetGPUCount": gpu_count}.items():
            m.on_import(name, fn)

        handed = []

        def enum_outputs(call):
            i = call.arg(0) & 0xFFFFFFFF
            if i >= len(outputs):
                return NOT_FOUND
            handed.append(call.out_object(1, OUTPUT))
            return 0

        def get_desc(call):
            idx = len(handed) - 1  # the output just handed out
            desc = bytearray(0x60)
            struct.pack_into("<Q", desc, 0x58, outputs[idx])
            call.write(call.arg(0), bytes(desc))
            return 0

        model = ComModel({(ADAPTER, 7 * 8): "ip", (OUTPUT, 7 * 8): "p", (OUTPUT, 2 * 8): ""},
                         {(ADAPTER, 7 * 8): enum_outputs, (OUTPUT, 7 * 8): get_desc})
        model.install(m)
        M["outputs"] = handed
        M["adapter"] = model.new(ADAPTER)
    return {"args": [0x00800000 + 0xA0000], "setup": setup}  # com.py: the first object (the adapter)


def case(symbol, seed, make, n, ret="void", fakes=None):
    r = random.Random(seed)
    return {"symbol": symbol, "build": STORE, "ret": ret, "fakes": fakes or {}, "inputs": [make(r) for _ in range(n)]}


CASES = [case("?sub_140631850@@YA_NPEAUIDXGIAdapter@@@Z", 0x31850, _input, 250, ret="char")]
