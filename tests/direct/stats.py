#!/usr/bin/env python3
"""The packaged game's local stats (P0061), its start-up commands (P0062) and direct_host's wait for both.

The pinned exe is packaged and its own code runs: Com_Init's command-line parser, LiveStorage_FinishDownloadingStats
and the two completion functions, on the patched entries. Files are a dictionary; zlib is Python's; what the engine
does with finished stats (reset, version check, entitlements) is logged.
"""
import struct
import sys
import tempfile
import zlib
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools/offline'), str(ROOT / 'tests/differential')]
import package
from harness import Image, Machine, original_exe
from both_copies import both
from unicorn.x86_const import (UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9,
                               UC_X86_REG_RSP)

EXTRA = 0x20000000
STATS, LOADOUTS = 0x146A55AB0, 0x146A682BC
STATS_SIZE, LOADOUTS_SIZE = 0x93FC, 0x2414
HAVE_STATS, RETRY, NEEDED, HAVE_LOADOUTS = 0x146A5EEB0, 0x146A5EEB1, 0x146A5EEB2, 0x146A6A6D4
TASKS = 0x146A76C50
HOME = b'C:\\home'


class Game:
    def __init__(self, directory):
        output = Path(directory) / 'package'
        package.package(original_exe(package.BUILD), ROOT / 'build' / package.BUILD / 'enhanced/recon.dll', output)
        exe, self.dll = Image(output / 'iw6mp64_enhanced.exe'), Image(output / 'recon.dll')
        self.m = m = Machine(exe, self.dll)
        for slot, name in exe.iat.items():
            if name.startswith('recon.dll!'):
                m.mu.mem_write(slot, struct.pack('<Q', self.dll.exports[name.split('!', 1)[1]]))
        m.mu.mem_map(EXTRA, 0x40000)
        m.mu.mem_write(EXTRA + 0x100, struct.pack('<Q', EXTRA + 0x200))
        m.mu.mem_write(EXTRA + 0x200, HOME + b'\0')
        self.put(0x149B041F0, struct.pack('<Q', EXTRA + 0xF0))      # fs_homepath's dvar: its string at +0x10
        self.put(0x146A6CB00, struct.pack('<Q', EXTRA + 0x1000))    # LiveStorage_Init's two dwFileTasks
        self.put(0x146A6CB10, struct.pack('<Q', EXTRA + 0x2000))
        self.files, self.handles, self.log, self.markers, self.error = {}, {}, [], [], 0
        self.unreadable = self.full = self.no_folder = False
        for name in ('CreateFileA', 'ReadFile', 'WriteFile', 'CloseHandle', 'DeleteFileA', 'MoveFileExA',
                     'GetLastError', 'FlushFileBuffers', 'OutputDebugStringA'):
            m.on_import('kernel32.dll!' + name, getattr(self, name))
        log = self.log
        def seen(name, value=0, args=2):
            regs = (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8)[:args]
            def fake(mu):
                log.append((name, *(mu.reg_read(r) & 0xFFFFFFFF for r in regs)))
                return value
            return fake
        quiet = lambda mu: 0
        self.fakes = {a: quiet for a in (0x1405F2920, 0x14064C5A0, 0x14064C6E0, 0x1404ECC20, 0x14017A790, 0x140453B10,
                                         0x14047D560, 0x14047D720, 0x14045BF00, 0x14045BE50, 0x14045A8B0, 0x1405F3D90,
                                         0x140534A60, 0x140534B60, 0x1404E9A40, 0x1405DA0D0)}
        self.put(0x146B68680, struct.pack('<Q', EXTRA + 0x3000))    # the string table's reference counts
        self.fakes.update({
            0x140534C60: lambda mu: EXTRA + 0x10000,                # LargeLocal::GetBuf
            0x14044E130: self.compress, 0x14044E7C0: self.decompress, 0x14052C210: self.build_path,
            0x14052D2F0: self.make_folder, 0x14052C580: quiet,
            0x140454DB0: seen('ResetStats'), 0x140455080: seen('ResetStatsWithConfirmation', args=3),
            0x140450480: seen('InitLoadoutData'), 0x14044F370: seen('FinalizeStatsRead'),
            0x140457E80: seen('LoadoutVersion', 1), 0x14045FB30: seen('Com_Error', args=1),
        })

    def put(self, address, data):
        self.m.mu.mem_write(address, data)

    def get(self, address, size=1):
        data = bytes(self.m.mu.mem_read(address, size))
        return data[0] if size == 1 else data

    def call(self, va, args=(), ret='void', setup=None, **more):
        """Runs va and keeps what it wrote, as a process does."""
        result = self.m.call(va, list(args), ret=ret, setup=setup, fakes=both(self.dll, {**self.fakes, **more.pop('fakes', {})}),
                             limit=20_000_000, **more)
        assert not isinstance(result[0], str), result[0]
        for address, value in result[2].items():
            self.m.mu.mem_write(address, value)
        return result[0]

    # Win32 and the engine's helpers
    def ret(self, mu, value):
        mu.reg_write(UC_X86_REG_RAX, value & 0xFFFFFFFFFFFFFFFF)

    def text(self, mu, register):
        return self.m.read_cstr(mu.reg_read(register))

    def CreateFileA(self, mu):
        path = self.text(mu, UC_X86_REG_RCX)
        disposition = struct.unpack('<I', mu.mem_read(mu.reg_read(UC_X86_REG_RSP) + 0x28, 4))[0]
        assert path.startswith(HOME + b'\\players2\\'), path
        if disposition == 3 and (self.unreadable or path not in self.files):
            self.error = 32 if self.unreadable else 2
            return self.ret(mu, -1)
        if disposition == 2 and self.no_folder:
            self.error = 3
            return self.ret(mu, -1)
        if disposition == 2:
            self.files[path] = b''
        handle = 0x100 + len(self.handles)
        self.handles[handle] = [path, 0]
        self.ret(mu, handle)

    def ReadFile(self, mu):
        handle = self.handles[mu.reg_read(UC_X86_REG_RCX)]
        data = self.files[handle[0]][handle[1]:][:mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF]
        handle[1] += len(data)
        self.m._emulated_write(mu.reg_read(UC_X86_REG_RDX), data)
        self.m._emulated_write(mu.reg_read(UC_X86_REG_R9), struct.pack('<I', len(data)))
        self.ret(mu, 1)

    def WriteFile(self, mu):
        size = mu.reg_read(UC_X86_REG_R8) & 0xFFFFFFFF
        data = bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RDX), size))[:100 if self.full else size]
        self.files[self.handles[mu.reg_read(UC_X86_REG_RCX)][0]] += data
        self.m._emulated_write(mu.reg_read(UC_X86_REG_R9), struct.pack('<I', len(data)))
        self.ret(mu, 0 if self.full else 1)

    def CloseHandle(self, mu):
        del self.handles[mu.reg_read(UC_X86_REG_RCX)]
        self.ret(mu, 1)

    def DeleteFileA(self, mu):
        self.ret(mu, self.files.pop(self.text(mu, UC_X86_REG_RCX), None) is not None)

    def MoveFileExA(self, mu):
        assert mu.reg_read(UC_X86_REG_R8) & 1  # replace the old file
        self.files[self.text(mu, UC_X86_REG_RDX)] = self.files.pop(self.text(mu, UC_X86_REG_RCX))
        self.ret(mu, 1)

    def GetLastError(self, mu):
        self.ret(mu, self.error)

    def FlushFileBuffers(self, mu):
        self.ret(mu, 1)

    def OutputDebugStringA(self, mu):
        self.markers.append(self.text(mu, UC_X86_REG_RCX))

    def compress(self, mu):
        data = zlib.compress(bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF)))
        self.m._emulated_write(mu.reg_read(UC_X86_REG_R8), data)
        return len(data)

    def decompress(self, mu):
        packed = bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF))
        try:
            data = zlib.decompress(packed)
        except zlib.error:
            return 0
        self.m._emulated_write(mu.reg_read(UC_X86_REG_R8), data)
        return len(data)

    def build_path(self, mu):
        parts = [self.text(mu, r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8)]
        self.m._emulated_write(mu.reg_read(UC_X86_REG_R9), b'\\'.join(parts) + b'\0')

    def make_folder(self, mu):
        assert self.text(mu, UC_X86_REG_RDX) == b'players2'
        self.no_folder = False
        return 1

    # The stats
    def get_stats(self):
        """The engine's own request, from the original's entry: what CL_MapLoading calls."""
        self.log.clear()
        self.put(HAVE_STATS, b'\0')
        self.put(HAVE_LOADOUTS, b'\0')
        self.call(0x14044EF90, [0])
        assert not any(self.get(TASKS + 8 + 0x70 * i + 0x54) for i in range(0x20)), 'a task was left running'
        assert not self.handles, 'a file was left open'
        return list(self.log)

    def save(self):
        self.put(NEEDED, b'\1')
        self.call(0x14045E9B0, [0])
        assert not self.handles, 'a file was left open'


