"""The Vulkan device's exclusive fullscreen and display wait (enhanced/gfx_vk/vk_device.cpp, records/patches.tsv P0081,
P0082), against a scripted driver: the software driver the other tests run on has neither extension.

What must hold: a request makes the swap chain again with VK_EXT_full_screen_exclusive's structures (application
controlled, the monitor) and takes the display; giving it back releases it and makes an ordinary one; a driver that
refuses the exclusive swap chain gets an ordinary one, made without the retired one, and one that won't give the display is asked a
bounded number of times; losing the display (another window in front) isn't an error; presents are numbered from 1 on each swap
chain and the wait is for the right one.
"""
import struct

from win32_display import CB_REGION, CURRENT, Callbacks, arg

RESIZE = "?GfxVk_ResizeSwapChain@@YA_NII_N@Z"
REQUEST = "?GfxVk_RequestExclusive@@YA_NPEAX@Z"
BEGIN, END = "?GfxVk_BeginFrame@@YAPEAUVkCommandBuffer_T@@XZ", "?GfxVk_EndFrame@@YA_NXZ"
WAIT = "?GfxVk_WaitForPresent@@YA_NI_K@Z"
VIEW = "?GfxVkImage_CreateView@@YAPEAUVkImageView_T@@PEAUGfxVkImage@@W4VkImageViewType@@IIII@Z"
TRANSITION = "?GfxVkImage_Transition@@YAXPEAUVkCommandBuffer_T@@PEAUGfxVkImage@@W4VkImageLayout@@@Z"
LOST = -1000255000 & 0xFFFFFFFF
OUT_OF_DATE = -1000001004 & 0xFFFFFFFF
REFUSED = -3 & 0xFFFFFFFF
MONITOR = 0x6D0010
FUNCTIONS = CB_REGION + 0x8000  # what the driver's function pointers point at


def _functions():
    """The device functions in VkApi's order, from vk_api.h."""
    import re
    from harness import ROOT
    text = (ROOT / "enhanced" / "gfx_vk" / "vk_api.h").read_text()
    names = ["GetInstanceProcAddr"]
    for group in ("GLOBAL", "INSTANCE", "SURFACE", "DEVICE", "SWAPCHAIN", "PRESENT_WAIT", "FULL_SCREEN_EXCLUSIVE"):
        body = re.search(r"#define GFXVK_%s_FUNCTIONS\(X\) \\\n((?:.*\\\n)*.*)\n" % group, text).group(1)
        names += re.findall(r"X\((\w+)\)", body)
    return names


