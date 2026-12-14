# Names for tru.exe functions, variables, globals, classes and structure fields

Every tru.exe function, global, class method and structure field the project has found should read as a name,
not as `FUN_0072B5C0`, `DAT_008ABE94` or a bare `+0x1E4`. This file says where the names live, how they are
chosen, what the confidence levels mean, how to add one, and how many there are (2026-12-04, repo `agent/Names13`).

## Where the names live

| File (`tools/ghidra/names/`) | Rows | Content |
|---|---:|---|
| `tru_gog.csv` | 284 | **curated** names, written by hand; always wins over the generated files |
| `tru_gog_cited.csv` | 2 832 | every function our code, tests or docs cite that had no name |
| `tru_gog_rtti.csv` | 3 811 | RTTI classes: constructors, destructors, deleting destructors, every vftable slot |
| `tru_gog_globals.csv` | 346 | cited globals and data labels, plus the globals `docs/re/db/globals.tsv` explains |
| `tru_gog_uncited.csv` | 2 735 | functions nobody cites: SCMD native handlers, functions whose strings or decompile show the role |
| `tru_gog_library.csv` | 2 043 | FMOD Ex, NavPower (bfx), MSVC CRT and libjpeg 6b code |
| `tru_gog_fields.csv` | 4 646 | structure fields `struct,offset,field,type,confidence,evidence` (652 structures) |
| `tru_gog_types.csv` | 6 | globals that hold one of those structures, and one layout inheritance |
| `tru_gog_b20.csv` | 419 | batch 20 (2026-12-08): chart condition / action / property handlers (`PSCCF_*`, `PSCAF_*`, `PSCPF_*`, `SCCond_*`), anim-graph natives, collision pair filters, `ScriptNative_*` thunks and jump tables (`kName`, labels), named from decompile, the exe's own `--- Name %d unhandled condition ---` strings or the registration tables; applied AFTER pass 2 and before the curated file; corrects 7 older names (e.g. 0x6ECAF0 `PlayerSense_SetTypeEnables`, 0x6F1270 `Player_SetProxyShapeFromBlock`) |
| `tru_gog_pass2_1.csv` .. `_5.csv` | 7 226 | pass 2 (one file per address range 0x401020 / 0x4BCE10 / 0x59C400 / 0x65B450 / 0x788170 / end): role names that replace pass-1 placeholders (`FUN_`, `Class::vt0xNN`, `<family>_unk_`); loaded after the pass-1 files |
| `tru_gog_fields_pass2.csv` | 487 | pass 2: names for the `structures.tsv` rows pass 1 left without a field name (struct column keeps the harvest's prose name; joined by `struct_db.py`, not built as Ghidra types) |

Name files are `address,name,confidence,evidence` (evidence is the last column and may contain commas). They
reach the rest of the project this way:

- **Ghidra project** (`openunderworld-work/ghidra/project`): `scripts/ApplyNames.java` takes all the name files
  (generated first, `tru_gog.csv` last), renames the functions, labels the data and writes the evidence as a
  plate comment `OU <name> [<confidence>]: <evidence>`. A name `A::B::m` goes into the namespace `A__B`, the one
  `ExportRtti` gives that class's `vftable` label, so Ghidra shows `A::B::m`. `scripts/ApplyStructs.java` builds
  one structure type per struct in `tru_gog_fields.csv`, types the globals in `tru_gog_types.csv`, and for the
  27 RTTI classes with fields makes the namespace a class and gives its `thiscall` methods (by our own ECX
  check, `functions.tsv` `cc`) a typed `this`, so the decompiler writes `this->currentRegisteredCamera` instead
  of `*(int *)(param_1 + 0x110)`. `tools/ghidra/analyze.sh` runs both.
- **Database** (`docs/re/db/`): `tools/re/function_db.py` puts the effective name into `functions.tsv`
  `applied_name` (and, after the Ghidra run, `ghidra_name`); `tools/re/struct_db.py` adds `field_name` and
  `type` to `structures.tsv` and the global names to `globals.tsv` `name`.
- **Decompile export**: `openunderworld-work/ghidra/exports/decomp_all.c` (previous export kept as
  `decomp_all-2026-11-20.c`).

Only the curated file decides a function's `status` and `confidence` in `functions.tsv`; a generated name does
not make a function "Named-only", and generated library names are not library evidence.

## How a name is chosen

A name has to be true. It comes from evidence, in this order:

1. What our port says the address does: the C++ function or variable that reimplements it, or the role the
   citing comment or doc line states for that exact address.
2. RTTI: the class whose vftable holds the function and the slot number; constructors and destructors from the
   vftable stores (`docs/re/db/classes.tsv`).
3. A string the function uses (assert, debug or format string, resource name), a script native's binding
   (`docs/re/db/script_natives.tsv`), a Function ID match, a libjpeg entry point checked at instruction level.
4. The decompiled body together with its named callees, when the role is plain (getter, wrapper, list helper).

When nothing supports a role the name says only what is known: `Class::vt0x1C` (slot at byte 0x1C),
`Formats_unk_4FA2A0` (area known, role not), `fmod_unk_7C1230`, a `_guess` suffix at low confidence, or no
name at all (the function stays `FUN_...`).

Patterns:

| Kind | Pattern | Example |
|---|---|---|
| Free function | `Area_VerbObject` | `GAMELOOP_UpdateTime`, `Water_GetWaveHeight`, `Enemy_TryStartRagdoll` |
| Virtual method | `Class::Method` | `CameraManager::GetCurrentRegisteredCamera` |
| Slot with no known role | `Class::vt0xNN` | `cdc::UIMenuWdgt::vt0xF4` |
| Constructor / destructor | `Class::Class`, `Class::~Class`, `Class::deleting_dtor` | |
| Code shared by unrelated classes' slots | `VirtualStub_Role` | `VirtualStub_ReturnMinusOne` |
| SCMD native handler thunk | `ScriptNative_<type>_fn<index>` | `ScriptNative_gamebase_fn37` |
| Global variable / constant | `g_Name` / `kName` | `g_TimeScaleGlobalRamp` (0x8ABE94), `kFdctFloat_0_707106781` |
| Library code | the library's own name, else `<family>_unk_<ADDR>` | `jpeg_read_header`, `FMOD_ErrorString`, `fmod_systemi_unk_7BB88D` |
| Structure field | `lowerCamelCase` | `CameraManager +0x1E4 lookIdleClock`, `PlayerData +0x9C8 ropeStickDeadZone` |

A name is unique in the program; when two functions earn the same name the later one gets its address as a
suffix (`Player_HandleMessage_6F1A20`).

### How the generated files were produced

The generated rows were proposed by a language model, one batch of about 14 functions at a time, from an
evidence card per address: the repository lines that cite it (re-harvested from the current tree, with the
enclosing C++ function or doc section), its RTTI slots, strings, Function ID result, named callers and callees,
and the first lines of Ghidra's decompile. The model was told the rules above and had to name the evidence for
every row. The output was then checked mechanically: name syntax, uniqueness against each other and the
curated file, the RTTI owner class forced onto slot names, `high` lowered to `medium` for cited names whose
evidence is not a `src/` or `tests/` line, low-confidence role guesses on vftable slots replaced by `vt0xNN`
(the guess stays in the evidence column), and low-confidence decompile-only guesses dropped. Constructors,
destructors, `vt0xNN` slots, native handlers and library names are rule-based. The rows have **not** each been
reviewed by hand: treat `medium` and `low` as the best reading of the evidence, and correct one by adding a
curated row.

Fields came the same way from every repository line that cites `+0x..` (6 248 lines): the model picked the
structure (a fixed list of canonical names such as `PlayerData`, `PlayerInstance`, `Instance`, `GameTracker`,
`CameraManager`, else an RTTI class or the record name the text uses), the field name, the stated type and a
confidence; offsets of OpenUnderworld's own new structures, strides and vftable slot offsets were skipped.
Several lines naming the same (struct, offset) vote for the field name.

## Confidence

| Level | Functions / data | Fields |
|---|---|---|
| high | a citation states the role and the decompile or strings agree, or a structural fact (RTTI slot, vftable store, native binding, libjpeg entry point, Function ID) | the text marks it observed [O] or cites the tru.exe instruction / function |
| medium | the role is stated by a citation, or shown by strings / decompile alone | stated plainly |
| low | inferred; structural `_unk_` / `_guess` names | marked [I] / [U] or ambiguous |

| File | high | medium | low |
|---|---:|---:|---:|
| `tru_gog_cited.csv` | 838 | 1 617 | 377 |
| `tru_gog_rtti.csv` | 2 815 | 892 | 106 |
| `tru_gog_globals.csv` | 185 | 92 | 69 |
| `tru_gog_uncited.csv` | 98 | 2 513 | 124 |
| `tru_gog_library.csv` | 763 | 1 280 | 0 |
| `tru_gog_fields.csv` | 2 999 | 1 342 | 305 |

## Adding or correcting a name

1. Add a row `0x<address>,<Name>,<high|medium|low>,<evidence with path:line>` to `tools/ghidra/names/tru_gog.csv`
   (a field: a row in `tru_gog_fields.csv`). The curated file overrides the generated ones, so there is no need
   to delete the generated row (do it anyway when the generated name is wrong, so nobody copies it).
2. Apply (one Ghidra JVM machine-wide; back up the project first):
   ```sh
   W=../openunderworld-work; N=tools/ghidra/names
   exec 9>$W/ghidra.lock; flock 9
   systemd-run --user --scope -q -p MemoryMax=8G -- env GHIDRA_HEADLESS_MAXMEM=4G \
     /opt/ghidra/support/analyzeHeadless $W/ghidra/project tru -process tru.exe -noanalysis \
     -scriptPath tools/ghidra/scripts \
     -postScript ApplyNames.java $N/tru_gog_{library,uncited,rtti,globals,cited}.csv $N/tru_gog_pass2_*.csv $N/tru_gog.csv \
     -postScript ApplyStructs.java $N/tru_gog_fields.csv $N/tru_gog_types.csv docs/re/db/functions.tsv \
     -postScript ApplyVariables.java $N/puzzle_variables.csv \
     -postScript ExportGraph.java $W/re-baseline/FunctionDb
   flock -u 9
   ```
   (`tools/ghidra/analyze.sh --exports-only` runs the same post-scripts.)
3. Regenerate the tables: `tools/re/function_db.py --work $W` and `tools/re/struct_db.py --work $W`.

## Reviewed parameters and locals

`tools/ghidra/names/puzzle_variables.csv` pairs each reviewed name with the PC function address, storage,
definition site, prior decompiler name and evidence. Apply it after the structure types. For example,
`Player_PlaceOnGroundNearPoint` receives `endPosition` from `CinematicHandler_PlaceInstancesAtTails`.
The segment endpoints `probeStartZ` and `probeEndZ` bound the ground check before placement.

The script leaves ambiguous storage, changed names and changed definitions untouched. A second pass
on the same analysis should keep each name, including temporaries whose decompiler hash changed.
Review any skipped row against a fresh decompilation. Renaming a parameter can also commit inferred
sibling parameters, so compare the complete signature and calling convention on a project copy first.
The PC GOG project stores the durable names. The Zword disassembly serves as an independent check.

### Puzzle pass on 2026-12-14

The GOG project accepted 76 function names and 3 labels with no duplicate suffixes.
The structure pass applied 796 fields across 19 types and left 49 overlapping fields alone.
Of 107 reviewed parameters and locals, 58 already had the recorded name and 49 changed.
After saving and reopening the project, a second pass kept all 107 and skipped none.
The [study navigation pass](../puzzles/REVERSE_ENGINEERING.md#study-navigation-layers)
then named six functions and applied 58 fields across EnemyAI and EnemyData without
overlap. Ghidra changed 23 variables and kept 108. Reopening the project retained
all 131 reviewed names. In particular `EnemyNav_Init` now distinguishes the two
area handles and the spawn point. At +0x28 the enemy record carries `navLayer`,
while the separate death record carries `regenTime`.
This covers the reviewed rows only. Check the storage and definition site again before
applying a name to a different executable.

For the eye door, follow `boneIndex`, `followPosition` and `followRotation` from
`0x48CDE0` to the segment lookup at `0x5B64F0`. The
[insertion measurements](../puzzles/REVERSE_ENGINEERING.md#comparing-the-eight-action-windows)
show how the selected segment affects the hands and root at the wheel.

## Counts (2026-12-04)

| Category | Named | Left unnamed | Why left |
|---|---:|---:|---|
| (a) functions the repo cites | all 2 947 (2 832 new) | 0 | |
| (b) RTTI vftable slots, constructors, destructors | every slot of the 990 vftables; 899 with a role name, 2 089 `Class::vt0xNN`, 356 constructors, 123 destructors, 313 deleting destructors, 101 shared stubs | 0 | 50 curated slot names keep their older `Class_Method` spelling, so they sit outside the class namespace and get no typed `this` |
| (c) cited globals and data labels | all 376 cited data addresses (342 named data globals overall) | 0 | |
| (d) structure fields | 4 646 (struct, offset) names over 652 structures; `structures.tsv` 5 249 rows, 4 685 with `field_name` | 564 `structures.tsv` rows of the older harvest without a field name (strides, unclear records) | Ghidra types: 652 structures, 4 605 fields placed (100 overlapping offsets skipped), 5 globals typed, 27 classes with a typed `this` (233 functions set `__thiscall`). A non-class `this` (e.g. a `PlayerData *` argument) is not typed: Ghidra would need custom parameter storage, which freezes the guessed signature |
| (e) uncited game functions | 2 735 (98 native handlers, 421 by strings, 2 216 by decompile + callees) | 6 476 | no string, citation, RTTI slot or plain decompile pattern; a guess would be decoration |
| (f) library functions | 2 043 new (FMOD Ex RTTI slots, `FMOD_ErrorString`, FMOD source-file names, 167 libjpeg internals, `<family>_unk_<ADDR>` for 1 434 functions only the address run classifies) | 25 | inside 0x4D8AE0..0x4D9xxx, which `function_db.py` tags `crt` by address-run fill but which is physics-body code; renamed as game code where the decompile showed a role (28), else left |

Functions: 18 768 in the project, 12 267 named, 6 501 still `FUN_...`.

### Pass 2 (2026-12-04)

Five agents, one per address range, read each remaining placeholder's decompile (with the pass-1 names), its named
callers and callees, strings and the same slot's role in sibling classes; a language model proposed a name per
evidence card and a second call checked it against the body; scripts checked syntax, the class prefix on slots and
uniqueness (7 clashes between the range files got an `_<ADDR>` suffix). Unlike pass 1, low-confidence decompile
readings are kept, marked by the `_guess` suffix (1 101 added at integration where a file lacked it), so a reader
sees the best reading and knows it is one; drop `,low,` rows to restore pass 1's rule. Not reviewed row by row.

| | pass 2 rows | high | medium | low (`_guess`) |
|---|---:|---:|---:|---:|
| functions (`tru_gog_pass2_*.csv`) | 7 226 | 869 | 4 009 | 2 348 |
| structure fields (`tru_gog_fields_pass2.csv`) | 487 | 315 | 108 | 64 |

After pass 2: 2 104 functions still `FUN_...`, 348 `Class::vt0xNN`, 928 `<family>_unk_<ADDR>` (615 of them deep
FMOD internals with no strings, RTTI or public-API link); 79 `structures.tsv` rows without a field name (48
GameTracker / MainTracker globals known only by width and readers). What stays is code whose body shows no role:
large NavPower / collision maths with unnamed callees, getters of unknown fields, CRT math paths that cannot be
told apart (sin / cos), UI layout bodies. Ghidra: `ApplyNames` 16 083 functions, 367 labels, 0 errors; `decomp_all.c` re-exported (18 567 / 18 567; `FUN_` references 26 863 → 11 023; the pass-1 export kept as `decomp_all-2026-12-04-pass1.c`).
`function_db.py` no longer seeds the CRT address-run fill from functions Ghidra named after a switch label
(`switchD_` / `caseD_`, 0x4D86A0): 71 physics-body functions lost their wrong `crt` tag.

### Batch 20 (2026-12-08)

Six agents named every bare tru.exe address in `src/game`, tests, tools and docs (comments only; checked by a comment-stripped diff) and wrote the new names into per-slice files; three agents then settled the 195 addresses
that got different names from different slices, by decompile, the exe's debug strings and the registration tables, into `tru_gog_b20.csv` (419 rows). `analyze.sh` and `tools/re/function_db.py` both load it after pass 2.
Lessons: a registered condition's debug string can be shared by two functions (0x763540 reuses the label `PSCCF_JustLanded` of 0x763230: check the string sits in the function's own body); jump and index tables inside
the code section are labels (`kName`), not functions (`ApplyNames` makes those labels); an address inside a function is written `Function+0xOFF`, not named (0x71D4F0 is `Combat_StartHeadShot+0x130`, 0x73FF50 is inside
`Player_AnimTargetWalkOntoSlope`, the slide controller is 0x73FFC0). `functions.tsv` `ghidra_name` stays the baseline snapshot; `applied_name` is the effective name. Ghidra: `ApplyNames` 16 485 functions, 377 labels, 0 errors.