def check_stats(g):
    path = {n: HOME + b'\\players2\\' + n for n in (b'mpdata', b'mpdataex')}
    # No files: Demonware's "no such file", on which the engine makes the default stats.
    assert g.get_stats() == [('ResetStats', 0, 0), ('InitLoadoutData', 0, 0)], g.log
    assert g.get(HAVE_STATS) == 1 and g.get(HAVE_LOADOUTS) == 1

    stats = bytes((i * 7 ^ i >> 5) & 0xFF for i in range(STATS_SIZE))
    loadouts = bytes((i * 3) & 0xFF for i in range(LOADOUTS_SIZE))
    g.put(STATS + 4, stats)
    g.put(LOADOUTS + 4, loadouts)
    # Unchanged stats aren't written; the first write makes the folder; the files are the engine's upload format.
    g.call(0x14045E9B0, [0])
    assert not g.files
    g.no_folder = True
    g.save()
    assert set(g.files) == set(path.values()), list(g.files)
    for name, data in ((b'mpdata', stats), (b'mpdataex', loadouts)):
        assert g.files[path[name]] == struct.pack('<I', zlib.crc32(data)) + zlib.compress(data), name
    assert g.get(NEEDED) == 0 and g.get(RETRY) == 0

    # Read back through the engine's completion functions.
    g.put(STATS, bytes(STATS_SIZE + 4))
    g.put(LOADOUTS, bytes(LOADOUTS_SIZE + 4))
    assert g.get_stats() == [('FinalizeStatsRead', 0, 0), ('LoadoutVersion', 0, 0)], g.log
    assert g.get(STATS, STATS_SIZE + 4) == struct.pack('<I', zlib.crc32(stats)) + stats
    assert g.get(LOADOUTS, LOADOUTS_SIZE + 4) == struct.pack('<I', zlib.crc32(loadouts)) + loadouts
    # Stats that are there aren't read again.
    g.log.clear()
    g.call(0x14044EF90, [0])
    assert not g.log
    # The client's copy.
    g.call(0x14044B8A0, [0], fakes={0x140345180: lambda mu: 0})
    assert g.get(0x146A6CB30, STATS_SIZE) == stats and g.get(0x146A6CB28) == 1

    # A full disk leaves the old file, no half-written one, and a retry.
    before = dict(g.files)
    g.full = True
    g.save()
    assert g.files == before and g.get(NEEDED) == 1 and g.get(RETRY) == 1
    g.full = False
    g.save()
    assert g.files == before and g.get(NEEDED) == 0 and g.get(RETRY) == 0

    # Damaged files: the engine's own message and reset, whatever the size.
    good = g.files[path[b'mpdata']]
    for bad in (b'', good[:4], good[:4] + b'junk' * 10, good + bytes(STATS_SIZE)):
        g.files[path[b'mpdata']] = bad
        assert ('ResetStatsWithConfirmation', 0, 0, 1) in g.get_stats(), (len(bad), g.log)
    g.files[path[b'mpdata']] = good

    # A file that can't be opened: default stats for the session, and the player's file is left alone.
    g.unreadable = True
    assert ('ResetStats', 0, 0) in g.get_stats()
    g.unreadable = False
    g.save()
    assert g.files == before

    # A file that isn't the stats has no request behind it: it fails, and its task is freed.
    g.put(TASKS + 8 + 0x54, b'\1')
    assert g.call(0x1405D9200, [TASKS + 8, EXTRA + 0x4000], ret='int') == 2 and g.get(TASKS + 8 + 0x54) == 0


