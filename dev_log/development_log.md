# Feusz development log

What was built, in order, from 2026-12-02 on. Commit IDs are
given so the details can be found with `git show`. From 12-03 to 12-06
many commits appear twice in `git log`, once from the fork and once from
`main`; only one ID is given. Plan references (D1–D20, stages A–G) are
to `project_plan.md`. Sections 1.1 to 1.3 of `future_plan.md` held the
corrections of the review of `a8a5a30`; all are done, and they were removed. Its
sections 1.4 and 1.5 are now 7 and 8 of `knowledge.md`.

## 2026-12-02: plan

- The owner wrote the first request.
- Claude wrote plans v1 and v2, and GPT wrote two plans. Each of GPT's
  claims was checked against Veusz' source before it was used.
- After four rounds of questions, plan v3 settled D1–D19.

## 2026-12-03: scaffold, data and rendering

- Scaffold: document model, GUI shell, compatibility spec, CI (e8fa4e6).
- Loading and saving Veusz documents, checked against Veusz itself
  (c2e3b48).
- Static datasets, 2D datasets, the Data dock, linked files, CSV with
  Veusz' date formats, 2D and nD data (852a2bd–71419eb).
- Documents written as Python programs, run in embedded CPython
  (83efc62).
- Expression datasets, custom definitions, 2D expressions, histograms,
  filters, and Veusz' dataset plugins (802610c–eda98a4).
- Rendering through display lists (a0e42a3). Then Veusz' rich text,
  grids, axes, xy, functions, bars, labels, keys, label axes, date axes,
  vector fields, colour maps, images and colour bars, function axes,
  shapes, fits, box plots, histograms, broken axes, polar and ternary
  graphs (4c081f1–4616e6b).
- Contours are traced by Feusz' own code; the plan was amended so that
  nc_cntr is not used (0cf6bec, d3bd653).
- Rendering is compared with Veusz' self-test output and documents
  (cdeceb9, 609b3fd). Veusz' bundled import plugins and FITS are read
  natively (1cd2c7a, 410436b).

## 2026-12-04: HDF5, 3D, page editing and dialogs

- HDF5 import and `.vszh5` documents (22e7c32, 0107ff2).
- Veusz' 3D engine ported. 3D scenes, points, functions, surfaces and
  volumes drawn (dff7004–91317ab).
- Unpublished documents compared too (c877d47).
- On the page: selecting by clicking, zoom and paging, dragging graphs,
  labels, shapes, keys, lines, axes, page corners and 3D controls
  (3416eac–2ff022a).
- Property editors for colours, integers, datasets, axes, fonts, styles
  with icons, distances in other units, sliders and notes
  (76a2c95–b3f4542).
- Import dialog with every tab, dataset editor, create dialogs, Python
  console, histogram, filter and dataset plugin dialogs
  (f25e741–77b0672).

## 2026-12-05: the rest of Veusz' GUI, and the first improvements

- Reload, widget clipboard and ordering, Custom definitions, Default
  styles, File > New, View and Help items, Print, preferences as checked
  JSON, Open Recent (7a8d341–c8dbb29).
- Graph tools, data picker (also polar and ternary), Capture, Export
  dialog, page menu, Copy as Image, toolbars and icons, update check,
  multiple selection, dropped documents (b3676b4–e81e248).
- Data navigator menu, grouping, filtering and dataset copy/paste.
  Trusting documents and folders from the GUI (5ec199d–343b4c6).
- The Δ field (D13) (edc88d5). It was removed on 12-09.
- Tree drag and drop, page scrolling, axis values in the status bar,
  list editors, colour map and style choosers, Tools menu with Veusz'
  tools plugins (bd998cd–dcb036b).
- History pane, undo limited by memory and count (4ca3f17–975c71a).
- Selecting inside shapes, Alt for widgets below, rubber band; arrow
  keys; snapping with guides; align and distribute; 3D rotate and zoom
  with presets; colour schemes; changeable shortcuts (27414ff–c875267).

## 2026-12-06: Veusz PRs, embedding, the wheel

- Image and SVG file widgets with crop, and Ctrl+drag cropping (a3fd39a,
  0d612c2).
- Veusz PR #840 (label formatting) and PR #842 (EMF export, EMF/DIB/PNG
  on the clipboard) (7834292, 7f6f617).
- Snapping to ticks and a grid; panning 3D with Shift (f934024, de49210).
- The document embedded in exported PNG files; documents from images
  never trusted by folder; pasting a copied page back as widgets
  (8e6e5f0, 2b09237, d8ab942).
- `import feusz` as a package and a wheel, with Qt, HDF5 and the C++
  runtime bundled (2e672e7, edd41a4).

## 2026-12-07: plan items of stage E

- `import feusz` beside PyQt6; `feusz.embed` (also `veusz.embed`);
  Windows wheel in CI (9d97171–4184c6e).
- D20 recorded: Veusz need not open Feusz' documents (d474f70).
- 2D lines coloured by data, fill between, a marker per point, gradient
  fills, exact ticks (d15c601–9a5836d).
- Fitting: LM in C++, iminuit, lmfit-named statistics, bands, fixed
  parameters and bounds (e6338c6–d6e0dd8).
- Implicit functions and relative bar stacking (f5e4543, 98e2c9c).
- OLE: an ActiveQt prototype (b5462e2). Word refused in-place
  activation and showed a blank object. The owner approved replacing it
  with a small native COM server (a76f85d).
- Startup documents are loaded after the event loop starts, which fixed
  a crash when OLE started Feusz (248c8df).

## 2026-12-08: OLE, command line, translations, packages

- OLE plots drawn at their page's size; edits read back through a local
  socket; presentation kept while editing; copying a plot to paste into
  Word as an object; storage versioned (b46afd1–82a8aec).
