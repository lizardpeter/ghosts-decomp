// Pre-analysis: create every function the build's PDB lists, at its address and with its name, before Ghidra
// analyses the program. For builds whose PDB Ghidra's own importer cannot load (the Xbox 360 clients: it stops
// on a big-endian bitfield struct and drops the whole PDB) and whose function bounds it cannot read from the
// exception directory (no .pdata support for PowerPC). The table comes from tools/pdb/extract.py, which reads
// the PDB with llvm-pdbutil; the types come from its types.h, not from Ghidra.
// Args: <analysis/<build>/pdb/functions.tsv>
//@category IW6
import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;

import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.address.AddressSet;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.SourceType;

public class SeedFunctions extends GhidraScript {
	@Override
	public void run() throws Exception {
		File tsv = new File(getScriptArgs()[0]);
		int created = 0, existing = 0, named = 0, failed = 0, rows = 0;
		try (BufferedReader r = new BufferedReader(new FileReader(tsv))) {
			String line = r.readLine(); // header: va size name scope module ...
			while ((line = r.readLine()) != null) {
				String[] c = line.split("\t", -1);
				if (c.length < 3 || c[0].isEmpty()) {
					continue;
				}
				rows++;
				Address a = toAddr(Long.parseLong(c[0], 16));
				long size = c[1].isEmpty() ? 0 : Long.parseLong(c[1]);
				if (getMemoryBlock(a) == null || !getMemoryBlock(a).isExecute()) {
					failed++;
					continue;
				}
				Function f = getFunctionAt(a);
				if (f == null) {
					AddressSet body = new AddressSet(a, size > 0 ? a.add(size - 1) : a);
					new DisassembleCommand(body, null, true).applyTo(currentProgram, monitor);
					CreateFunctionCmd cmd = new CreateFunctionCmd(a);
					if (cmd.applyTo(currentProgram, monitor)) {
						f = getFunctionAt(a);
						created++;
					}
				}
				else {
					existing++;
				}
				if (f == null) {
					failed++;
					continue;
				}
				String name = c[2].replace(' ', '_');
				try {
					f.setName(name, SourceType.IMPORTED);
					named++;
				}
				catch (Exception e) {
					// a name Ghidra rejects stays the default FUN_ name; the PDB table still has it
				}
			}
		}
		println(String.format("seeded %d PDB functions: %d created, %d already present, %d named, %d failed", rows,
			created, existing, named, failed));
	}
}