def ready_fakes(ready):
    return {0x14036CCC0: lambda mu: 2 if ready else 0, 0x14036D3A0: lambda mu: 0 if ready else 1}


def check_front_end(g):
    """The front end asks every frame. Nothing is read before the zones the stats are made from are loaded."""
    g.put(0x143AF5CF0, struct.pack('<Q', 1))
    for ready in (False, True):
        g.put(HAVE_STATS, b'\0')
        g.put(HAVE_LOADOUTS, b'\0')
        g.call(0x14045DC40, [0], fakes=ready_fakes(ready))
        running = [g.get(TASKS + 8 + 0x70 * i + 0x54) for i in range(3)]
        assert running == ([1, 1, 0] if ready else [0, 0, 0]), (ready, running)
    g.log.clear()
    g.call(0x14045DEC0, [0])
    assert g.log == [('FinalizeStatsRead', 0, 0), ('LoadoutVersion', 0, 0)], g.log


def check_commands(g):
    """Com_Init's parser keeps every +command; the pinned original keeps only four."""
    text = b'+set fs_homepath "C:\\home" +direct_player 1122334455667788 "A" +coreMode 1 +direct_host 127.0.0.1:1 mp_x war'
    def lines(game_machine):
        got = []
        def stop(mu):
            count = struct.unpack('<i', mu.mem_read(0x146A7E7C0, 4))[0]
            for p in struct.unpack(f'<{count}Q', mu.mem_read(0x146A7E7D0, 8 * count)):
                got.append(game_machine.read_cstr(p).strip())
            mu.emu_stop()
        game_machine.call(0x140461550, [text + b'\0'], ret='void', fakes={0x140462FF0: stop})
        return [l for l in got if l]
    assert lines(g.m) == [l.strip() for l in text.split(b'+') if l], lines(g.m)
    assert lines(Machine(Image(original_exe(package.BUILD)), g.dll)) == [b'coreMode 1']