- Edit > Copy: the copied part as its own document; the OLE plot offered
  before its EMF so that Word embeds it (a2cd42b–f11e4bd). The clipboard
  study is summarised in `knowledge.md` (§4, "Windows Office
  integration").
- `feusz_ole` built by default on Windows (85dd4c5).
- Veusz' command-line options; macOS FileOpen; translations carried over
  and the settings' texts translated; program packages for three
  systems (27ffc31–86c6fd6).

## 2026-12-09: shapes like PowerPoint, the Data mode

- All selected shapes show controls, move, resize and turn together;
  front/back ordering; labels edited in place (1a6a337–296acef).
- Δ field removed (df01828).
- Dataset editor design E1–E12 (cb42bb1, 74a9995).
- Renaming datasets updates what refers to them; clipboard in the
  editor and import dialog; Plot and Data modes; kind icons; spreadsheet
  input, fills and the formula bar; statistics, find and replace, row
  filter; tag sheets and sorting; copying as CSV, Markdown or LaTeX;
  pasting tables as new datasets; fill handle; unlinking to edit;
  "Show data"; usages and "→" from settings; two-level headers
  (ae6b39f–3bea6ef).
- Property editors with Veusz' tabs, labels and setting menu
  (525aee7, ba1535a).

## 2026-12-10 and 12-11: Veusz details

- Bezier lines, plot update policy, matched axes, stone binning, marker
  fills, key entries for contours, NPZ (deflated, datetime64, ZIP64),
  non-linear images, arrow fills, date labels and broken date axes
  (9b0d252–0e221d7).
- Example documents and Veusz' tutorial, offered on the first start
  (c583110, 499a79d, f73f286). This reversed the tutorial part of D8.
- Dataset editor header with names and types (66cfa82).

## 2026-12-12 and 12-13: joining `main`, CI and review

- The fork's history was joined to `feusz/feusz` `main` (a5230ec). From
  here, work goes directly to `main` (D18 changed).
- CI on Linux and macOS; fixes for GCC 15, Clang and macOS fonts;
  package builds (031c1df–b0e9dff). Tag v0.0.1.
- `.fszh5` documents (33df658).
- Two code reviews, of 33df658 (18 findings) and 9eb892f (15 findings).
  All findings were fixed with regression tests (ce0069e, c79725b). They
  covered precision, transactional loading, fit statistics, weighted
  histograms, reversed axes, export diagnostics, strict export, memory
  and lifetime.
- Workers for drawing, fitting and printing; a thread-safe evaluator
  (`EvaluatorScope`); full-disk and out-of-memory tests (bc187a7,
  af90d6e).
- Weekly fuzzing (d06eff6). The Veusz load check skips documents that
  Veusz itself cannot export (55d816c).
- `DocumentSession` owns every view, dock and dialog bound to a document
  (0fa7a47).
- Checked on Windows 11: EMF playback in Word and PowerPoint, OLE round
  trips, cancelling print, export and fits (d4bf89b, a962220, 85c7041).
- The owner accepted the risk of untrusted Python in process (237a804).
- Feusz 0.0.2.

## 2026-12-14: side-by-side check with Veusz

- Feusz and Veusz 4.2.1 compared screen by screen. Panes, editors,
  icons, help texts and sizes fixed (8664b68, bd8238b). The remaining
  differences are listed in `future_plan.md` (§3).

## 2026-12-20: Veusz' open issues

- All open issues of Veusz were triaged against Feusz.
  `veusz_issues_triage.csv` has one row per issue.
- Reproduced bugs fixed: polar radian labels, 3D axis labels, `\phi`,
  CSV blanks, repeated headers and ISO dates, lambdas, `BASENAME()`,
  stacked bars, status bar values, cap styles (90ab399–64085e9).
- Settings that refused input: ISO dates as bounds, ticks and breaks;
  expressions in float and colour settings; datasets of one value in
  functions (2bce046–8c7162c).
- GUI gaps: opening an open file, layout reset, tutorial steps, tree
  check boxes, CSV export, resizable columns, grouped dataset choices,
  several export formats at once, documents changed on disk, folder in
  the title, dark schemes (60eb070–c891657).
- Features asked more than once: every nth tick label, xy clipping,
  thousands separators, extra and suppressed ticks, hiding points
  outside the colour range, key improvements (on top, column and symbol
  gaps, contours, empty plots left out, outside the graph, title font),
  `MoveWidget`, relative `SETTING()` paths, None/null in CSV, full-length
  colour bars (e8fc2fe–dc9fa23).
- Errors carried through data expressions (4d40679). Tags v0.0.3 and
  v0.0.4.
- Leaving a setting's box sets only what was typed; Feusz' settings
  placed among their panel's (a3b769a, a700574).

## 2026-12-21: import dialog

- The import dialog laid out as Veusz', with remembered boxes and help
  (af8f2ed).

## 2026-12-22: dataset folders, bindings, palettes

- The owner's memo about colours, assigning settings in bulk, and
  dataset hierarchy was checked and turned into designs. The owner chose
  the recommended answers. The designs are summarised in
  `knowledge.md`.
- Dataset folders, in stages H1–H5:
  - H1: names as paths (1d42541);
  - H2: folders in the browser, editor and import (9ff2cee);
  - H3: data scopes (d27ed38);
  - H4: `DatasetPicker` as a tree (14f94d5);
  - H5: folder commands, HDF5 export, Clone for folders, CSV split by
    column (800e5f2).
- Veusz #758, datasets assigned to several widgets in turn (04557d4).
- Links follow widgets renamed and moved in the GUI (bc36707).
- Colours, stages 3–6:
  - palettes for automatic colours (6490f51);
  - the palette editor and library (8c69a17);
  - the binding widget, and loops of bindings detected (7fedae3,
    c08263c);
  - Fixed/Series/Points modes (dd29787);
  - palette renames followed (26c8ccb);
  - `auto:<palette>` per part (0bc5b19);
  - error bars coloured by point (b5d383e);
  - palettes in bar fills and lines (2273b75, 400e5ea).
- The owner asked twice for the colour settings to be simplified. Each
  colour choice now has one place, and the Color tab shows only what the
  parts use (e1354e4, f4793ed).

## 2026-12-23: colour model settled, bindings and editor polish

- Color mapping back among the properties, under a collapsed heading
  that is always shown (d1a5593, a0b1a13).
- `auto` is Veusz' automatic colour again (theme colours, numbered over
  the graph's plotters). Series means `auto:<palette>`. Theme colours
  are edited in Custom definitions → Colors again. Apply to other parts
  works on every selected widget (edb875c).
- A binding's values in one field, read as a dataset, a list, a number,
  text or an expression (463072a).
- Categorical palettes (`theme:…`) removed; old values are converted
  when read (252de46).
- Review of the colour changes: the implicit plotter's Color group,
  conversion order, Apply to other parts in Points mode, palette rename
  (c76a90b).
- List editors reordered by dragging; Properties raised automatically
  for widgets with no formatting; New in the Data pane opens the new
  dataset with its name being edited (8571acc).
- Planning documents merged into `dev_log` (this file and its three
  companions).

### Review of 25a513a

- Compared the project goals and migration criteria with selected paths
  through document loading, editing, fitting, export, Python, OLE and
  packaging. The six corrections are recorded below.
- Reproduced two cases through the Python module outside the suite.
  With a constant zero prediction, scaling both the observations
  `[-1e10, 0, 1e10]` and their unit errors by `1e150` changed
  `FitStatistics` R² from 0 to 1 while χ² stayed at `2e20`.
  Loading a text file with `SetDataRange('x', 4294967298, (0, 1))`
  returned just `[0.0, 1.0]`.
- Existing Windows debug build, 60-second test limit. Of 22 registered
  tests, 15 passed, 4 failed (`test_golden`, `test_python`,
  `test_render`, `test_batch`) and `test_gui_smoke` timed out.
  The configured Python executable was unavailable, so `test_pymodule`
  and `test_veusz_issues` were skipped. A direct run of `test_python`
  failed to import `encodings` during initialisation.
- Follow-up validation passed all 22 CTest targets in 301 seconds.
  Used copies of the existing Windows debug binaries with a local
  CPython 3.13.9 runtime and NumPy 2.3.4. The configured 3.13.2
  installation was inaccessible. This was not a clean rebuild.
  Set `FEUSZ_PYTHONHOME` to the local runtime, ran Qt offscreen and
  used the CI timeout of 1200 seconds. Redirecting the test profile
  and AppData to writable build directories resolved the one remaining
  GUI failure (`paletteDialog` could not create its library directory).

### Corrections after the review of 25a513a

- Weighted R² now applies the weight before squaring each deviation.
  The renderer and Python tests cover the large values above.
- Script arguments for compatibility levels, range sizes and optional
  integers, and batch export page numbers, are checked before narrowing
  to `int`. Oversized values now give an error.
- The OLE server waits for `SaveObject` before acknowledging an edit.
  A rejected save can be retried without changing the plot. The native
  test site rejects the first request and accepts the retry.
- GUI and Python exports check the full list of destinations before
  writing, including secondary formats in the GUI. Windows and macOS
  conservatively treat case-only differences as collisions, even on
  volumes configured to distinguish case. Use `%PAGE%` for unique names.
- Python's `png()` raises an error if the buffer cannot be opened or
  encoding fails. A renderer test writes to a failing device and checks
  a successful image by decoding it.
- Tagged releases must match the application and wheel versions. Manual
  builds keep their development filenames. Package smoke tests compare
  `--version` with the configured application version.
- Validation on Windows with Qt 6.9.1 and Python 3.12.14. An incremental
  build left stale OLE objects after a header change. A clean debug
  build passed 22 of 22 CTest targets in 348 seconds. The six version
  doctests passed and the executable reported Feusz 0.0.2. Real Office
  applications and distribution packages remain to be checked.

### Build and test environment (stage 2)

- Configured a clean Windows x64 Release build with MSVC, Ninja,
  Qt 6.9.1, Python 3.12.14, numpy 2.3.5, HDF5, OLE and warnings as
  errors. Used the local nanobind checkout and installed vcpkg libraries.
  Confirmed that Ninja tracked the OLE header in both test objects.
- Configuration now reports the embedded Python home and checks numpy
  for tests and application packages. A virtual environment without
  numpy failed at configure time as expected.
- All 22 CTest targets passed in 47 seconds, including the stage 1
  regressions. Repeated with invalid inherited Python home settings,
  all 22 passed in 45 seconds. Some cases within targets are conditional,
  including the optional iminuit test and Linux-only resource checks.
- Installed the Windows application and bundled Python into a staging
  folder. The package reported Feusz 0.0.2 and passed the SVG stroke,
  PDF, PNG, Python trust and bundled numpy checks. The smoke test now
  clears its earlier outputs so it can be repeated in the same folder.
- Parsed the workflow YAML locally. Hosted jobs, macOS and Linux
  execution and real Office applications still need verification.

### Dataset folders, list editing, palettes and output (stage 3)

- Reference scans and renames follow dotted dataset paths in expressions,
  including error parts and nested folders. Tests cover shadowing, method
  names, quoted strings and a linked calculation after saving and reopening.
- Create (1D and 2D), Filter and the rows of multi-dataset plugin fields
  now use the dataset tree. Range and function modes keep their examples.
- Batch import warns about mixed extensions and rejects duplicate
  destination folders after substitution, before changing the document.
  The GUI test already covered dropping several files. It now checks
  these two cases as well.
- Binding targets and other list rows move within the editor on mouse
  release. The GUI test drives the handle in both directions and checks
  Escape and a release outside the list.
- The palette editor imports sampled RGB and RGBA JSON tables. Tests
  cover malformed samples, alpha and undo. No matplotlib dependency is
  needed to read the file.
- Export checks cancellation between files. It reports committed files
  on partial completion and honours a successful final write. An OLE
  editor that cannot find its host now suggests reopening the document.
- Windows Release validation passed all 22 CTest targets in 45.22 seconds.
  The refreshed installed bundle passed the packaging smoke tests.
  Qt GUI tests ran offscreen. The palette tests used sample tables,
  as matplotlib was unavailable in the build environment.

### Editing, export and axis ranges (stage 4)

- Moved rollback for synchronous operation groups into the document.
  Dataset renames, keyboard moves, alignment, distribution and Python
  tools share the helper. A regression test interrupts an edit after undo
  and checks the page count, saved state and redo branch.
- The dialog, CLI and Python now use one export planner. It resolves page
  order and secondary formats, rejects collisions and checks the PDF rule
  before drawing. The CLI keeps literal paths, including percent tokens.
- Shared the finite and logarithmic range checks between 2D and 3D.
  The 2D scan no longer allocates two temporary double columns, saving
  16 MB of temporary storage per million values. Mixed errors retain
  separate 2D and 3D rules. Tests cover both, including short error columns.
- Windows Release passed all 22 CTest targets in 47.47 seconds and the
  installed package passed its smoke tests. The 100k scatter render took
  19 ms (previous run 20 ms). Single runs do not establish a speedup.
  The storage saving above is calculated from column sizes, not measured
  process memory.

### Project-wide review of a8a5a30

- Conducted a full-project review of objectives, architecture, design
  and implementation across `src/core`, `src/python`, `src/pymodule`,
  `src/render` (including `threed`), `src/app`, `src/ole*`, `cmake`,
  `.github/workflows`, `packaging`, `tools`, `spec`, `README.md`,
  `THIRD_PARTY_LICENSES.md` and `dev_log`. This was a static source and
  configuration audit; tests were not re-run.
- **Overarching design and plan gaps found:**
  - *Security and trust boundary (§5):* untrusted `AddCustom('import',
    'numpy.fft', 'test')` / `numpy.linalg.test` exposes `PytestTester`
    (sandbox escape); `_add_definition` permits leading-underscore
    overwrites (`_B_`, `_C_`, `__builtins__`); multiple `_MAX_ELEMENTS`
    and `_MAX_INT_BITS` bypasses exist; untrusted literal-command
    documents (including PNG-embedded ones) can read local files via
    `AddImportPath`/`ImportFile*`/QDP `@`; clipboard/stylesheet pastes
    run unrestricted `ScriptRunner::Live`; `#feusz:` is uncommented
    before Python execution; and hash-based trust plus save-trust from
    §5.3 are not yet implemented while PNG-embedded docs still offer
    "Add to trusted locations".
  - *Concurrency and object lifetime (§4.2, `knowledge.md` §3.5/§4.1):*
    data races on shared mutable `PluginCall` cache across
    `Document::snapshot()` threads, unsynchronized lazy
    `python::initialize()`, cross-thread `QSvgRenderer` / `threed`
    globals, worker-thread `sys.stdout` callbacks into `ConsoleWindow`,
    nested `QEventLoop` + stack `QProgressDialog` modality/lifetime
    hazard in `runInBackground()`, stack-allocated `MainWindow` in
    `main()`, raw `Widget*` held across modal dialogs, and COM STA
    re-entrancy crashes/UAF in `PlotObject` and `EditChannel`.
  - *Python runtime and wheel decoupling (§4.4, §10):* missing
    ABI/version validation for `FEUSZ_PYTHONHOME`, hardcoded build-host
    `FEUSZ_PYTHON_HOME` baked into bundled builds, no writable user
    site-packages path, wheel builds requiring `Development.Embed` +
    `FEUSZ_BUILD_APP=ON` + network `FetchContent` for `nanobind`, and
    a broken `LOCATION`-based Qt infix check.
  - *Format, compatibility and scientific parity (§6, §7, §9.3):*
    density histogram Poisson error bars divide by bin count `n` instead
    of `total` (`src/core/derived.cpp:200`), broken-axis `bisectLeft - 1`
    returns `NaN` at break starts, `function3d` double-logs X/Y on log
    axes, `Axis3D::transformFromAxis` misplaces `datascale`,
    `stacked-relative` bars zero-fill `NaN`s, `fit.cpp` fails on
    bounded/exact fits and lacks cancellation, WebP/AVIF are omitted
    from `exportFormats()` and `ExportDialog`, `Dialect::Veusz` /
    `feuszOnlyFeatures()` miss `feuszChoices` / `auto:<palette>` /
    `Palette` / link params, partial loads still report `ok = true`,
    and `\marker{...}` / `_repr_png_()` / `Embedded(compatlevel=...)` /
    `Export(svgtextastext=True)` have gaps.
  - *Crash and memory-safety bugs:* uncaught `feusz::Error` crashes in
    `DataEditor::updateUsages()` (on grouped settings such as
    `Color/points`) and `PageView::dateAxesAt()`; heap OOB reads/writes
    in FITS `tableColumns()`, QDP `dg 0`, `readND()` negative shapes,
    `formatEngineering(NaN)`, and `Mesh` grid mismatch; infinite loops
    in `Axis::fixedTicks()` (sub-ULP step), FITS negative `NAXIS1`, and
    `CaptureDialog` on POSIX FIFOs; `.npz`/HDF5 decompression bombs;
    `NaN` UB in 3D `LineSegments` sort; and `key.cpp` divide-by-zero on
    `columns <= 0`.
  - *Build, release, licensing and documentation:* `CMakeLists.txt`,
    `pyproject.toml`, and `vcpkg.json` remain at `0.0.2` despite tags
    `v0.0.3`–`v0.0.4` (and stray tag `push`); `release.yml` executes
    unverified `continuous` AppImage binaries and workflows use unpinned
    action tags; CPython `LICENSE.txt` is omitted on Linux/macOS and
    `LICENSE`/`THIRD_PARTY_LICENSES.md`/`LICENSE-icons` are omitted from
    wheels/packages; `THIRD_PARTY_LICENSES.md` omits `nodes.py`,
    `toolsplugin.py` and `selftests` and several ported files miss Veusz
    copyright headers; `README.md` has a corrupted `\x0c` byte in
    `feusz_ole.exe` and stale status/requirements.
- Recorded the prioritized design and implementation corrections in
  `future_plan.md` (§1), updated stage statuses and §4–§12 notes in
  `project_plan.md`, and documented the newly identified invariants and
  pitfalls in `knowledge.md`.

### Verification of the a8a5a30 review

The review above was static. This pass checked its riskiest claims by
running them and by comparing them with the Veusz 4.2.1 source. No
source code was changed.

- **Method:** small Python programs using `import feusz` from the
  Release build of `a8a5a30` (Windows, Python 3.12), one process per
  case with a limit of 8 s, so that a crash or a hang is seen as such.
  The sandbox was also tested directly through `driver.py`.
- **Tests:** all 22 CTest targets passed in 45 s (Release, 4 at a time).
  None of the defects below is covered by them.
- **Crashes and hangs reproduced:** FITS table wider than its row, FITS
  negative `NAXIS1`, NPY shape overflow, QDP `dg` with a group below 1,
  deep nesting in scripts, labels and grids, `numbins=10**10`, and axis
  ticks with an offset of 1e16.
- **New findings:**
  - `import feusz` crashes if the first drawing is made on a worker
    thread, because the `QGuiApplication` is created there. Drawing once
    on the main thread first avoids it;
  - failed expressions silently make empty datasets, also with
    `Export(strict=True)`;
  - documents made with the Python API are untrusted without a message;
  - Python `Load()` drops the warnings of loading;
  - bytes that are not UTF-8 are replaced silently on loading;
  - page names with `..\` lead exports out of the chosen folder;
  - FITS `BLANK` pixels are plotted as numbers;
  - the `int` type is refused in untrusted `zeros(n, int)`.
- **Not Feusz' porting errors:** the density histogram's errors, the
  broken-axis lookup, 3D functions on log axes, `transformFromAxis`, the
  text sort plugin and the date tick sign are the same in Veusz 4.2.1.
  They are now a separate list that needs the owner's decision.
- **Corrected claims of the review above:**
  - `numpy.fft.test` is not an open escape: it needs `pytest`, which the
    packages do not include;
  - `columns <= 0`, `aspect <= 0`, `surfacesteps < 2` and an infinite
    label scale are refused by the settings;
  - a byte order mark is accepted, and the plugin field defaults are
    Veusz';
  - a small step on a large axis range is protected; only a huge offset
    hangs;
  - the CPython licence is probably copied on Linux and macOS. This was
    read in the script, not seen in a package.
- **Not checked:** OLE re-entrancy, the GUI items (the two uncaught
  errors were only read), wheel and CI items, HDF5 and `.npz` size
  limits, fit and contour accuracy, network paths, macOS and Linux.
- Reordered `future_plan.md` §1 by this evidence, and corrected
  `knowledge.md` and `project_plan.md`.

### Owner's decisions after the verification

- D21: documents may read local files, network paths and devices without
  being trusted. The suggestion to refuse network paths and devices was
  not taken.
- D22: documents made with the Python API are trusted.
- D23: wrong numbers inherited from Veusz are corrected one by one, each
  recorded as a known difference.
- Recorded in `project_plan.md` §2. No source code has been changed yet;
  the work is in `future_plan.md` §1.1, §1.2 and §1.4.

### Crashes in the data readers fixed

- `core/arrayshape.h` (`arraySize()`) multiplies the sizes a file gives
  with checks for negative sizes and overflow. It also limits the other
  sizes of an empty array, because rows without columns are still looped
  over. FITS, NPY/NPZ, HDF5, n-dimensional text and `DatasetND` use it.
- FITS: header sizes are checked before the position in the file is
  computed, and a column is checked against its row before it is read.
  Also found and fixed: `GCOUNT = 0` made the data size 0 while the axes
  were still read.
- QDP: `dg` refuses a group number below 1.
- NPY: a `datetime64` type without a unit is refused explicitly.
- Negative shapes such as `shape -1 -4` are refused in n-dimensional text.
- The files are refused with an error, as other damaged files are.
- Tests: `arraySizes` and `damagedArrayFiles` in `test_datasets`. All 22
  CTest targets pass (Release, Windows). About 22,600 randomly changed
  FITS, NPY, NPZ and QDP files caused no crash or hang. That fuzzing was
  a one-off script, not yet part of the weekly job. HDF5 was not fuzzed,
  and no sanitizer build was run.

### Nesting, histogram bins and far tick offsets

- Limits on nesting: 200 brackets in a script (an error, as in Python),
  200 groups in a label (deeper braces are ignored), 100 widgets when
  adding and moving. A run of signs (`---3`) is read in a loop.
- `CreateHistogram` refuses more than 10 million bins. As for its other
  invalid parameters, the datasets are then empty (`future_plan.md` §1.1
  covers reporting the reason).
- `Axis::fixedTicks()` replaces a large offset by the equal one near 0
  and counts the ticks with an integer. With step 0.5 and offset 1e16 the
  ticks are now the right ones: 0, 0.5, 1.
- Tests: `limitsNesting` (`test_vszio`), and cases added to `histograms`,
  `tickSteps` and `richText`. All 22 CTest targets pass (Release,
  Windows). The Debug build, where stack frames are larger, macOS and
  Linux were not run.

### Drawing on worker threads with import feusz

- A first drawing on a thread other than Python's main one raises
  `RuntimeError` instead of crashing. New: `feusz.init_drawing()`, called
  once on the main thread, after which other threads may draw. The README
  mentions it.
- Checked on Windows with the `windows` and `offscreen` platforms: a
  worker drawing first, main and worker in turn, importing on a worker,
  and 400 documents drawn as SVG and PNG by 8 threads.
- Tests: `TestThreads` in `test_pymodule`, each case in its own process.
  All 22 CTest targets pass (Release). macOS and Linux were not run.

### Reasons for datasets left empty

- A failed expression still leaves an empty dataset, as in Veusz, but the
  reason is reported. Unlinked `SetDataExpression` and the 2D commands
  report it at once (`CommandInterface::takeWarnings()`).
- A linked dataset (also of `CreateHistogram` and `FilterDatasets`) may be
  defined before the data it needs, so it is reported where it is used: by
  `GetData`, and by `renderPage()`, which collects the problems of every
  dataset it evaluates (`EvaluationProblems`) in `RenderResult::warnings`.
- Shown as: `RuntimeWarning` at the calling line in Python (drawing
  warnings too, which named Feusz' own file); `LoadResult::warnings` with
  the line, now also given by Python `Load()` and the batch export; text
  in the console; a message after a tools plugin.
- The GUI refuses instead of making an empty dataset: histograms,
  parametric datasets, and `=EXPR` columns of the data editor.
- An unknown input of a histogram or filter is now a problem too, so an xy
  plot of it fails a strict export.
- Tests: `expressionWarnings` (`test_python`),
  `test_failed_expressions_warn` (`test_pymodule`), and cases added to
  `histograms` and the dialogs' tests. All 22 CTest targets pass (Release,
  Windows). macOS, Linux and a build without Python were not run.

### Trust of documents made with the Python API (D22)

- `feusz.Document()` and `feusz.embed.Embedded` make trusted documents, so
  method calls, comprehensions and custom imports work in expressions.
- `Load(filename, trusted=True)` and `Document(filename, trusted=True)`
  trust a file. By default it is not trusted, also when loaded into a
  trusted document; a failed load changes neither document nor trust. New
  property: `Document.trusted`. Python programs are run as before.
- `LoadOptions::trusted` trusts a document before its commands run. The
  window and the batch export use it for trusted folders and
  `--unsafe-mode`: they trusted the document after loading, too late for
  unlinked expressions, whose datasets stayed empty.
- Tests: `test_trust` (`test_pymodule`) and `trustDocument`
  (`test_gui_smoke`). All 22 CTest targets pass (Release, Windows). macOS
  and Linux were not run.

### Documents that are not UTF-8

- Such a file still opens, with U+FFFD for what cannot be read, but
  `loadDocumentFile()` now warns with the line, and says that saving over
  the file would lose the text. If the file does not load (UTF-16, for
  example), the error says so too.
- Only UTF-8 is read, also if the file declares another encoding. PNG
  exports need no check: their document has a checksum.
- Tests: `invalidUtf8` (`test_vszio`) and `test_load_not_utf8`
  (`test_pymodule`). All 22 CTest targets pass (Release, Windows). macOS
  and Linux were not run.

### Values and imports only Feusz has, saved for Veusz

- `stacked-relative` bars and `outside-*` key positions are saved for
  Veusz as `stacked` and `left`, `right`, `top` or `bottom`, followed by
  the real value in a `#feusz:` comment.
- Linked imports with `blockfolders`, `groupfolders` or `splitcolumn` are
  saved as their values, followed by the import in a comment. Feusz reads
  the link back; Veusz has the data, which do not follow the file. An
  import whose file was missing is only a comment.
- All of these, and `auto:<palette>`, are now named in the message shown
  when saving in a Veusz format.
- Tests: `veuszDialectValues` (`test_vszio`), which also reads the file as
  Veusz does, without the comments. `tools/ci/veusz_load_check.py` has
  these features too, but needs Veusz and was not run. All 22 CTest
  targets pass (Release, Windows).

### Limits of untrusted expressions, and `#feusz:` comments

- The size checks could be passed with a dtype (`array(x, 'O')`,
  `'S100000'`), arguments by name, numpy's integers, indexing with
  arrays, lists of lists, Python's `max`, `sum` and `==` on lists of
  arrays, and the grids of 2D expressions. All are now checked, and a
  call whose size cannot be told is refused (`knowledge.md` §5).
- `numpy.fft` and `numpy.linalg` have lists of allowed names. Definitions
  of an untrusted document cannot use names starting with `_`, which
  could replace the guards.
- `zeros(n, int)` and `array(x, int)` were refused by mistake; they work.
- Newly refused in untrusted documents: `signature=` of ufuncs,
  `isin(kind='table')`, histograms with `bins='stone'` or a named method
  with `range=`, and comparing lists that hold arrays.
- A cancelled evaluation no longer leaves its deadline on the thread.
- `restoreFeuszStatements()` restored any text after `#feusz: `, also
  inside strings, and a Python program then ran it. It now restores only
  one document command with literal arguments, between statements.
- Checked with 68 expressions that must be refused and 177 that must work,
  outside the application; the main ones are in `untrustedLimits`
  (`test_python`). Also `programFeuszComments` (`test_python`) and
  `feuszComments` (`test_vszio`). All 22 CTest targets pass (Release,
  Windows). macOS and Linux were not run.

### Page names in exported file names

- A page named `..\escaped`, exported with `%PAGENAME%`, wrote outside
  the folder chosen (seen on Windows). In the page's name, characters
  Windows does not allow in file names now become `_`, on all systems, so
  that a document gives the same files everywhere. A file or folder name
  made with it cannot be `.` or `..`, end with a dot or space, or be a
  Windows device (`NUL.png` becomes `_NUL.png`). The rest of the template
  is the user's own and is not changed.
- Two pages that then give the same file are refused, as before.
- Widgets can no longer be named `.` or `..`, which paths cannot reach. A
  document that has such a widget no longer loads; its settings would
  have gone to the parent.
- Tests: `test_render`, `test_document` and `test_export_page_names`
  (`test_pymodule`). All 22 CTest targets pass (Release, Windows). macOS
  and Linux were not run.

### Undefined values in FITS files

- `BLANK` in integer images was ignored, so that undefined pixels were
  drawn as numbers (-3276.8, for example). They are now NaN. The number
  is compared as stored, before `BSCALE` and `BZERO`. Astropy 8.0.3, run
  on the same headers, gives the same; as there, a `BLANK` that is not an
  integer, or in a floating-point image, is ignored.
- `TNULLn` in tables was ignored too, and is now NaN. Veusz differs here,
  so this is a known difference (D23, `knowledge.md` §7).
- A document linked to such a file changes when it is loaded again.
- Tests: `fitsUndefined` (`test_datasets`). All 22 CTest targets pass
  (Release, Windows). macOS and Linux were not run.

### Text that is not UTF-8 in HDF5 documents, stylesheets and definitions

- HDF5 documents: the warning (or the error, if the file does not load)
  names the lines of the script, the texts of text datasets, and the
  names of datasets and tags that are not UTF-8.
- A dataset whose name was not UTF-8 was left out without a word, because
  it was looked for by its changed name. It is now read, with U+FFFD in
  its name, and `_` added if that name is taken.
- Stylesheets and custom definitions, also the default ones of the
  preferences: `runCommandFile()` loads them as before, without the
  characters that cannot be read (as Veusz does), and gives a warning,
  which the dialogs show.
- Imported data files are not checked: their encoding is chosen in the
  import, and Veusz too leaves out what does not fit it.
- Tests: `invalidUtf8Document` (`test_hdf5`), `invalidUtf8CommandFile`
  (`test_vszio`) and the stylesheet dialog in `test_gui_smoke`. All 22
  CTest targets pass (Release, Windows). macOS and Linux were not run.

### Small gaps in the Python API

- `feusz.__version__` is CMake's project version. A test compares it with
  `pyproject.toml`, so that the two cannot differ.
- `Document._repr_png_()` (100 dpi) beside `_repr_svg_()`. Jupyter asks
  for both, so a figure is drawn twice and a notebook holds both.
- `GetColormap()` gives a numpy array. Its type is `uint8`, as in Veusz
  (checked with PyQt6), also in the console and in Python programs, where
  it was `intc`. Sums of its values can therefore overflow, as in Veusz.
- A `dpi` that is not a positive number, or is infinite, raises
  `ValueError` in `png()` and `Export()`, for all formats. The batch
  export refuses an infinite one too.
- Tests: `test_pymodule`. All 22 CTest targets pass (Release, Windows).
  macOS, Linux, a built wheel and a real Jupyter were not run.

### `compatlevel` and `svgtextastext` in the Python API

- `Embedded(compatlevel=...)` was refused, though Feusz has Veusz'
  levels: it now runs `SetCompatLevel()`, as Veusz does. -1 is the newest
  (1); one that is too high is an error.
- `Export(svgtextastext=True)` was refused, though Feusz always writes
  the text of SVG files as text. Both values are now accepted and give
  the same file, as in the batch export. Veusz writes outlines by
  default, which look the same without the font; Feusz has no such
  option.
- Tests: `test_compatlevel` and `test_svg_text` (`test_pymodule`). All 22
  CTest targets pass (Release, Windows). macOS and Linux were not run.

### TIFF and WebP export

- Owner's decision: TIFF and WebP in every package, transparent where
  nothing is drawn if the background colour is, as for PNG. Veusz makes
  both opaque: a known difference. As the default background is
  transparent, so are these files by default.
- AVIF is offered only where Qt can write it. Qt has no plugin for it; a
  third-party one (BSD-2-Clause) is 12 MB and published only for Windows.
- WebP follows the quality setting (100: lossless). It does not keep the
  resolution, and images over 16383 pixels on a side are refused with an
  explanation.
- CI and releases install Qt's `qtimageformats` module, and
  `build_qt.py` builds it for the wheel with the libtiff and libwebp in
  Qt's sources. The licence notices are in `THIRD_PARTY_LICENSES.md`.
- Tests: `tiffAndWebpFiles` (`test_render`), `test_export_tiff_webp`
  (`test_pymodule`), and cases in the export dialog's test and
  `smoke_test.py`. They are skipped without the module, but fail if
  `FEUSZ_REQUIRE_IMAGE_FORMATS` is set, as in CI.
- All 22 CTest targets pass (Release, Windows) with the plugins of Qt
  6.9.1; `test_render`, `test_gui_smoke` and `test_pymodule` also without
  them. The module was built from source with `build_qt.py`'s options, but
  without the infix. The changed workflows, packages, a built wheel,
  macOS and Linux were not run. No AVIF file was written.

### Python programs in `Load()`, and fuzzing of the data readers

- Owner's decision (D24): Python `Load()` and `Document(filename)` refuse
  a file that is a Python program unless `trusted=True` is given; the
  error says so. Before, such a file was always run, as in Veusz. Also a
  document that calls `BASENAME()`, for example, is such a program.
- `tools/ci/fuzz_data.py` changes copies of the tests' FITS, HDF5, NPY,
  NPZ, QDP, CSV, text and raw binary files and imports them, after 25
  fixed cases with deep nesting and extreme sizes (3 of them need h5py). A
  crash, a sanitizer's report, 3000 MiB of memory or a run past the time
  limit fails. It runs in CI and in the weekly job; `fuzz_documents.py`
  has the memory limit too.
- It found these, now fixed:
  - HDF5 groups inside themselves or nested 3000 deep used up the stack.
    A group already being read is skipped; more than 100 levels or 200000
    objects are refused. The import dialog's tree has the same limits.
  - A large HDF5 dataset of which nothing is stored ended the program.
    One over 512 MiB is refused if it is more than 1100 times larger than
    what is stored, and running out of memory is an ordinary error.
  - Many blank lines together in n-dimensional text used up the stack, and
    about 60 took practically for ever: `ndShape()` measured the first
    child twice at each level. Arrays now have at most 64 dimensions, as
    in numpy.
- Tests: `test_python_programs` (`test_pymodule`), `hostileFiles`
  (`test_hdf5`), `manyDimensions` (`test_datasets`). All 22 CTest targets
  pass (Release, Windows). After the fixes, 1800 documents with about
  13,000 changed files gave no failure. The sanitized build, the changed
  workflows, macOS and Linux were not run. `.npz` bombs were
  not tried (next section).

### Limits on the size of `.npz` files

- Small files could use up the memory. In the old build, 100 MB of text
  packed very small, and 1000 members sharing the same data, each took
  more than 3000 MiB.
- All sizes are now checked before anything is unpacked. Members may take
  512 MiB together, and the arrays made of them 2 GiB (text is counted
  with its strings), or 200 times the size of the file if that is more.
  Members sharing data are refused, as damaged files are.
- So real arrays that hold nearly one value only are refused if they are
  that large. The error says to save them with `numpy.savez()`, which does
  not compress. HDF5 still allows 1100 times, because large and mostly
  empty datasets are common there.
- Running out of memory in any import plugin is an ordinary error.
- Tests: `compressedNpz` (`test_datasets`), and 3 more fixed cases in
  `fuzz_data.py`. All 22 CTest targets pass (Release, Windows), and 400
  fuzzed documents gave no failure. macOS, Linux and the sanitized build
  were not run.

### Error bars of density histograms

- With `method='density'` and `errors=True`, `CreateHistogram` divided
  the errors by the number of bins instead of the number of values, as
  Veusz does. They are now scaled as the density is: 100 values in 2 bins
  of 0.5 give 1.0 -0.14/+0.16, where it was -7.05/+8.12 (D23,
  `knowledge.md` §7). Values outside the bins do not count, and
  without any value in the bins the errors are NaN, as the density is.
- Existing documents show the new error bars when opened: histograms are
  computed again. No example of Veusz has such errors. The histogram
  widget was right already.
- Not changed: cumulative densities add the bins without their widths, so
  they do not end at 1. This is now listed in §1.4.
- Tests: cases added to `histograms` (`test_datasets`), with bins of
  different widths, an empty bin and cumulative values. All 22 CTest
  targets pass (Release, Windows). macOS and Linux were not run.

### 3D functions and volumes on logarithmic and scaled axes

- Surfaces of `function3d` over a logarithmic axis were drawn at the
  logarithms of their positions, as in Veusz. They are now drawn at the
  positions (D23, `knowledge.md` §7).
- `Axis3D::transformFromAxis` is now the inverse of `transformToAxis`. It
  divided by the axis' Scale before the exponential, which misplaced the
  boxes of `volume3d` on logarithmic axes with a Scale.
- Found on the way: functions over an axis with a Scale took the numbers on
  the axis as those of the data, and the scale was then applied again. They
  now get the data's numbers (`Axis3D::graphToData`, as
  `plotterToDataCoords` of 2D axes), for surfaces, their colours and lines.
