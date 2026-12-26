"""Map only selected open-source library functions from the checked-in x64 listings into Unicorn."""
import hashlib
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

from unicorn import UC_PROT_EXEC, UC_PROT_READ

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT))
from differential.harness import Machine  # noqa: E402
from tools.external.source_traces import HEADER, read_rows  # noqa: E402

INSN = re.compile(r"^  ([0-9A-F]{9})  ([0-9A-F]+) +")


class SampleMachine(Machine):
    """Count top-level comparisons only. A nested call does not cover a separate case."""
    def __init__(self):
        super().__init__()
        self.calls = Counter()

    def call(self, va, *args, **kwargs):
        result = super().call(va, *args, **kwargs)
        self.calls[f"{va:09X}"] += 1
        return result


def check_body(va, instructions, entry):
    payload = b"".join(part for _, part in instructions)
    if (len(instructions) != int(entry["instructions"]) or len(payload) != int(entry["size"])
            or hashlib.sha256(payload).hexdigest() != entry["bytes_sha256"]):
        raise ValueError(f"{va}: listing does not match the function inventory")
    if not instructions or instructions[0][0] != int(va, 16):
        raise ValueError(f"{va}: expected the entry instruction first")
    if any(a + len(raw) > b for (a, raw), (b, _) in zip(instructions, instructions[1:])):
        raise ValueError(f"{va}: overlapping or out-of-order instructions")


def callback_pages(machine, targets):
    """Make only missing callback pages executable. A second suite can share an import page."""
    mapped = list(machine.mu.mem_regions())
    for page in sorted({target & ~4095 for target in targets}):
        if not any(lo <= page <= hi for lo, hi, _ in mapped):
            machine.mu.mem_map(page, 4096, UC_PROT_READ | UC_PROT_EXEC)
            machine.poke(page, b"\xcc" * 4096)


def read_bodies(build, selected):
    """selected is {hex address: library}. Map pages read/execute with holes filled by INT3."""
    folder = ROOT / "analysis" / build
    libs = {r["va"]: r["library"] for r in read_rows(ROOT / "records/library.tsv")
            if r["build"] == build and r["upstream"] == "yes"}
    inventory = {r["va"]: r for r in read_rows(folder / "functions.tsv")}
    for va, library in selected.items():
        if libs.get(va) != library:
            raise ValueError(f"{build} {va}: no upstream {library} attribution")
    bodies = defaultdict(list)
    for path in sorted((folder / "disasm").rglob("*.asm")):
        current = None
        with path.open() as stream:
            for line in stream:
                if line.startswith("; "):
                    current = HEADER.match(line)[1]
                elif current in selected and (m := INSN.match(line)):
                    bodies[current].append((int(m[1], 16), bytes.fromhex(m[2])))
    for va in selected:
        check_body(va, bodies[va], inventory[va])
    return dict(bodies)


def map_bodies(bodies, selected):
    """Map only a suite's declared dependencies. Never inherit another suite's fixture pages."""
    machine = SampleMachine()
    mapped = set()
    for va in selected:
        for pos, raw in bodies[va]:
            for page in {pos & ~4095, (pos + len(raw) - 1) & ~4095} - mapped:
                machine.mu.mem_map(page, 4096, UC_PROT_READ | UC_PROT_EXEC)
                machine.poke(page, b"\xcc" * 4096)
                mapped.add(page)
            machine.poke(pos, raw)
    return machine


def load(build, selected):
    return map_bodies(read_bodies(build, selected), selected)