def check_home_path(g):
    """fs_homepath's default is the command line's, from the patched entry."""
    def home(*commands):
        def setup(w):
            w.u32(0x146A7E7C0, len(commands))
            for i, c in enumerate(commands):
                w.u64(0x146A7E7D0 + 8 * i, w.cstr(c))
        got = g.m.call(0x140548F80, [], ret='cstr', setup=setup)[0]
        return got
    assert home(b'', b'set com_maxfps 10 ', b'set fs_homepath "C:\\my home" ') == b'C:\\my home'
    assert home(b'', b'set fs_basepath C:\\x ') is None and home() is None
    assert home(b'set fs_homepath ' + b'x' * 300) is None


def check_home_search_path(g):
    """The engine's FS_Startup, with the package's one changed call: a profile folder's players2 is searched, before the
    installation's, and nothing else changes."""
    def startup(home):
        added = []
        def setup(w):
            for slot, value in ((0x149B041F0, home), (0x149B041F8, b'C:\\game'), (0x149B04200, b''), (0x149B04208, b''), (0x149B04218, b'')):
                w.u64(slot, w.alloc(b'\0' * 16 + struct.pack('<Q', w.cstr(value))))
            w.u32(0x1499D25E8, 0)
        def directory(mu):
            added.append((g.text(mu, UC_X86_REG_RCX), g.text(mu, UC_X86_REG_RDX)))
        g.call(0x14052E070, [b'main\0'], setup=setup,
               fakes={0x14052D850: lambda mu: 0, 0x1404649C0: lambda mu: 0, 0x14053C370: lambda mu: 0,
                      0x140546CC0: lambda mu: g.ret(mu, mu.reg_read(UC_X86_REG_RDX)),  # va("%s_shared")
                      0x14052BEB0: directory, 0x14052C1A0: directory})
        return added
    added = startup(b'D:\\one')
    folder, game = (b'D:\\one', b'players2'), (b'C:\\game', b'players2')
    assert added.count(folder) == 1 and (b'D:\\one', b'main') in added and game in added, added
    assert added.index(folder) > max(i for i, a in enumerate(added) if a == game)  # added later: searched first
    same = startup(b'C:\\game')
    assert set(same) <= {a for a in added if a[0] == b'C:\\game'}, same


def check_host_waits(g):
    commands = {}
    def register(mu):
        commands[g.text(mu, UC_X86_REG_RCX)] = mu.reg_read(UC_X86_REG_RDX)
    g.call(0x14054F200, fakes={0x1404448D0: register, 0x14054EFD0: lambda mu: 0})
    g.put(0x143E96821, b'\1')
    g.put(0x143E96890, struct.pack('<i', 0))
    words = [b'direct_host', b'127.0.0.1:27016', b'mp_prisonbreak', b'war']
    def arguments(w):
        w.u32(0x1469CECF0, 0)
        w.u32(0x1469CED34, len(words))
        w.u64(0x1469CED58, w.alloc(struct.pack('<4Q', *(w.cstr(a) for a in words))))
    added = []
    add = {0x1404443E0: lambda mu: added.append(g.text(mu, UC_X86_REG_RDX))}
    result = lambda: g.call(g.dll.exports['Iw6DirectResult'], ret='int')
    g.put(HAVE_STATS, b'\0')
    for ready in (False, True):  # no zones, then zones and no stats
        added.clear()
        g.call(commands[b'direct_host'], setup=arguments, fakes={**ready_fakes(ready), **add})
        assert added == [b'wait 1\ndirect_host 127.0.0.1:27016 mp_prisonbreak war\n'] and result() == 6, added
    assert g.markers.count(b'IW6D:DIRECT_HOST_WAITING') == 1
    added.clear()
    g.put(HAVE_STATS, b'\1')
    g.put(HAVE_LOADOUTS, b'\1')
    g.call(commands[b'direct_host'], setup=arguments, fakes={**ready_fakes(True), **add})
    assert not added and result() == -9  # it goes on: here, to there being no player configured
    g.put(HAVE_STATS, b'\0')
    words[2] = b'mp;quit'
    g.call(commands[b'direct_host'], setup=arguments, fakes={**ready_fakes(True), **add})
    assert not added and result() == -6


def main():
    with tempfile.TemporaryDirectory() as directory:
        game = Game(directory)
        for check in (check_stats, check_front_end, check_commands, check_home_path, check_home_search_path, check_host_waits):
            check(game)
            print('ok  ', check.__name__)
    print('PASS: local stats through the engine\'s completion functions; start-up commands; direct_host waits for both')


if __name__ == '__main__':
    main()