- Not changed: `hide` of a 3D axis has no effect, in Veusz either. This is
  now listed in §1.4.
- Tests: `scaled3DAxes` (`test_render`) compares pictures with those of the
  same shape on plain axes. The old code fails it (mean difference 21 to 47
  of 255 for surfaces and volumes, 0.04 to 0.06 for lines with a Scale; the
  limit is 0.01). All 22 CTest targets pass (Release, Windows). macOS and
  Linux were not run.

### Reverse of the text sort plugin

- `Sort Text` ignored its Reverse option, as in Veusz (`dout[::1]`). It now
  reverses the order, with and without a dataset to sort by, as `Sort` does
  for numbers (D23, `knowledge.md` §7). Documents that set the option
  show the other order when opened.
- Corrected in `adapt_veusz_plugins.py` (step 6), which generates
  `datasetplugin.py`. It stops if Veusz' line is not found once. Before the
  change, its output was the same as the committed file.
- Tests: cases added to `datasetPlugins` (`test_python`), seen to fail with
  the old plugin. All 22 CTest targets pass (Release, Windows). macOS and
  Linux were not run.

### Hide of 3D axes

- A hidden 3D axis was drawn all the same, as in Veusz. Its line, ticks,
  labels and grid lines are now left out (D23, `knowledge.md` §7), as
  for 2D axes. Its range still places the plots, and the box of the graph
  is a setting of the graph (Border).
