# Function graph

`python3 tools/graph/sync.py` regenerates `analysis/graph/` locally from the function
tables, records and Ghidra call graphs. The manifest lists the import statements in
dependency order. No game files or database connection are required to generate it.

Run `python3 tools/graph/validate.py` before importing. It checks the graph name,
schema, import order, statements, row counts and hashes. Each row must agree with
the current build, source, function and call tables, including the order of
addresses and all internal caller, callee and kind triples. Validation is
read-only. Pass a directory to check a copy, or `--json` to capture counts.
The report counts each pair with both call kinds once in `both_kinds` and twice
in `calls`. The `omitted` and `offsets` columns count excluded edges and their
distinct unresolved targets, respectively.

## Reading the data

- Look up an instance by `build:va`. Its `name`, original `source` and `line` belong
  to that build. An empty source or line zero means unknown. The separate `src`
  field points to the reconstruction.
- Ghidra can miss a callback or merge an entry point with a larger body. If
  both an authored function identification and a reconstruction record exist
  for that address in an analyzed build, the instance still appears with
  size zero and no byte hash. It contributes no extra bytes to code coverage.
- A function's shared key uses the decorated symbol when available. Ghidra
  labels alone never establish identity across builds, even after a successful
  differential test. Those functions keep the instance ID as their key.
- A MAP symbol used at several addresses within one build is ambiguous across
  all builds. Its graph key includes the object file and, when present, the
  library, as in `ui:common.obj::Init`. A missing or conflicting object, or a
  key still repeated within a build, falls back to the instance ID. The
  original symbol remains available for lookup.
- A shared function can have different names in different builds, for example
  when several symbols refer to a single body. Use the instance name for an
  exact lookup. Each `DEFINED_IN` edge carries the instance ID and line, so
  another build of the same source file cannot overwrite the line.
- `CALLS` represents a unique caller, callee and kind. A pair can have both a
  `call` and a `tailcall`. Repeated sites of the same kind collapse into one edge.
  See `analysis/<build>/ghidra/callgraph.tsv` for individual sites.

`ExportAll.java` excludes external functions from the function table but writes
their offsets in the call graph without an address space. The generator reports
unresolved targets below 64 KiB separately. This range lies outside the images
in `target.toml`. An absent caller or a missing target outside this range fails
generation. Do not use an offset alone to name an external function.

## Updating an existing graph

Use a fresh graph when moving from shared Ghidra labels, unqualified ambiguous
MAP symbols or the older `DEFINED_IN` and `CALLS` keys. Replaying the manifest
updates matching keys and leaves obsolete relationships in place. The
generator never contacts or clears a database.

If you have the exact import set used to populate the existing graph, keep a
copy outside `analysis/graph/` before regenerating. Check whether an update
would retain obsolete data with
`python3 tools/graph/validate.py --previous .work/previous-graph`.
The check compares the old and new keys for every relationship, including
call kinds, and the first display name assigned to each function. A status
or line change alone can be updated in place. A retired relationship or a
changed shared display name requires a fresh graph. This check assumes a
complete prior import and no subsequent database changes. It reads local
files only.

## Testing the import offline

The optional pilot requires the `falkordblite` wheel (tested with 0.14.0 on
Python 3.12). Run the following in a virtual environment with it installed.

```sh
python3 -m unittest discover -s tests -p test_graph_import.py
python3 tools/graph/pilot.py
```

The tests simulate key changes, obsolete call kinds and safe updates to
instance properties. The pilot validates the current files, then loads them
twice into a fresh temporary database over a Unix socket with TCP disabled.
After each pass it compares the imported identities, instance properties,
source locations and call triples to the JSONL rows. It checks total node
and relationship counts separately to catch orphans. This exercises the
Cypher statements locally. It cannot check a remote server's import path,
bulk loader or current contents.