class Driver:
    def __init__(self, env):
        self.env, self.mem, self.log = env, {}, []
        self.next_chain = 0x9000
        self.create, self.acquire, self.image, self.present, self.wait = [], [], [], [], []
        self.names = _functions()


    def call(self, symbol, args=(), ret="char"):
        env, m = self.env, self.env.machine
        fakes = {}

        def named(name):
            def run(mu):
                return self.handle(name, mu)
            return run
        for i, name in enumerate(self.names):
            fakes[FUNCTIONS + 16 * i] = named(name)
        fakes[VIEW] = lambda mu: 0xABC0
        fakes[TRANSITION] = lambda mu: None

        def setup(w):
            CURRENT["m"] = w.m
            Callbacks(w.m)
            for a, b in self.mem.items():
                w.write(a, b)
            for i in range(len(self.names)):
                w.u64(env.data("vk") + 8 * i, FUNCTIONS + 16 * i)
        value, _, written, _ = env.call(symbol, list(args), ret, setup, fakes)
        assert not isinstance(value, str), value
        self.mem.update(written)
        return value

    def handle(self, name, mu):
        write = self.env.machine._emulated_write
        if name == "GetPhysicalDeviceSurfaceCapabilitiesKHR":
            write(arg(mu, 2), struct.pack("<2I2I2I2IIIIII", 2, 8, 1920, 1080, 1, 1, 4096, 4096, 1, 1, 1, 1, 0x1F))
        elif name == "GetPhysicalDeviceSurfaceFormatsKHR":
            write(arg(mu, 2), struct.pack("<I", 1))
            write(arg(mu, 3), struct.pack("<2I", 44, 0))
        elif name == "GetPhysicalDeviceSurfacePresentModesKHR":
            write(arg(mu, 2), struct.pack("<I", 1))
            write(arg(mu, 3), struct.pack("<I", 0))
        elif name == "CreateSwapchainKHR":
            info = bytes(mu.mem_read(arg(mu, 1), 0x68))
            chain = []
            p = struct.unpack("<Q", info[8:16])[0]
            while p:
                kind, _, following, value = struct.unpack("<IIQQ", bytes(mu.mem_read(p, 24)))
                chain.append((kind, value & 0xFFFFFFFF if kind == 1000255000 else value))
                p = following
            old = struct.unpack("<Q", info[0x60:0x68])[0]
            result = self.create.pop(0) if self.create else 0
            self.log.append((name, tuple(chain), old, result))
            if not result:
                self.next_chain += 1
                write(arg(mu, 3), struct.pack("<Q", self.next_chain))
            return result
        elif name == "GetSwapchainImagesKHR":
            write(arg(mu, 2), struct.pack("<I", 3))
            if arg(mu, 3):
                write(arg(mu, 3), struct.pack("<3Q", 0xA1, 0xA2, 0xA3))
        elif name in ("DestroySwapchainKHR", "ReleaseFullScreenExclusiveModeEXT"):
            self.log.append((name, arg(mu, 1)))
        elif name == "AcquireFullScreenExclusiveModeEXT":
            result = self.acquire.pop(0) if self.acquire else 0
            self.log.append((name, arg(mu, 1), result))
            return result
        elif name == "AcquireNextImageKHR":
            result = self.image.pop(0) if self.image else 0
            self.log.append((name, arg(mu, 1), result))
            return result
        elif name == "QueuePresentKHR":
            info = bytes(mu.mem_read(arg(mu, 1), 0x40))
            p = struct.unpack("<Q", info[8:16])[0]
            ident = None
            if p:
                kind, _, _, _, _, ids = struct.unpack("<IIQIIQ", bytes(mu.mem_read(p, 32)))
                assert kind == 1000294000, kind
                ident = struct.unpack("<Q", bytes(mu.mem_read(ids, 8)))[0]
            result = self.present.pop(0) if self.present else 0
            self.log.append((name, ident, result))
            return result
        elif name == "WaitForPresentKHR":
            result = self.wait.pop(0) if self.wait else 0
            self.log.append((name, arg(mu, 1), arg(mu, 2), arg(mu, 3), result))
            return result
        elif name in ("CreateSemaphore", "CreateFence"):
            write(arg(mu, 3), struct.pack("<Q", 0x5E0))
        return 0

    def take(self):
        log, self.log = self.log, []
        return log


def _driver(env, exclusive=True, wait=True):
    d = Driver(env)
    flags = env.data("gfxVk_testOffsets")
    present_wait, full_screen, has_chain = struct.unpack("<3i", bytes(env.machine.mu.mem_read(flags, 12)))
    base = env.data("gfxVk")
    d.mem[base + present_wait] = bytes([wait])
    d.mem[base + full_screen] = bytes([exclusive])
    d.mem[base + has_chain] = b"\1"
    assert d.call(RESIZE, [1920, 1080, 0]) & 1
    d.take()
    return d


def _frame(d):
    d.call(BEGIN, ret="int64")
    assert d.call(END) & 1, "the frame failed"
    return d.take()


EXCLUSIVE = ((1000255000, 3), (1000255001, MONITOR))


def test_display_taken_and_given_back(env):
    d = _driver(env)
    log = _frame(d)
    assert [e[0] for e in log] == ["AcquireNextImageKHR", "QueuePresentKHR"], log
    assert d.call(REQUEST, [MONITOR]) & 1
    assert d.take() == []  # the thread that presents does it
    log = _frame(d)
    assert log[0] == ("CreateSwapchainKHR", EXCLUSIVE, 0x9001, 0) and log[1] == ("DestroySwapchainKHR", 0x9001), log
    assert log[2] == ("AcquireFullScreenExclusiveModeEXT", 0x9002, 0) and log[3][:2] == ("AcquireNextImageKHR", 0x9002), log
    assert "AcquireFullScreenExclusiveModeEXT" not in [e[0] for e in _frame(d)]  # held
    d.call(REQUEST, [0])
    log = _frame(d)
    assert log[0] == ("ReleaseFullScreenExclusiveModeEXT", 0x9002) and log[1] == ("CreateSwapchainKHR", (), 0x9002, 0), log
    assert "AcquireFullScreenExclusiveModeEXT" not in [e[0] for e in log], log