- None of Veusz' examples hides a 3D axis.
- Tests: cases added to `scene3D` (`test_render`), seen to fail before the
  change. All 22 CTest targets pass (Release, Windows). macOS and Linux
  were not run.

### Steps for the derivatives of fits

- Veusz' own fitter (`fitLM`, used without iminuit or with `fitter='lm'`)
  changed each parameter by 1e-5 for the derivatives, as in Veusz. With
  parameters far from 1 the fit was wrong, and still reported as converged:
  a decay with a rate of 5.0e-11 came out as 3.5e-11, with an error of
  nearly 0. The errors of the parameters, and the bands, used a step of at
  least 1e-9, wrong for parameters below about 1e-6 (D23, `future_plan.md`
  §1.4).
- Both now use `derivative()` in `fit.cpp`. The step starts relative to the
  parameter and then follows the change of the function, since a parameter
  of 0, or of 1e-17 by rounding, tells nothing of the scale.
- Differences are central, or to one side where the function is not
  defined on the other. The gradient of chi2 comes from the derivatives, not
  from the change of chi2, in which small changes are lost.
- The transforms of bounded parameters keep the digits of small distances
  from a bound.
- Results may differ from Veusz in the last digits. Fits in documents are
  not run again when opened. Fits with iminuit choose their own steps and
  are not changed, but for the bands and statistics.
- Not changed: near a bound, the derivatives for the errors still step over
  it (§1.2).
- Tests: `fitLMUnits` and `fitErrorsUnits` (`test_render`) fit the same data
  in 25 combinations of units from 1e-30 to 1e30, from three starting
  points. The old code passed only with units of 1. All 22 CTest targets
  pass (Release, Windows). macOS and Linux were not run.

### Remaining details of fits

The items on `fit.cpp` of `future_plan.md` §1.2, each seen to fail in a test
first:

- Errors and bands no longer evaluate the function beyond a parameter's
  bounds; differences are to one side there.
- Exact fits: correlations are found before scaling by the reduced chi2 of
  0, and `aic` and `bic` use lmfit's least chi2 / n of 1e-250 (from memory of
  lmfit, not run).
- Bands of 8 sigma or more had no width, since the probability rounds to 1.
  Student's t is now found from the probability outside. Beyond about 38
  sigma no number is left, and there is still no band.
- `outExpr`: names with `_` are replaced, and names within `backticks`,
  texts and attributes are not.
- `fitRange` works on function and broken axes. `Axis::dataRange()` gives
  the range, also to the band, which took the range of each part of a broken
  axis as its own.
- Points whose error is not finite are left out, as in Veusz. They stopped
  the fit.

Found on the way:

- `fitRange` failed on hidden axes as well.
- With a Scale on the axis, `fitRange` compared the scaled numbers with the
  data, and `outExpr` wrote `-1.5**2` for a value of -1.5, and `2.0*xd+1` for
  data given as `xd+1`; all as in Veusz (D23, §1.4).
- Tests: `fitBandWide` and `fitDetails` (`test_render`). All 22 CTest targets
  pass (Release, Windows). macOS and Linux were not run.

### Missing values in relative bar stacks

- In `stacked-relative` bars (Feusz' own mode), a value that is missing (NaN,
  or beyond the end of a shorter dataset) became 0, and was drawn as an
  outline without height and an error bar. An infinite value became an
  enormous bar. Nothing is drawn there now, as the mode was meant to do.
  The other bars had the right places before, but for those on top of an
  infinite value.
- The automatic range of the axis ended with the shortest dataset. It now
  covers all the bars, and leaves out infinite values.
- Not changed: the modes of Veusz draw missing values as 0. Their range
  ends with the shortest dataset, as in Veusz (now in `knowledge.md` §7).
- Tests: `barsStackedRelativeMissing` (`test_render`), seen to fail before.
  All 22 CTest targets pass (Release, Windows). macOS and Linux were not
  run.

### Contour fills and lines

- The outlines of the fills (`ContourTracer::band`) now follow the same
  rules as the lines. In a saddle the mean value says which corners are
  joined; the fills always joined them. A value equal to a level belongs to
  the fill below it, as in Veusz (`_nc_cntr.c`); it belonged to the one
  above, so a flat area at the highest level was left empty.
- One difference from Veusz is kept: the lowest fill includes its level.
  Veusz leaves a flat area at the lowest value empty (now in
  `knowledge.md` §7).
- Levels given from high to low are filled between, too.
- Levels that are not finite, such as those of a log scale with negative
  limits, are left out. If none is left there is a warning.
- Tests: `contourFillsMeetLines` checks 300 random grids: each line is the
  border of the fills on both sides, and the fills cover the grid once. The
  old code missed 5018 pieces of lines. `contourLevelsInvalid` checks the
  levels.

### Lines with small steps, implicit curves and palettes

- `clipPolyline` compared each step with the last point it had kept.
  Points closer than 0.01pt are left out, so after such a step the next one
  did not seem to follow, and the line was cut. A function with 30000 steps
  over 10cm lost a sixth of its length, and one with 100000 was not drawn at
  all; dashes started again at each cut. The code is Veusz' (`polylineclip.cpp`),
  so this is a known difference (`knowledge.md` §7). It now remembers
  where the line ends. Test: `clippingSmallSteps`.
- Implicit curves: the pieces of the cells are joined by an index of their
  ends (84ms for a curve that took 1.3s, and the time no longer grows with the
  square of the pieces). The end of a piece is compared with a tolerance, not by
  rounding, which could tell equal ends apart. The curve is traced within its
  axes, which may cover a part of the graph. `quadtree` also follows the curve
  into cells whose corners do not show it, uses a smaller depth if it
  would need more than 20 million points, and stops when the drawing is
  cancelled. Test: `implicitLarge`.
- Palettes: "Turn round" also turns the range used; ParaView palettes whose
  points go from high to low are read (all colours fell on 0); a colour made
  fixed in polar and ternary graphs is the one drawn (the type of these graphs
  was compared with a name that no graph has). Tests: `paletteDefs`,
  `autoPaletteNonOrth`. Negative and NaN fractions were found to be handled
  already.

### Colour scales from high to low, and of one value

- `applyScaling`: `squared` from a high to a low value gave the first colour
  everywhere, and `log` with equal limits, as for a constant image, gave no
  colour. Both are inherited from Veusz (`knowledge.md` §7). Test:
  `colorScaling`.

### A copied plot kept when Feusz exits

- Qt asks Windows once, as it is torn down, to keep what was copied. While
  another program has the clipboard open this fails, and the plot (its OLE
  object and its EMF) was lost. Programs that watch the clipboard open it at each
  change; with Veusz open on the desktop it failed every time.
- `keepClipboardOnExit()` asks before the teardown, and again for up to 2
  seconds, answering the other program meanwhile.
- Tests: `copiedThenExit` passes with Veusz open;
  `copiedThenExitWhileOpen` keeps the clipboard open for 0.6 seconds.

### Automatic ranges and labels of axes

- On a log axis, one value of 0 or below in a `fit`, `bar`, `boxplot`,
  `image`, `contour` or `vectorfield` made the range start at 1e-99. These
  now leave out what the axis cannot show, as `xy`, `function` and `histo`
  do. Stacked bars start at the least end above 0; images take the centres
  of their pixels too, as an edge between 1 and 10 may be below 0. A missing
  value no longer takes away the range of a fit's data. Test: `logAxisRanges`.
- An axis to which several axes are linked took its range from the plots on the
  last of them only. Test: `severalLinkedAxes`.
- Axes in the mode `labels` drew no labels if they go from high to low.
  Test: `labelsReversedAxis`.
- All come from Veusz (`knowledge.md` §7).

### Small drawing errors

- `clipLine` and `clipPolyline`: a point that is not finite is a gap; it was
  taken as inside the box and reached the output.
- `round2delt`: 0 gave -0; numbers next to the greatest a `double` holds are
  kept as they are (they became infinite, and the cast of the logarithm is
  undefined).
- A gradient that starts from a transparent colour is drawn; the whole fill was
  left out as invisible.
- A click on a place where a shape is cut off by its graph no longer selects the
  shape.
- Tests: `clippingNotFinite`, `roundingLimits`, `transparentGradient`,
  `clickOutsideClip`.

### Markers in texts, colour bars of polar and ternary graphs

- `\marker{name}` in a text left a space; it now draws the marker's outline
  in the colour of the text, as Veusz (`PartMarker`). Test: `textMarkers`.
- A colour bar of a `nonorthpoint` was not drawn ("colorbar (of
  nonorthpoint)"). Test: `colorbarNonOrth`.
- `vertManual` of a colour bar is measured from the top, unlike that of a key.
  Veusz does the same, and a change would move the colour bars of its documents,
  so it stays.

### Python runtime: texts, sets and comparisons

- Names of datasets within strings are text: with a dataset `x`,
  `len('a x b')` failed, as `x` was replaced within the string (as Veusz
  does); backticks there also.
- An untrusted document's expression may have 10000 characters as it is
  written. The length was checked with the datasets put in, so shorter ones were
  refused, and a long one was parsed before it was refused.
- `LANG({'en': 'one', ...})` works in untrusted documents. A dict is allowed only
  as the argument of `LANG`, with texts only: in others the limits of sizes would
  not see what it holds.
- `import feusz`: colours work in plugins before the first drawing and in
  programs that have their own Qt application; a drawing after Python has
  begun to exit is refused with an error instead of making another Qt
  application.
- A node (`Root.page1`) can be compared with anything (`== None` raised
  `AttributeError`). A value that cannot be in a set is an error, not a null
  pointer. The parts of 2D datasets start with `x` or `y`; others were taken
  as `y`.
- Tests: `untrustedLang`, `substitutionTexts`, `test_nodes_compared`,
  `test_colors_with_another_application`, `test_no_drawing_after_exit`. The
  null pointer was found by reading; no document is known that reached it.

### Crash in the data editor, dragged sliders, export file names

- Selecting a dataset in the data editor ended Feusz if a setting in a group
  used it, such as the colours of points (`Color/points`). The list of uses
  looked for a widget at the path of the group, and `resolveWidget()` throws
  where null was expected. `Document::findWidget()` gives null; it is used
  there, for the values of date axes under the mouse, in the Select menu and in
  "Sort in tree order", which had the same fault. Test: `usagesInGroups`.
- A slider in the properties (3D rotations) could not be dragged by more than
  one step: each step set the value, and the change made the editors, and so
  the slider, again. The value is now set when the slider is let go; the text
  beside it follows. Test: `sliderAndNotes`.
- Export: `photo.jpeg` chosen as a JPEG became `photo.jpeg.jpg` (`.tif`
  also), and choosing a format for `t_0.5` made `t_0.svg` of it. Test:
  `exportFileNames`.

### Dialogs keep what is chosen in them

These dialogs stay open while the document is worked on.

- Import: any change of the document read the file again, and what was checked,
  named and sliced in an HDF5 or FITS file was lost, also after each import.
  The file is now read again only when something in the dialog changes. Test:
  `importHdf5`.
- Export: a typed list of pages was replaced by "1-n" at each change of the
  document. The options of bitmaps (DPI, quality, Embed) are shown also when
  such a format is only one of "Also". Test: `exportDialog`.
- Histogram: editing one again kept the manual bins of the one edited before,
  and used them. Test: `histogramDialog`.
- The size of an OLE plot is worked out with 64 bits: a frame wider than 32 bits
  hold gave a size of 1. Test: `extentLimits`.

### Values in the gap of a vertical broken axis

- A value between two breaks is placed at the middle of the gap. On a vertical
  axis the place was measured from the top, so with breaks at 2 and 8 and the
  gap at 0.2 of the height, a label at 5 was above one at 9. The fault is
  Veusz' (`knowledge.md` §7). Test: `brokenAxisGap`.
- Date axes: the case for the sign of `deltamin` is in the test `dateTicks`: data
  from 1 January 01:00 make the axis start on 31 December. It adds an empty
  interval, not a wrong number, so it waits for the owner's decision.

### Cumulative densities, and the range of stacked bars (2026-12-24)

Decided by the owner; both differ from Veusz (`knowledge.md` §7).

- Cumulative density histograms are integrals of the density: the counts so
  far divided by all counts, so they end at 1. Veusz adds the densities
  without the widths of the bins. The error bars are scaled in the same way.
  Test: `histograms`.
- The automatic range of `stacked` and `stacked-area` bars covers all the
  bars, as that of `stacked-relative` does, not only those up to the end of
  the shortest dataset. Infinite values are left out of it. Test:
  `barsStackedRange`.
- Automatic date axes stay as in Veusz: they may start one interval before
  the tick below the data. Nothing is misplaced, and a change would shift the
  axes of Veusz documents.

### Faults of the interface (2026-12-24)

- **Crash:** choosing another widget (also by a change of the document) while
  the handle of an axis was dragged read the axis no longer selected. A drag
  now ends when the selection changes or the page is drawn again
  (`PageView::cancelDrag()`). Test: `selectionChangedInDrag`.
- Capture: a named pipe is read in a thread (`PipeSource`); it held the window
  up until something was sent. Large files are read in parts. The update
  interval takes the decimal comma its box asks for, long times do not
  overflow, and Esc takes the datasets back as Cancel does. Tests:
  `capturePipe`, `captureDialogDetails`.
- Recent files of the custom definitions and style sheet dialogs are not looked
  for when the dialog opens, and the document's file not at each change: both
  are slow on network drives. While the file is gone its folder is watched, so
  that it is offered again when it is back. Tests: `customDialog`,
  `changedOnDisk`.
- Lists of datasets and texts: Enter made two undo steps, and + and - lost what
  was being typed. Test: `listEditorSteps`.
- The → beside a dataset setting follows the widget's data scope. Zoom is off
  in the Data mode, where Ctrl++ and Ctrl+- were ambiguous with the table's
  keys and did nothing. Test: `listEditorSteps`.
- Creating a parametric dataset again writes the numbers in the user's language,
  as they are read. Test: `captureDialogDetails`.
- Palettes: renaming one renames it in the lists of lines and fills too, and
  the buttons are off when there is none. Test: `paletteRenameSets`.
- Data pane: Edit data shows all datasets selected; rows are dragged only in
  the Folder grouping; Delete is off in lists to choose in; the CSV name
  offered has no folder. Test: `dataBrowserDetails`.
- Custom definitions: modules with digits in their names, and an empty list of
  symbols, which imports the module. Test: `customModules`.
- Export: "the current page" is the one shown now, not when the dialog opened.
  Test: `exportPageShown`.
- The tutorial stops the flashing when it is closed, and does not name EPS.
  Test: `tutorialClosed`.
- Without a test: a plot opened from another program (`--ole-edit`) is not
  covered by the tutorial's offer nor starts the update check; output sent to
  a file is not taken by the console on Windows; Replace is Cmd+Alt+F on
  macOS, where Cmd+H hides the application.

### Faults in drawing (2026-12-24)

- **Crash:** the automatic binnings `fd` and `auto` of a histogram ask for a
  width from the middle of the data, so one value far off asked for billions
  of bins and the memory ran out. More than 100000 bins (the limit of the fixed
  number) are now reported and not drawn. Test: `histoTooManyBins`.
- Running out of memory while a page is drawn is an error of the page
  (`renderPage()`), not the end of the program.
- 3D functions: surfaces have at most 2048 × 2048 steps; the setting allows a
  million, for which there is no memory. Test: `surfaceTooManySteps`.
- Colour bars of points show the colour map that is drawn: of the markers'
  fill, or else of their border, the line or the error bars. Only the first was
  looked at. Test: `colorbarLineMaps`.
- A ternary graph of size 0 drew its axes at infinite places. Test:
  `ternaryNoSize`.
- `%VE` of an infinite number gave `infY`, and of NaN read outside a table.
  Test: `engineeringNotFinite`.
- By reading, without a test: 3D line segments with a place that is not finite
  are left out; long 3D lines are cut into at most 10001 pieces; assigning a
  `PropSmartPtr` counts its references; unused, wrong `transpose()` removed;
  rows of fields in dataset plugins.

### OLE, packaging, CI and README (2026-12-24)

- A stored OLE plot without its document opened as a new, empty plot, and the
  next save would have kept that. It is refused as damaged now. Test:
  `malformedStorage`.
- `feusz_ole` ended at once when a container let its lock go, even when it
  asked for a plot right after. It waits a moment, as after the last plot
  (`releaseServer()`). Test: `unlockedServer`.
- The path of the registered server is read as Windows reads it: without
  quotes it may have spaces, and was then reported as gone. Test:
  `serverProblem`.
- Packages: installing fails when a DLL that is needed is not found; the
  Python DLLs are looked for in each of Python's library directories;
  `smoke_test.py` starts `feusz_ole.exe` on Windows (nothing is registered),
  and was seen to fail when a DLL is missing. Linux packages describe the file
  types (`packaging/linux/io.github.feusz.Feusz.xml`).
- CI compiles every Python file, checks `spec/feusz-extensions.json`, and
  fails when `spectexts.cpp` is out of date. `veusz_load_check.py` removes its
  temporary directory.
- README: the status, Qt's modules, the layout, a damaged character in the
  name of `feusz_ole.exe`, and references to an older plan.
- Checked on Windows: a package installed from the Release build passes the
  smoke test but for TIFF and WebP (that Qt has no Image Formats module). Not
  run: the workflows, and the Linux package.

### Faults in the core (2026-12-24)

The core items of `future_plan.md` §1.3. Each test was seen to fail on the
old code, at its first wrong value, unless said otherwise.