def test_exclusive_swap_chain_refused(env):
    d = _driver(env)
    d.call(REQUEST, [MONITOR])
    d.create = [REFUSED]
    log = _frame(d)
    assert log[:3] == [("CreateSwapchainKHR", EXCLUSIVE, 0x9001, REFUSED), ("DestroySwapchainKHR", 0x9001),
                       ("CreateSwapchainKHR", (), 0, 0)], log
    assert [e[0] for e in log[3:]] == ["AcquireNextImageKHR", "QueuePresentKHR"], log
    assert [e[0] for e in _frame(d)] == ["AcquireNextImageKHR", "QueuePresentKHR"]
    d.call(REQUEST, [MONITOR])  # asked again: tried again
    assert _frame(d)[0] == ("CreateSwapchainKHR", EXCLUSIVE, 0x9002, 0)


def test_display_not_given(env):
    d = _driver(env)
    d.call(REQUEST, [MONITOR])
    d.acquire = [REFUSED] * 200
    tries = sum(1 for _ in range(130) for e in _frame(d) if e[0] == "AcquireFullScreenExclusiveModeEXT")
    assert tries == 120, tries
    d = _driver(env)
    d.call(REQUEST, [MONITOR])
    d.acquire = [REFUSED, REFUSED, 0]
    assert sum(1 for _ in range(10) for e in _frame(d) if e[0] == "AcquireFullScreenExclusiveModeEXT") == 3


def test_display_lost(env):
    for where in ("present", "image"):
        d = _driver(env)
        d.call(REQUEST, [MONITOR])
        _frame(d)
        setattr(d, where, [LOST])
        log = _frame(d) + _frame(d)
        assert ("ReleaseFullScreenExclusiveModeEXT", 0x9002) not in log, (where, log)
        assert ("CreateSwapchainKHR", EXCLUSIVE, 0x9002, 0) in log, (where, log)
        assert ("AcquireFullScreenExclusiveModeEXT", 0x9003, 0) in log, (where, log)


def test_without_the_extension(env):
    d = _driver(env, exclusive=False, wait=False)
    assert not d.call(REQUEST, [MONITOR]) & 1
    assert _frame(d) == [("AcquireNextImageKHR", 0x9001, 0), ("QueuePresentKHR", None, 0)]
    assert d.call(WAIT, [0, 1000]) & 1 and d.take() == []


def test_waiting_for_the_display(env):
    d = _driver(env)
    assert d.call(WAIT, [1, 5000]) & 1 and d.take() == []  # nothing presented yet
    assert _frame(d)[-1] == ("QueuePresentKHR", 1, 0)
    assert d.call(WAIT, [1, 5000]) & 1 and d.take() == []  # no present before the first
    assert _frame(d)[-1] == ("QueuePresentKHR", 2, 0)
    d.wait = [2]  # VK_TIMEOUT
    assert not d.call(WAIT, [1, 5000]) & 1
    assert d.call(WAIT, [0, 7000]) & 1
    assert d.take() == [("WaitForPresentKHR", 0x9001, 1, 5000, 2), ("WaitForPresentKHR", 0x9001, 2, 7000, 0)]
    d.wait = [OUT_OF_DATE]
    assert d.call(WAIT, [0, 7000]) & 1  # nothing to wait for on a swap chain that is gone
    d.take()
    d.present = [OUT_OF_DATE]
    log = _frame(d)
    assert log[-1] == ("QueuePresentKHR", 3, OUT_OF_DATE)
    assert d.call(WAIT, [0, 7000]) & 1 and d.take()[0][2] == 2  # the failed one is never on screen
    assert _frame(d)[-1] == ("QueuePresentKHR", 1, 0)  # a new swap chain numbers them again