- **Read outside an array:** a slice with a huge step (`1::9223372036854775807`)
  overflowed and gave values from beyond the data. Steps are limited to the
  length. Test: `slicesAndLiterals`, which also covers attributes of FITS and
  HDF5 files that are not Python: they are texts, not a failed import.
- **Wrong references:** a folder moved to another depth changed what `../x`
  names in the widgets that use the folder. Such names are rewritten
  (`applyScopeRenames()`). Test: `referencesOutOfMovedFolder`.
- The datasets a dataset plugin reads count as used; none was found, so
  they were listed as unused. Test: `pluginReferences`.
- Loading over a document (as OLE plots do) kept its size, colour theme and
  style sheet; now they are those of a new document. A file that fails to load
  no longer gives the document its name. Test: `loadOverAnother`. The render
  test `palettes` relied on the old behaviour and now sets its theme itself.
- `ImportFileND()` uses `shape` and `encoding`, which its links save; the data
  had another shape after opening. Test: `importNDCommand`.
- Links save what is false or 0 where the default is not (`mult=0.0`). Test:
  `falsePluginFields`.
- Undo, redo and clearing the history are refused while a step is being made;
  a compatibility level set by a file of commands is undone with it; a setting
  of older files and its conversion are one step. Tests: `historyInBatch`,
  `compatLevelInBatch`, `oldSettingOneStep`.
- A widget can be moved under a name its old siblings use; links from deep in
  the document to a setting near its root are kept. Tests: `moveUnderNewName`,
  `linkToRootSetting`.
- Bindings: switches take numbers; quoted texts may have quotes in them
  (`'it\'s'`); a setting is not shown as bound by a binding that sets
  nothing. Test: `bindingDetails`.
- `rotate` of vector fields can be typed. Test: `choiceNumbersFromText`.
- Dates 213503982 days away became a day in 2008. Test: `datesFarAway`.
- Said instead of ignored, or instead of a crash: a dataset range of `None`,
  bins with a NaN edge, a grid with coordinates of another length, sorting by a
  column that is not there, error bars without data, NaN positions in Gnuplot
  files, a negative offset in binary files, an evaluation that throws. Tests:
  `invalidDefinitions`, `expressionWithoutData`, `importPluginProblems`,
  `evaluationThrows`.
- HDF5 export names the dataset that is also a folder, and the one with a NUL
  character. Test: `namesNotExported`.
- Names of pasted columns are made valid; numbers beyond an integer are refused
  in the preferences; extensions of a class's groups may come first and hold
  groups; an HDU may be given as either integer type. Tests: `pastedNames`,
  `largeNumbers`, `extensionGroupsOfClass`, `fitsHduByNumber`.
- FITS tables are read once, not once for each column: 300 columns of 5000 rows
  take 0.2 s instead of 4.8 s (loaded and exported, Release build).
- By reading, without a test: HDF5 frees its texts when reading fails;
  the clipboard text for imports belongs to its thread; the preferences keep no
  growing list of dialog names.

## 2026-12-24: 3D ordering, dark schemes and a Linux build with sanitizers

The last items of `future_plan.md` §1.3. Each test named here was seen to
fail on the old code, except `extreme3D`, which found no fault.

- **Cancelling:** `BSPBuilder` stops when the rendering is cancelled, and the
  scene is then not drawn. Test: `bspCancelled`.
- **Planes of triangles seen edge-on:** the largest of them is used, not the
  first. 41 walls became 121 pieces and now stay 41. In ten volume plots the
  number of shapes changed by less than 1%, so typical documents gain
  little; their pictures differ only in lines one pixel wide along edges.
  A triangle with no area, or with infinite points, is no longer taken for the
  plane: it put all others in one node, sorted by depth alone. Test:
  `bspEdgeOn`.
- **Dark schemes:** the console's errors and commands, its heading, and the
  errors in the data editor, the property editor and the shortcuts are lighter
  when the scheme is dark. In "Breeze dark" the bright and selected texts, the
  links and the disabled texts have other colours than in Veusz. Text has a
  contrast of at least 4.5 (WCAG 2), disabled text at least 3. Selected text
  in "Breeze light" is as in Veusz (2.5). Test: `darkSchemeContrast`.
- **NaN, infinite and huge values** in point3d (4000 points with a line) and
  volume3d: nothing found by ASan and UBSan. Test: `extreme3D`.
- **Linux build:** `propertyeditor.h` used `QToolButton` without declaring it,
  which GCC refuses (since 2026-12-22).
- GCC's `-fsanitize=undefined` does not look for numbers too large for an
  int. The CI and fuzz jobs now ask for it too (`float-cast-overflow`).

Sanitizer run: Ubuntu 24.04 (WSL), GCC 13, Qt 6.9.1, Python 3.12, without
HDF5. No report. All tests passed but four that need HDF5
(`veuszDialectValues`, `replaceDocumentWithToolsOpen`, `dockSizesKept`,
`noWidgetOutlivesItsDocument`). When these fail in a full run of the GUI test
they make 17 later ones fail too, which pass without them. The changed
workflows have not run on GitHub.

## 2026-12-24: Releases, supply chain and licences

`future_plan.md` §1.2, group 5. The changed workflows have not run on GitHub.

- The version is 0.0.5 in `CMakeLists.txt`, `pyproject.toml` and `vcpkg.json`
  (it was 0.0.2, with tags up to v0.0.4). `check_version.py` compares the
  three on every CI run, and the tag as well for a release.
- GitHub Actions are pinned to commits. The tools that make the AppImage are
  fixed versions, checked by SHA-256; they were tried together on Ubuntu
  (WSL). Inputs of the fuzz workflow reach the shell as variables.
- `LICENSES/` holds the licences of the libraries Feusz includes. They are in
  the packages and the wheel, and in Help > About > "Third-party licenses".
  `THIRD_PARTY_LICENSES.md` names the files taken from Veusz that it missed;
  ported 3D files and the tutorial have Veusz' copyright notice again.
- `bundle_python.py` copies packages from where they are installed (some
  systems keep compiled ones apart). `smoke_test.py` looks for Python's
  licence.
- Not done: signing from the inside out instead of `codesign --deep` (it needs
  a Mac; now in §5, Signing).

## 2026-12-24: Trust and pasted contents

`future_plan.md` §1.2, group 1.

- Pasted widgets may only add widgets and set settings; pasted datasets may
  only define data. Before, a text on the clipboard could run any command.
  Style sheets and custom definitions are files the user chooses, and no
  command there writes a file or runs Python, so they are not limited.
  Tests: `widgetClipboard`, `copyPasteDatasets`.
- `Concatenate` and `Interleave` in untrusted documents check the size of
  their result: a chain doubling it each time could ask for terabytes. The
  other built-in plugins make nothing larger than their data. Test:
  `untrustedLimits`.
- Trust by contents (SHA-256, at most 500): a document you trusted, or one you
  saved while it was trusted, opens as trusted wherever it is. **Saving an
  untrusted document does not make it trusted.** The plan said it would; but
  one saves without having looked at the expressions. Test:
  `trustedContents`.
- Trusted folders are compared with links resolved, and without regard to case
  on Windows and macOS. The preferences ask before an unsuitable folder
  (such as Downloads) is added. "Add to trusted locations" is off for
  documents in PNG files. Test: `trustDocument`.

## 2026-12-24: Threads, windows and OLE calls

`future_plan.md` §1.2, group 2.

- Results of dataset plugins belong to a document, not to the plugin shared
  with its snapshots. This also corrects a fault: after a document was
  trusted, the old results stayed. Test: `pluginValuesOfDocuments`.
- Two threads that needed Python at once: the second was told there is none.
- Cancelling while constants were computed left them undefined afterwards.
  Test: `cancellation`.
- The console takes over `sys.stdout` for its own command only. A program that
  kept it wrote to a console that was gone. Test: `consoleWindow`.
- Closing a window while work ran in the background ended Feusz with a crash.
  The window now waits, and the dialog stays after Cancel until the work has
  stopped. Test: `backgroundWorkKeepsWindow`.
- The first window is deleted when it is closed, as the others are. Cached icons
  and pictures go before the application does.
- **OLE:** a container that closed the plot while it was asked to save it
  crashed the server. "Close without saving" still saved an edit that had
  arrived. The largest message now fits a document of 64 MiB as it is sent.
  Programs that have not shown the key may send 4 KiB, and eight may wait.
  Tests: `closedDuringSave`, `closedWithoutSaving`, `strangersRefused`.
- Left as it is: the key on the command line, and no check of the program's
  process number. The pipe is open to this user only, and a program of the
  same user could read the key anywhere else as well.
- Looked at without finding a fault: pointers kept over dialogs in
  `palettedialog.cpp` and `exportdialog.cpp`.

## 2026-12-24: The Python package and Veusz' interface

`future_plan.md` §1.2, group 4. Tests in `test_pymodule.py`; each failed before.

- **`Export()` without `backcolor` gave a yellow page** in PNG files (and the
  other picture formats): Veusz' `#ffffff00`, transparent white, was read as
  Qt's opaque yellow. Colours are now read as Veusz writes them, with the
  names the document defines. `test_355_406_516_clip` relied on the yellow and
  now asks for white.
- `Export()` takes any positive `pdfdpi` and `svgdpi`, and refuses a `quality`
  that is not 0 to 100. EPS and PostScript files are refused with what to use
  instead.
- `ReloadData()` did nothing and said nothing. It now reads the files again
  and returns what was read and the errors.
- New: `Save(mode=)`, `SetDataND`, `SetDataDateTime`, `GetDataType`, `List`, and
  `GetData` of 2D and n-dimensional data. `GetData` gives `datetime` objects
  for dates, as Veusz (it gave seconds).
- `Embedded`: `Wipe`, `IsClosed` and `ForceUpdate`; `GetClick` and `Print` say why
  they cannot work.
- Checked and dropped: a reference that is a list is never written to a file
  (only style sheets are saved with all settings, and they have none). A
  document with statements Feusz cannot apply still opens; they are named in
  a warning and saved again.

## 2026-12-24: Python at start, and building the package alone

`future_plan.md` §1.2, group 3.

- A `FEUSZ_PYTHONHOME` that is no Python for this Feusz (another version or
  processor, or none) is refused with the reason. Tests: `homeProblems`.
- Feusz with its own Python (`FEUSZ_BUNDLE_PYTHON`) no longer holds the name of
  the build machine's Python folder. Without its own it says so, and does not
  start another. Tests of such a build use `FEUSZ_PYTHONHOME`.
- Linux and macOS: Feusz started where a Python virtual environment is active
  took that environment's packages instead of its own numpy, so expressions
  failed. Python looks for `python3` on the path; it is now told Feusz'
  program. Test: `insideVirtualEnvironment`.
- Packages of the user's own go into a folder for each version of Python
  (`python::userPackagesDir()`, shown by Help > Python Diagnostics). It is
  searched last, so they never replace Feusz' numpy. Test:
  `usersPackagesFound`.
- `src/render` and `src/pymodule` build without the application. Wheels are
  built so: 105 files, without Qt Widgets, and without libpython, which wheel
  build images do not have.
- An installed nanobind (3.1 or later) is used; otherwise 3.1.0 is fetched by
  its commit. The check for a Qt with a library infix also works for macOS
  frameworks, and a Qt it cannot tell counts as one without.
- `os.add_dll_directory()` was in use already.
- GCC refused `customdialog.cpp` and `propertyeditor.cpp` with warnings as
  errors, as CI builds.
- Not done: wheels for Linux and macOS (now in §5, Publishing).

All tests pass on Windows. On Ubuntu 24.04 (WSL; GCC 13, warnings as errors,
without HDF5) all pass but the four that need HDF5; the package built alone
passes its tests there too. An incremental build there, with files unpacked
over older ones, kept an object file made with an old header and crashed:
unpack with new times (`tar -m`) or build afresh.

## 2026-12-24: The CI build with Qt 6.13 and GCC 15

The first CI run of `3fa0dba` failed to compile on Linux, on Windows and in the
sanitizer job; the log had none for macOS. Builds here use Qt 6.9.1 and showed
none of this.

- `test_render.cpp` used `QElapsedTimer` without including it; newer Qt headers
  no longer bring it along.
- GCC 15 warns wrongly (`-Wfree-nonheap-object`) of a vector that is copied and
  then erased from, in `boxPlotRange()`. The values are now copied one by one.
- Two tests made a `QDragEnterEvent` from a `QPoint`, which Qt 6.12 deprecates.
  With warnings as errors this would have failed next.

Checked in a container like CI's (Ubuntu 26.04, GCC 15.2, Qt 6.13.0, Python
3.14, HDF5, warnings as errors): the old `boxplot.cpp` gives CI's error, and the
corrected sources build and pass all tests (without the speed tests). Such a
container needs `LC_ALL=C.UTF-8`, or `test_batch` fails on Qt's message about
the locale.

## 2026-12-25: Variables, functions and analysis: what depends on what (step 1)

The first step of stage H (`project_plan.md` §7.6).

- While the value of a derived dataset is computed, what it asks the document
  for is noted: datasets, the list of names, a list of definitions, or
  everything. A change forgets only the values that used what changed, and
  those that used them. Before, any change of a dataset or definition forgot
  every value. Snapshots drawn on worker threads carry the notes with them.
- Trust, the file name and the compatibility level still forget everything.
- A value computed in a circle does not know all it used, so what is forgotten
  counts as changed too, until nothing more is.
- `MainWindow::setMode()` chooses among several modes; `setDataMode()` stays.

## 2026-12-25: Variables (step 2)

- `core/parts`: the parts of a document beside its datasets. They share one
  table of names with the datasets: a name is one part. A new variable takes
  the place of an old definition of its name, in the same undo step.
- Expressions name variables as they name datasets (`a`, `fit1.a`,
  `` `fit1/a` ``, `a_serr`), by the same substitution in `driver.py`. So the
  errors carried through expressions (#593) hold for variables as well.
  Functions, labels, 2D functions and binding values can use variables, but no
  datasets, as before. The variables a function runs over keep their meaning.
- Precedence: a dataset, a part, then old definitions and numpy. A variable at
  the top level can be used in every data scope.
- A variable that fails says why, and what uses it fails with the reason. In a
  circle through variables or datasets it says that it depends on itself.
- Shown by default to the digits its error allows (two digits up to 3.5 of the
  leading decade, else one), with a power of ten from 1e5 and below 1e-3.
- Commands: `SetVariable`, `GetVariable`, `GetParts`, `RemovePart`,
  `RenamePart`. A `.vsz` file gets constants with the present values, labels
  with the present text, and the commands themselves as `#feusz:` lines. A
  dataset whose expression names a variable in a folder is written as values.
- Renaming a variable, or an old definition, changes the expressions, labels
  and functions that name it. Renaming a dataset changes the variables too.
- The Variables mode (Alt+3; Alt+1 Plot, Alt+2 Data), on a frame shared by the
  modes to come: list, editor, preview, what a part uses and where it is used.
  An old constant stays one while it can be written as one. If other
  definitions use it and it is to become a variable, that is refused with the
  reason, because definitions cannot use variables.
- A hidden pane in the window's middle widened the page's place by its least
  width; `zoomAndPages` found it.

Errors that are not independent are still added as if they were: two variables
of one fit, for example. This is noted in `future_plan.md`.

## 2026-12-25: Functions (step 3)

- `Function` in `core/parts`: the variables that run, one expression or two or
  three for coordinates, parameters with their own values, a domain, F = 0, and
  how it is written. `SetFunction` makes one.
- In expressions it is called: `line(x)`, `line(x, a=2)`. Parameters are given
  by name only, so their order means nothing. Where a plot takes a function the
  name alone will do; then a fit's parameters of the same names are given to
  it. Its expressions name datasets and parts at the top level, whatever the
  data scope of what calls it.
- Errors go through a call from what it is called with and what it names. Those
  of its own parameters are left out: they belong together (a fit's), and
  adding them as independent would be wrong.
- A function that calls itself is told, and calls nest 50 deep at most. In an
  untrusted document its expression is checked and guarded as any other, and
  nothing but a function of the document can be called through a name.
- `f(x, a=1)` where a dataset is named `a`: the argument's name is no longer
  replaced by the dataset (a syntax error before), nor changed by renaming.
- Plots: the function widget's variable `t` draws the curve (x, y)(t);
  `function3d` has the mode `x,y,z=fns(u,v)`, a surface through points of its
  own. One function giving all the coordinates is enough in one of the
  settings. A function's domain is used where the plot has no range. Both new
  choices are Feusz' own and reported when saving `.vsz`.
- `EQ(f)` and `EQ(f, 'symbols')` in labels: products without signs, powers,
  fractions, roots, e^x, Greek names, subscripts from `x_0`. Veusz' markup has
  no root over a term, so a root sign and a line are used. An expression with
  anything else (`where()`, conditions) is shown as it is typed.
- Saved as `.vsz`: a definition with the parameters' present values. In plots
  the function is written out, so different parameter values are kept. A
  dataset whose expression calls a function is written as values.
- The Functions mode (Alt+4). A name in an expression that nothing else has
  becomes a parameter, and leaves with it. The preview is drawn by the page's
  own renderer from a copy of the document. "Show in plot" and "Show equation"
  use the graph chosen, or a new one, in one undo step.
- Old functions are listed there and stay definitions while they can be
  written as one. Making a definition a variable or function now also converts
  those that use it (this was refused in step 2).
- In Properties: "Register as function" on a function setting, "Insert value"
  on labels, keys and titles, also in the larger text box.
- The renderer comparison with Veusz found one mistake on the way: a function
  on a reversed axis lost its range.

## 2026-12-25: Analysis (step 4)

- `core/analysis`: an operation has a kind, settings and a name; what it makes
  is in the folder of that name (`statistics1.mean`). Kinds: Statistics,
  Filter, Histogram, and every dataset plugin. `AddOperation` and
  `RunOperation` are the commands. In the code an operation is an `Analysis`,
  because `Operation` is an undoable change there.
- What an operation makes is kept in step with it in the same undo step, and
  cannot be changed or deleted by itself. A name that is taken already is
  refused. Only the format of a variable is the user's; the operation keeps it.
- Automatic operations are calculated when something needs them, as datasets
  given by expressions are. Manual ones keep the results of the last run, which
  are saved with a digest of each thing they used. So they are known to be out
  of date after reopening too, and up to date again if the old values return.
- Out of date passes on: an automatic operation that uses such a result is
  marked as well. Pages frame what shows it and name the operations; exporting
  warns. The marks are never part of an exported file.
- Plugins may give variables: `Constant(name)` in `getDatasets()`. The old
  `DatasetPlugin()` refuses such plugins, as it has nowhere to put them.
- `SUMMARY(name)` in a label writes one line for each variable.
- Saved as `.vsz`: the present values as datasets and constants, and the
  command itself as a `#feusz:` line.
- The Analysis mode (Alt+5). Calculating runs on another thread, from a copy
  of the document. The controls of the plugins' dialog are now a widget of
  their own (`pluginfields`), used by both. What the older commands made is
  listed there and is edited in the dialogs as before; it is not converted.
- The first look at the mode showed what its test could not: all the inputs
  in one place on top of each other. They are laid out one below the other
  when a kind does not say where they go.

If one dataset plugin cannot be loaded, an operation of any plugin says that
there is no such kind. The reason is shown in the menu only.

## 2026-12-25: Fitting (step 5)

- The operation "Fit" uses the widget's own code. `render/fit.cpp` is divided
  into the data to fit (`FitInput`, `fitData()`), the fitting (`fitted()`) and
  the statistics (`statisticsOf()`), which the widget and the operation share.
  The widget's results are unchanged.
- It gives the parameters with errors, `chi2`, `redchi2`, `dof`, `r2`, the
  function `model` and the dataset `residuals`; for a straight line also `r`,
  the correlation of the data. Whether it is a line is read from the text. A
  parameter called `r` or `chi2` takes the place of that statistic.
- The function is one of the document, or an expression. The names nothing
  else has are its parameters. The table has start, fixed and bounds.
- Errors of the parameters: from the errors of the data if they have any, else
  from the scatter, because errors that are only assumed say nothing. A setting
  chooses otherwise. In that case the fit is done a second time with the
  scatter as the error: both fitters stop when they are close enough in units
  of the error, so the assumed error changed the result.
- `SUMMARY()`: equation, parameters, R², and χ² only if the data have errors.
- The band is a setting of the function plot, which draws it for a function
  that a fit makes. The covariance is kept with the results.
- "Fit…" (Insert menu and toolbar) makes a fit of the data of the plot chosen,
  in place of the fit widget. `Add('fit')` and the widget's Fit action stay.
- "Convert to analysis" (a button of the widget, or `Action('convert')`): the
  operation gets the widget's present results, not those of a new fit. The
  function plot takes its place, name and formatting, and the output label
  shows `SUMMARY()`. A test compares what is drawn, on axes with fixed ranges.
- The dialogs of filters, histograms and dataset plugins have "As operation".

A fit widget adds the range of its data to an automatic axis, a function plot
the range of its values. After converting, such an axis can differ a little if
nothing else shows the data. The label is written anew, so its digits follow
the errors.

## 2026-12-25: Variables in plot settings (step 6)

- A setting has, beside a value and a reference, an expression that it follows
  (`SettingState::expression`, `Setting::setExpression()`). `value()` gives its
  result, so nothing that reads settings had to change. Numbers, distances
  (a number is in points) and colours can have one.
- The results are kept beside those of the variables, by the text of the
  expression, and forgotten with them (`Document::expressionValue()`).
- A name alone may be a text variable (`red`, `2cm`). If there is no value, or
  not one the setting can have, it has its default and drawing warns.
- `SetToExpression(path, expression)`, also `setToExpression()` of the Python
  nodes. A `.vsz` file gets the present value, and the command as a `#feusz:`
  line; it is among what saving as `.vsz` reports.
- Renaming a variable or a dataset changes the expressions, and the uses shown
  include the settings.
- Properties: typed with "=", shown with the link mark, with the value now, or
  the problem, in the tip and the name in red if there is one. The menu has
  "Follow a variable", "Go to variable" and "Stop following (keep the value)".
  Copying to other widgets copies the expression.
- `SETTING()` is refused in variables, functions, operations and these
  expressions. What depends on a setting is not watched, so such a value would
  not follow it, and it could be a circle. Labels and datasets can use it as in
  Veusz.
- A binding wins over an expression. Typing a value, or dragging in the plot
  what the setting gives, replaces the expression, as it replaces a reference.

`RunOperation` could not be called from a script that is a Python program or
from the console: it was missing among the commands these know. Found with a
sample document for the release build. A test now calls every command there is.

## 2026-12-26: The window rearranged (stages 1–6)

**Bars and modes (stages 1 and 3)**
- The bar on the left has names under its icons, marks for problems and the
  button of the console. The four toolbars became one of a constant height,
  with Undo and Redo and what the mode needs. Buttons that do not fit lose
  their text first.
- "Into: page1 / graph1" shows, and chooses, the graph that a curve, an
  equation or results are added to. Before, they went to the first graph.
- "Plot the chosen" (Data mode) plots datasets in a graph there is or a new
  one. The status bar counts operations that are out of date.
- Ctrl+Shift+P finds commands, widgets, data, variables and functions. A
  command that is not possible says why.
- 39 line icons drawn for Feusz, coloured by the palette.

**Console (stages 2 and 5)**
- An entry can have several lines, comes back whole with Up, is completed
  with Tab and is one step to undo. The value of the last expression is shown.
- What was entered can be saved as a script. What failed or was undone since
  is a comment in it.
- Python runs beside the window, which stays usable. "Stop" or Esc ends it
  at its next step. A Python file can be run on the document, and again with
  Ctrl+F5 (F5 was taken by Reload).
- "Show what is done in the window as commands" (off at first) writes each
  step as a command, or as a comment if there is no exact one. The test does
  the self test documents one operation at a time and runs what was told on
  an empty document: 34 give the same document, and 4 have something told as
  a comment.

**The page in the three modes (stage 4)**
- Variables, Functions and Analysis show the page beside the editor, with
  what uses the chosen part framed. "Preview" shows the part alone. Adding a
  curve no longer leaves the mode.
- Back and Forward (Alt+Left, Alt+Right) go through what was looked at, and
  change nothing in the document.
- Data mode without data says how to begin.

**Finish (stage 6)**
- Pictures at 1366×768, in light and dark, at twice the resolution and in
  Japanese showed three faults, now fixed: the page was squeezed to a strip
  when the console was open, hints in empty fields had the colour of text in
  Breeze Dark, and the console button showed "(C)" in Japanese.
- The translation files were brought up to date. The main window, the panes,
  Data mode and the console are translated into Japanese (661 texts).

The pictures come from Qt's offscreen platform (Windows, Fusion style), not
from a desktop. macOS, Linux and the CI have not run this yet.

## 2026-12-26: Errors that are not independent, and plugins that cannot be read

- **Changed results:** errors of expressions that combine parameters of one
  fit now use the fit's covariance. Before, they were added as independent:
  the error of `fit1.a + fit1.b*3.4` in the test was 0.227 and is 0.089, the
  error of the fitted line there. Least squares give it exactly, and the test
  compares with that.
- A variable remembers what its error is made of (`VariableValue::shares`),
  so this holds through other variables, functions and datasets, and with
  results kept in a file. `x - x` of a variable has no error, also when one
  goes through another variable. An error that is given is its own.
- **Changed results:** the parameters of a function now carry their errors
  (`fit1.model(3)`). They were left out on 2026-12-25, because a fit's
  belong together, which the covariance now takes care of.
- **Changed results:** points of one dataset are independent of each other.
  `y[1:] - y[:-1]` moved all points together, so errors of 0.3 and 0.4 gave
  0.1; they give 0.5. Filters by the dataset itself (`y[y > 3]`) work too.
  Only expressions that index are worked out this way (0.3 s at most for a
  million points in three trials).
- A dataset or tools plugin that cannot be read no longer takes the others
  with it. The menu shows the reason, and an operation of its kind says it
  instead of "there is no kind of operation".

## 2026-12-26: Switches, choices and lists follow expressions

- Settings that are switches (`hide`), choices (line styles, markers, ...),
  colour maps, palettes, fonts and lists of numbers (ticks at given places)
  can follow an expression, as numbers, distances and colours could.
- `n > 3` turns a switch on. An expression can give a text:
  `'dashed' if n > 3 else 'solid'`, also for colours, distances and "Auto".
  A list takes `[0, limit]`, a dataset, or a text variable such as `1, 2.5`;
  gaps in it are left out, and 10000 values are the most.
- A text that is no choice is told with the choices there are. The setting
  then has its default, as before.
- Texts are left out on purpose: labels show values by `%{{ ... }}%`, and one
  that begins with "=" stays the text it is.
- The menu of a setting offers text variables for choices, and its dialog
  names the choices or gives an example for the kind.

## 2026-12-26: Smooth, Derivative, Integral and Peaks

Four operations of the Analysis mode on a curve y(x), in `core/curves`. They
need no Python, and the points can be spaced unevenly.

- **Smooth** and **Derivative** (orders 1 to 4) fit a polynomial to the points
  about each point (Savitzky and Golay). At the ends the window stays within
  the data. The derivative of 3 points and degree 2, the default, is that of
  `numpy.gradient(edge_order=2)`. Gaps stay gaps, and each value keeps its
  place in the data.
- **Integral** is of the straight lines between the points: `area`, and its
  growth along x. A range is cut between points; the baseline is zero or the
  line through the ends of the range. Falling x is integrated from the lowest
  to the highest. A closed loop has its area, with the sign of its direction.
- **Peaks** gives positions, heights, prominences and widths at half
  prominence, and `n`. The rules are those of `scipy.signal.find_peaks`, with
  distances and widths in the units of x. The place and height are those of a
  parabola through three points unless this is turned off. Auto prominence is
  a tenth of the range of y.
- The errors of y are carried, those of x are not. Neighbouring values of a
  smoothed curve share points, so their errors are not independent, and
  expressions that combine them do not know it. Peaks have no errors.
- x that goes back and forth is told, with "Sort by x first" as the way out.
  With dates, x stays dates and slopes and areas are per second.
- "Add curve" draws what they give in the graph, and the preview shows it.

Checked: the values against SciPy 1.15 and numpy, and the errors by moving
each point by its own. With the default settings a million points took less than a second for each.

## 2026-12-26: Changes after the first trial of the window

From the user's notes on the trial build.

- **Buttons that looked disabled.** "Plot the chosen" and "Calculate" were
  filled with Windows' accent colour, which was a grey (#506773) on that
  computer, with a black icon. A grey accent is now replaced by a blue, and
  the icon has the colour of the text. In Windows' own style the icons of
  disabled buttons were as black as the others; they are faint now.
- **What a click does.** Select, Read points and Zoom axes are named, in one
  frame, and the one in use is filled. The axes button works at once with the
  tool used last; its arrow has the others. Esc on the page goes back to
  Select.
- **What is added**, from the large to the small: Page, Graph, Axis, XY, Plot,
  Annotate, Shape, Picture; the Insert menu has the same groups. Graph has
  headings for 2D and 3D. Shapes and picture files are no annotations and have
  buttons of their own. `binding` is a rule for other widgets, not a graph: it
  is in the Insert menu only.
- **Icons.** `implicit`, `binding` and `nonorthfunc` (Veusz gives it that of
  `function`) have their own; a test compares all of them.
- **Keys.** The status bar gives a command's key with its description. The
  mouse's Back and Forward buttons go back and forward.
- **Functions in Plot.** The function of `function`, `implicit`,
  `nonorthfunc`, `axis-function` and `function3d` is typed, or chosen from the
  functions such a widget can draw. The variable or mode it needs is set with
  it, in one step.
- **"Into" is now "Add to:"**, a field before the buttons that use it. It was
  a button that seemed to do nothing, as it only chose the graph.
- **Preview first**, then Page, for functions and for operations that have a
  picture. After "Add curve" the page is shown until another item is chosen,
  unless Preview was chosen by hand.
- **Equal scales** in the preview of a function, on by default and kept. For
  y(x) the range of x stays, and the part of y about zero is shown.
- **Analysis** has its new operations on the toolbar: Fit, Statistics, Curve,
  Filter and More (plugins).
- **Histogram** was calculated but never drawn. It has a preview, and "Add
  curve" adds bars. Bins of unequal width are drawn as a line across each bin,
  as the bars of a bar chart are all as wide.

## 2026-12-26: Faults found by the CI

The first CI run of the three new modes. Windows passed. The logs held none
for macOS.
- **Freed memory read** (address sanitizer; `test_hdf5`, `test_python`) when a
  file is loaded into a document that is not empty. `clearDocument()` gave
  `replaceDatasetEntry()` the key of the entry it removes, and the function
  used the name afterwards. `replacePart()` had the same fault, not seen yet.
  Both now take the name by value. Test: `loadedOverAnother` (it shows the
  fault under a sanitizer only).
- **Ubuntu did not compile:** an unused variable in `inputDigests()`, which GCC
  tells and MSVC does not.
- **`pageScrollDrag`** was wrong, not the program: it took the place of the
  mouse from the page, which had moved by some pixels as a pane changed its
  width.
- The core and GUI tests were run with MSVC's address sanitizer
  (`/fsanitize=address`) as well: no fault.
- The next run passed on Windows, Ubuntu and with the sanitizers. The macOS
  job never got a runner (GitHub is short of arm64 ones), so the CI now uses
  `macos-26-intel`, and arm64 only when started by hand (`future_plan.md` §1).
- The first run on `macos-26-intel` did not get past the compiler cache in 88
  minutes: Homebrew has no ready-made packages for Intel any more, and built
  CMake, OpenSSL and more for ccache, with LLVM and Rust still to come. The CI
  now takes ccache's own release and the Ninja of the runner, nothing from
  Homebrew, and a job ends after two hours.
- **`substitutionTexts`** (`test_python`) failed twice with the sanitizers: an
  untrusted `sum([x,x,...])` of 2000 names took longer than the 10 s allowed.
  The profile hook that watches the time was called 1.5 million times, 1.26
  million of them in the driver's own checking and rewriting of the
  expression. These now run without it (`_unwatched`; the length of an
  expression limits them), and the deadline is looked at afterwards. On
  Windows: 414 ms before, 114 ms now.
- Qt 6.13 for macOS has programs for arm64 only (`moc` gave "Unknown system
  error -86"). The CI's macOS job on Intel takes Qt 6.12, the last for both.
- First whole run on `macos-26-intel`, with Qt 6.12: Feusz builds without
  warnings of its own, and 18 of the 19 tests passed. `veuszComparison` missed
  17 grid lines of `3d_function` that were drawn: long lines in 3D are cut into
  pieces of 0.25, and for a line a whole number of pieces long the rounding of
  the processor decides whether there is one more. The comparison allowed for
  this for Feusz' lines only, now for Veusz' too. Seen on Windows as well with
  the scene turned by 1e-14 degrees; lines that are really missing are still
  found (tried with grid lines hidden).

## 2026-12-26: Notes and builds tidied

- All jobs of the CI passed.
- `UI_plan.md`, its picture and the three opinions on the UI were removed, as
  the plan is built. The decisions that last are in `knowledge.md` §3.1, what
  is left to do in `future_plan.md` §5. The comments in the code point there.
- `future_plan.md` holds only what is still to do. The corrected differences
  from Veusz, for the migration guide, and the claims checked and dropped are
  now `knowledge.md` §7 and §8.

## 2026-12-26: Second trial of the window

- The panes at the left became as narrow as they can be on coming back to the
  Plot mode, if Properties and Formatting were in one place as tabs: the size
  of the tab behind, never laid out, was put back too. Now only the size of the
  one in front is kept, with the height of the tabs, and it stays in front.
  Found by random steps on the saved layout. Tests: `tabbedPanesKeepTheirWidth`,
  `plotPanesKeepTheirWidth`.
- A switch in the row last used showed no check while it was on, such as Linked
  of a function axis: Qt's Windows 11 style changed its palette. The value was
  right. Test: `switchIsChecked`.
- As in Veusz (`BoolSwitch`, `ChoiceSwitch`), settings that do nothing for the
  value of another are not shown: Linked axis or Min and Max of a function axis,
  by Linked; the data or the statistics of a box plot, by Calculate; the
  functions of a 3D function, by Mode. For parts edited together, what any of
  them uses is shown. Test: `switchesShowWhatIsUsed`.
- Fills have a type: Color, Gradient or Pattern (`knowledge.md` §3.3). Gradients
  can also be diagonal, their colours can be swapped, and keys and pages can
  have one. `gradient` got the values `diagonal down` and `diagonal up`.
- `transparent` as the colour of a fill was drawn white, as in Veusz; it is now
  see-through. The colour dialog can choose transparent colours. A gradient to
  `transparent` fades instead of going to white. Tests: `fillKinds`,
  `gradientWaysAndTransparentFills`.

## 2026-12-26: Fits of several peaks

- New operation **Fit peaks** of the Analysis mode (`render/peakmodel`,
  `render/fit`): a sum of Gaussian, Lorentzian or pseudo-Voigt peaks on no, a
  constant or a sloping baseline, fitted at once by the fitter of "Fit", in the
  same range and with the same treatment of errors. Peaks may point downwards
  and may share one width.
- Peak k gives `xk`, `hk` (over the baseline), `wk` (at half its height), `mk`
  (the Lorentzian part) and `areak`; there are also the datasets `positions`,
  `heights`, `widths` and `areas`, and the functions `model`, `baseline` and
  `peakk`. The covariance has the areas in it, so that a ratio of two
  overlapping peaks has the right error. Bands work for each of the functions.
- No values to start from are needed. The number of peaks is counted from the
  data when it is 0, and is then a setting: what the operation gives does not
  change with the data. Tops come from the rules of "Peaks"
  (`curvePeaks()`, now apart); if more peaks are asked for, they are put one by
  one where the most is left, or by splitting one, whichever fits better.
  Starts, bounds and fixed values can be given for each parameter; the table
  shows "Auto" for the others.
- Compared with SciPy 1.15 (`curve_fit`): values within 2e-5 and errors within
  2e-4 of theirs, for three peaks of which one is only a shoulder. Of 400 random
  sums of 2 to 5 overlapping peaks with noise, 399 gave the same chi^2 as a fit
  from the true values; the test keeps 100.
- In the window: the arrow at "Fit" has both kinds of fits, which start with
  the data of the plot chosen. "Add peaks" draws each peak on the baseline, in
  one step. Tests: `peakFits`, `peakFitsFindTheirStart`, `peakFitsShown`.
- Whether a peak asked for is really there is not judged: its error and chi^2
  have to be looked at.

## 2026-12-26: Disk image for macOS on Intel

- `release.yml` also packages macOS on Intel (`macos-26-intel`, Qt 6.12, the last
  for it). The disk images are named by processor: `macos-arm64`, `macos-x86_64`.
- Both are built for the oldest macOS their Qt supports, read from QtCore (14.4
  for Qt 6.12 by its documentation). Before, no target was set, so the compiler
  took the runner's macOS. The job checks the program's processor and its oldest
  macOS. HDF5 is built for the same macOS, with a cache apart from the CI's.
- The draft release needs all four packages. Not yet run on GitHub.
