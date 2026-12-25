# Feusz project plan

Updated 2026-12-25. This is the plan as it stands now. It merges:
- the owner's first request (2026-12-02);
- plan v3 (2026-12-02, written in Japanese);
- the decisions the owner made after v3.

Where a decision changed, the change is marked **Changed** with its
date. What was built is in `development_log.md`, the remaining work in
`future_plan.md`, and lessons and design details in `knowledge.md`.

## 1. Purpose

Feusz ("a Fork of Veusz") rewrites the Veusz plotting application from
scratch. The owner is one of Veusz' contributors.

Problems with Veusz that started the project:
- Development, issues and pull requests move slowly.
- It gets slower the longer it is used, and some operations are slow.
- `pip install veusz` often fails. PyPI has only an sdist, which needs
  qmake, Qt headers, sip and a compiler.
- The embedded Python cannot import outside modules reliably, and it is
  hard to combine with matplotlib and other libraries.
- Much-requested features are missing, implicit functions among them.
- Shapes are hard to select, move and crop. There are no guides or
  snapping, and no way to move several objects by an amount.
- 3D is awkward to handle, and the API is uneven between 2D and 3D. For
  example, 3D lines can change colour along their length but 2D lines
  cannot.
- Image export has reported bugs, plugins are immature, and the build
  process holds releases back.

Goals:
- A new internal structure: a C++ core, the Qt GUI in C++, and Python
  outside the core.
- Code that is robust, fast and easy to maintain.
- Read `.vsz`/`.vszh5` and `.fsz`/`.fszh5`, and write `.fsz`/`.fszh5`.
- Automated test, release and registration through GitHub workflows.
- Requested plotting features. Better fitting and bar charts.
- More image formats, documents embedded in images, and editable plots
  in Word and PowerPoint (OLE).
- Later: new icons, a web site (feusz.github.io), a manual and an
  official plugin catalogue.

What must be kept:
- Veusz' philosophy and application design.
- Its user interface, except the parts with known problems. A Veusz
  user should feel Feusz is an update.
- Its features, except those that are unreasonable to keep.
- Qt, and cross-platform distribution.
- Veusz documents open and give the intended result in almost all
  cases.

What need not be kept:
- An exact layout.
- Veusz' internal structure.
- Compatibility with very old Veusz versions.
- Veusz' plugin compatibility, as few plugins exist.
- Forward compatibility: Veusz does not have to read `.fsz` (D20).

## 2. Settled decisions

These are the owner's decisions. Do not re-open them.

| # | Topic | Decision |
|---|---|---|
| D1 | Architecture | A new C++ application: a C++ core, a Qt Widgets GUI and an embedded CPython. No PyQt and no sip |
| D2 | Python binding | nanobind for the public API. The CPython C API starts and stops the interpreter and sets up imports |
| D3 | Loading `.vsz` | Documents keep being run as Python, outside modules included, as in Veusz. `.fsz` stays a Python command script. Safety comes from the trust model (§5) |
| D4 | Python use | The Python built into the application, and `pip install feusz` |
| D5 | Way of working | Mainly one person with AI. GUI first. Windows, macOS and Linux together from the start |
| D6 | Upstream | No contact with Veusz and no approval sought. Copyright notices that the GPL requires are kept |
| D7 | Name | Feusz/feusz, in Takuro Hosomi's name |
| D8 | Dropped features | DBus, SAMP, `veusz_listen`, EPS/PS (Ghostscript), part of the 0.x formats. **Changed 2026-12-11:** the tutorial is kept. Veusz' interactive tutorial was ported and is offered on the first start |
| D9 | Licence | GPL-3.0-or-later |
| D10 | Qt version | The latest stable Qt for CI and packages, fixed per release. Local builds also work with 6.9.1. The minimum is 6.8 |
| D11 | Veusz PRs | #832 not taken. #840 (label formatting) and #842 (EMF on the clipboard) were evaluated and taken (2026-12-06) |
| D12 | Translations | Veusz' translations carried over. English first |
| D13 | Δ field | **Dropped 2026-12-09.** A Δ field for changing numbers by an amount was built and then removed. Shapes are moved on the page instead (snapping, arrow keys, several at once) |
| D14 | PyQt and Veusz internals | Not supported. Feusz warns when a document uses them |
| D15 | Veusz' slow start | The cause is not known. The owner suspects unreachable folders in the recent-files list. Feusz never checks files at startup (§4.3) |
| D16 | Supported systems | The versions each vendor supports now |
| D17 | Bundled Python | The latest stable Python, as long as numpy and the other wheels exist for it |
| D18 | Git | **Changed 2026-12-13:** work is committed and pushed directly to `main` of `feusz/feusz`. At first, each topic had a branch and a PR from the `korintje/feusz` fork |
| D19 | Private documents | The owner's own `.vsz` files stay outside the repository (`corpus_private/`, git-ignored). Public CI uses only Veusz' and its web site's examples |
| D20 | Compatibility direction (2026-12-07) | Veusz documents must open in Feusz. Veusz need not open Feusz' documents. Feusz may add widget types, settings and choices of its own |
| D21 | Files read by documents (2026-12-23) | A document may read local files, network paths and devices, whether it is trusted or not, as in Veusz. The risk is accepted (`knowledge.md` §5) |
| D22 | Trust in the Python API (2026-12-23) | Documents made with `import feusz` or `feusz.embed` are trusted |
| D23 | Wrong numbers inherited from Veusz (2026-12-23) | Corrected one by one. Each is recorded as a known difference |
| D24 | Python programs in `Load()` (2026-12-23) | The Python API refuses a file that is a Python program unless `trusted=True` is given. Veusz always runs it |
| D25 | Variables, functions and analysis (2026-12-25) | Three modes join Plot and Data: Variables, Functions and Analysis. Each part of a document is edited in one place only, and what depends on it follows (§7.6) |
| D26 | Variables (2026-12-25) | One value: a number with an optional error, a text or a date and time. A constant is a variable that refers to nothing. Arrays stay datasets |
| D27 | Fitting (2026-12-25) | An operation of the Analysis mode, giving variables and a function. The fit widget can no longer be added. Old ones open and work unchanged, and are converted only when the user asks |
| D28 | Fit results (2026-12-25) | **Changed:** saved in the document (before, they were not) |
| D29 | Datasets made by an expression (2026-12-25) | Edited in the Data mode. Filters, histograms and dataset plugins move to the Analysis mode |
| D30 | Recalculation (2026-12-25) | Automatic by default. An operation can be set to manual, and is then marked when out of date |
| D31 | Functions (2026-12-25) | Have parameters with default values, which each plot may change. An expression can still be typed straight into a plot, with a button to register it as a function |
| D32 | Results shown in plots (2026-12-25) | Labels refer to variables, equations and summaries by the existing `%{{ ... }}%`. No new widget type |
| D33 | Variables in plot settings (2026-12-25) | Axis ranges, line widths and so on may use variables, as the last stage of this work |

Later decisions on single features are listed in `knowledge.md`, with
their designs. These cover the dataset editor (E1–E12), dataset folders
(H-D1–H-D5), colours and bindings, and accepted risks.

## 3. Principles

1. The command API and the settings are a contract. They are extracted
   by running Veusz 4.2.1 (`spec/veusz-4.2.1.json`, made by
   `tools/spec_extract`). Feusz' additions are in
   `spec/feusz-extensions.json`. Neither file is edited by hand where a
   tool makes it.
2. A document with only static data can be built, drawn and exported by
   the core, without Python. Expressions, plugins and documents written
   as programs need the runtime.
3. Claims about performance come from measurements.
4. Stages end when their acceptance conditions are met, not on dates.
5. Everything that can be automated is. Acceptance by outside services
   (conda-forge, Debian) is a separate task.
6. A document's meaning does not change between Veusz and Feusz. New
   behaviour comes as new settings, values or commands. Old values are
   converted when read, and Veusz' commands keep their meaning.
   Exception (D23): where Veusz' own numbers are wrong, such as the
   errors of density histograms, Feusz corrects them one by one and
   records each as a known difference (`future_plan.md` §1.4).

## 4. Architecture

```
Qt Widgets GUI ──┐
CLI / batch ─────┼─→ Commands (undo, transactions) ─→ Document / Data ─→ Render / Export
Python API ──────┤                                    (typed settings,     (display lists,
veusz.embed ─────┘                                     paths, datasets)     QPainter)
        ▲                                                       ▲
        └──── CPython runtime (C API; nanobind for the API) ────┘
I/O: .vsz/.vszh5/.fsz/.fszh5, atomic saves
```

### 4.1 Modules (`src/`)

| Module | Role |
|---|---|
| `core` | Document, widgets, typed settings, datasets, operations and undo, command interface, file reading and writing, data imports, dataset paths. Depends on Qt Core only |
| `render` | Layout, axes, text, every plotter, 3D, palettes, display lists, export (PDF, SVG, bitmaps, EMF) |
| `app` | The Qt Widgets GUI: main window, panes, property editor, dialogs, Data mode |
| `python` | The embedded interpreter: running documents, expressions, the allow-list, plugins |
| `pymodule` | `import feusz`, the Python package and wheel |
| `ole`, `olelink`, `olestorage` | Windows OLE: the COM server `feusz_ole`, the link to the editing Feusz, the object storage |

### 4.2 Rendering

- One display list is drawn to the screen and to every export format.
- Pages are drawn on worker threads from document snapshots, and the
  work can be cancelled. Export, printing and fits work the same way.
- Redrawing only what changed starts with whole pages. It is refined
  only after measurements show a benefit.
- Thinning points for the screen (LOD) must keep extremes, sudden
  changes, gaps, log axes and error bars. Not built yet.

### 4.3 Startup

- No synchronous checks for files at startup or when building the
  recent-files menu. A file is checked when it is opened.
- Target, not yet measured: with 10 unreachable recent files, the time
  to the first usable window differs by at most 100 ms (median) from an
  empty list.

### 4.4 Python

- The bundled CPython is the latest stable version. User packages go to
  a writable area, not into the signed application
  (`python::userPackagesDir()`, one folder for each Python version).
- An outside Python environment is used only if the architecture, ABI,
  native libraries and Qt all fit. Two Python DLLs never mix in one
  process. `FEUSZ_PYTHONHOME` is checked before Python starts.
- A diagnostics window shows the interpreter, version, paths and import
  failures.
- `import feusz` works beside PyQt6 in one Python (tested on Windows;
  Linux and macOS wheels are still to come, see `future_plan.md` §5).
- `feusz.embed` provides Veusz' embedding interface, also under the name
  `veusz.embed`. A dropped feature that is called reports why and what
  to use instead.

## 5. Security

The command layer, the expression layer and the trust layer protect the
user together.

1. **Commands.** A document is parsed into an AST. If it has only saved
   commands and literals, the C++ interpreter builds it. Loops,
   functions, imports and other code run in CPython only for trusted
   documents.
   - *File reads (D21):* `AddImportPath`, `ImportFile*` and QDP `@`
     includes may read any path without trust: local files, network
     paths and devices.
   - *Pasted contents* may only use the commands they need: widgets
     `To`, `Add`, `Set` and `SetToReference`; datasets those that define
     data. Style sheets and custom definitions are files the user chooses.
     They may use all commands, none of which writes a file or runs
     Python.
2. **Expressions.** Expressions are still evaluated with Python and
   numpy, as in Veusz. For untrusted documents the AST is checked
   against an allow-list: literals, operators, comparisons, subscripts
   and calls of allowed names. Attributes, dunders, lambdas and
   comprehensions are refused. There are limits on length, time and
   array sizes. A refused expression is not evaluated, and a diagnostic
   is shown.
3. **Trust.** Custom imports and functions, plugins, and files that are
   written or run need a trusted document. A document is trusted if it
   is in a trusted folder, or if its contents are those of one the user
   trusted, or saved while it was trusted (recorded by hash, at most
   500). Saving an untrusted document does not make it trusted: one saves
   without having looked at the expressions. A document opened from an
   image is never trusted by its folder.
   - *Python API (D22, D24):* documents made by a program with
     `import feusz` or `feusz.embed` are trusted. Files read with
     `Load()` are trusted only with `trusted=True`. Without it, a file
     that is a Python program is refused.

Also:
- Preferences are versioned, checked JSON. Trusted folders, permissions
  and outside Python paths are not imported from Veusz.
- Recent, trust and cache lists have limits and no duplicates.
- Untrusted Python stays in process (owner's decision, 2026-12-13). See
  `knowledge.md`, "Accepted risks".
- CI runs ASan/UBSan, and a weekly fuzz job.

## 6. Files and formats

- Reads `.vsz`, `.vszh5`, `.fsz`, `.fszh5` and documents embedded in
  PNG files. Saves `.fsz` and `.fszh5`. Veusz files are never
  overwritten without asking.
- `.fsz` is a Python command script. New commands and settings may be
  added, but existing commands keep their meaning. When saving for
  Veusz, Feusz-only content is reported or written as `#feusz:`
  comments *(incomplete: `feuszChoices`, `auto:<palette>`, `Palette`
  customs, and Feusz-only link arguments are currently missed by
  `feuszOnlyFeatures()` / `Dialect::Veusz`)*.
- Unknown items and missing data give diagnostics. A document opened
  only in part is opened with warnings that say what is missing, and
  what could not be applied is saved again.
- Saves are atomic.
- Export: PDF, SVG, PNG, JPG, TIFF, BMP, WebP, AVIF (if Qt has it) and
  EMF. No EPS/PS. Bitmap formats are offered if `QImageWriter` can write
  them. TIFF and WebP need the Qt Image Formats module, which the
  packages and the wheel include; AVIF needs a plugin they do not have.
- Data import: text, CSV, HDF5, FITS, NPY/NPZ, QDP, binary, 2D and
  plugins. Candidates for later: Parquet, Excel and SQLite, after
  demand is checked.
- Documents in images: first in PNG (iTXt, done). SVG, PDF and WebP are
  decided format by format.
- Windows clipboard and OLE:
  - stage 1: EMF, DIB and PNG on the clipboard (done);
  - stage 2: Feusz' own format, for pasting back as widgets (done);
  - stage 3: editable OLE plots in Office (done, native COM server).

## 7. Features

### 7.1 Kept from Veusz

Every widget type, data import and processing, fitting, the picker,
the console, the CLI and batch processing, translations and
`veusz.embed`. Dropped features (D8) count neither as missing nor in
compatibility rates.

### 7.2 Improvements

| Area | Content |
|---|---|
| Selection | Click inside shapes, Alt+click for widgets below, rubber-band selection |
| Moving | Snapping to the page, axis values, other widgets and a grid; guides; align and distribute; arrow keys; several widgets at once, as in PowerPoint |
| Crop | Non-destructive crop of pictures |
| Units | Width and height follow the position mode (#824) |
| Undo | Limited by count and memory; a History pane |
| 3D | Rotate, pan and zoom with the mouse; view presets |
| Appearance | HiDPI, dark schemes, changeable shortcuts, icons (low priority) |
| Labels | Formatting buttons (Veusz PR #840) |
| Data | A spreadsheet-like dataset editor in the main window (Plot and Data modes) |
| Calculation | Variables, functions and analysis, each with its own mode (§7.6) |
| Data structure | Dataset folders and data scopes |
| Colours | Fixed, Series and Points colour modes; palettes; a palette editor |
| Settings | Binding widgets, which set one setting of many widgets from a dataset or list |

### 7.3 Uniform API

2D and 3D give colours, ranges, scales and colour maps the same way.
Veusz' `Color` group and `colorMap` are extended to 2D lines, fills and
error bars.

### 7.4 Scientific features

- Implicit functions F(x, y) = 0, traced as zero contours on a grid.
  Adaptive refinement is optional. 3D implicit functions are separate.
- Fitting: Levenberg–Marquardt in C++, iminuit when installed. It has
  weights, fixed parameters, bounds, covariance, degrees of freedom,
  residuals, r², and confidence and prediction bands. Results are named
  as in lmfit. Fitting becomes an operation whose results are saved in
  the document (D27, D28, §7.6).
- Bar charts: a `stacked-relative` mode and a `keyOrder` setting.
- Fill between curves, a marker per point, gradient fills, exact tick
  control.
- Later candidates: wind roses, streamlines, probability axes, and
  importing matplotlib figures.
- In Jupyter, `import feusz` shows figures as SVG or PNG.

### 7.5 Plugins

A static, signed catalogue in `feusz/plugins`. Python plugins first.
C++ plugins and plugins that add widgets or formats come later.

### 7.6 Variables, functions and analysis

Designed with the owner and built on 2026-12-25 (D25–D33). What is left
is in `future_plan.md` §7.

**Aim.** The way from raw data to a plot is kept in the document as a
chain of named parts. Each part is edited in one place, and a change is
followed by everything that uses it.

| Part | What it is | Edited in |
|---|---|---|
| Dataset | Values entered, imported or given by an expression | Data |
| Variable | One value (D26) | Variables |
| Function | An expression giving points from coordinates or parameters | Functions |
| Operation | Makes datasets, variables and functions, several at once, from inputs and settings | Analysis |

**Common rules**
1. The outputs of an operation are also listed in the mode of their
   kind. They cannot be edited there; a link leads to the operation.
2. Every part shows what it uses and where it is used.
3. A part that depends on itself is an error. If an input fails, what
   depends on it shows the failure. Old values are never used silently.
4. Renaming a part updates what refers to it, in one undo step.
5. New names are unique among datasets, variables and functions. Old
   documents that use a name twice keep their meaning.
6. Existing documents give the same results.
7. Expressions of variables, functions and operations follow the trust
   rules of §5, as definitions do now.

**Names.** Parts may be in folders, as datasets are. The outputs of an
operation go into a folder named after it by default: `fit1/a`,
`fit1/model`, written `fit1.a` in expressions. Variables and functions
at the top level can be used everywhere, whatever the data scope, as
definitions can now.

**Recalculation.** Only what depends on a change is computed again.
(Now, any change of a definition discards all derived datasets.)
Automatic operations are computed when the document is opened. The
results of manual ones are saved, so opening a document does not change
its numbers. Fits are manual by default.

**Functions.** A function is described by the coordinates it gives and
the number of variables that run: one gives a line, two a surface.

| | One running variable | Two |
|---|---|---|
| 2D | y(x), x(y), (x, y)(u) | F(x, y) = 0 |
| 3D | (x, y, z)(u), and two coordinates from the third | z(x, y), x(y, z), y(z, x), (x, y, z)(u, v) |

- Three running variables (a volume) are left out for now.
- A function holds its expression, parameters and domain. The plot holds
  colours, lines, the number of steps and its own parameter values.
- One function can be used by several plots, in expressions, and as the
  model of a fit.
- Functions of any number of arguments that cannot be plotted, as
  definitions such as `f(a, b)` allow, are kept as helper functions.

**Operations.** The dataset plugins, filters, histograms, statistics
(mean, standard deviation and so on) and fits. Plugins may also give
variables.

**The fit widget (D27).** It chooses data, fits, keeps results, writes a
label and draws, and one option makes the fit depend on the range of the
plotted axis. These roles are divided: the operation calculates, and a
plot draws the function and its confidence band. The old widget and
`Add('fit')` keep working, with the same fitting code as the operation.
Converting one fixes the axis range as numbers.

**Results in plots (D32)**

| In a label, key or axis label | Shows |
|---|---|
| `%{{ fit1.a }}%` | 2.31 ± 0.04, in the variable's own format |
| `%{{ EQ(fit1.model) }}%` | y = 2.31x − 0.45 |
| `%{{ EQ(fit1.model, 'symbols') }}%` | y = ax + b |
| `%{{ SUMMARY(fit1) }}%` | Equation, parameters, R², χ², on several lines |

- An expression carries the errors of what it uses. Parameters of one fit
  count with the fit's covariance, and a value used twice (also through
  other variables) is one error. Points of a dataset are independent.
- By default the error decides the number of digits. Calculations use
  the full value.
- Powers, fractions, roots and signs are set as mathematics. A function
  can have a template, such as `y = {a}x + {b}`. What cannot be set is
  shown as the source expression.
- R² is given for every fit, the correlation coefficient R only for
  straight lines.
- A label that shows a result out of date is marked while editing, and
  exporting warns. A failed result shows an error.
- "Show in plot" (Functions, Analysis) adds a label. "Insert value", at
  label and key settings, offers a list of what can be shown.

**Settings (D33).** A setting that is a number, a distance, a colour, a
switch, a choice or a list of numbers can follow an expression. It is given
from the menu of the setting, or typed in Properties with "=", as in a
spreadsheet: `= limit*1.1`; without "=" an expression is calculated once,
as in Veusz.
- Its names are those of the top level, whatever the data scope.
- A number is a distance in points; a text variable gives a colour or a
  distance with its unit (`2cm`).
- A switch is on if the expression is true or not 0 (`n > 3`). A choice, or
  a colour, takes a text: `'dashed' if n > 3 else 'solid'`. A list takes
  what gives numbers: `[0, limit]`, or a dataset.
- Texts and names of datasets do not follow one: labels show values with
  `%{{ ... }}%`, and may themselves begin with "=".
- Without a value the setting has its default, and drawing warns.
- Variables, functions, operations and these expressions cannot read
  settings (`SETTING()`), so plots do not feed back into calculations.
- One value for one setting is an expression; the values of a dataset for
  a row of widgets are the work of the binding widget, which wins if both
  are given.

**Screen.** The bar on the left switches between Plot, Data, Variables,
Functions and Analysis (Alt+1 to Alt+5). The three new modes are laid out alike: a list
with folders and states on the left, the editor in the middle, the page
(or a preview of the part alone) and the uses on the right. The menus of today, such as Data → Operations,
stay and lead to the new modes. Custom definitions keeps the imports and
colours.

**Files and commands**

```python
SetVariable('g', '9.81', error='0.02')
SetFunction('line', 'a*x + b', over=['x'], params={'a': 1, 'b': 0})
AddOperation('fit1', 'Fit', {'x': 't', 'y': 'v', 'model': 'line'}, update='manual')
SetToExpression('/page1/graph1/x/max', 'limit*1.1')
```

- `AddCustom`, `DatasetPlugin`, `FilterDatasets` and `CreateHistogram`
  keep their meaning (§3, principle 6), and what they make appears in
  the new modes.
- Old definitions are shown as variables or functions. Others, such as
  arrays, are kept as they are under "Other definitions".
- Saving as `.vsz` writes variables and functions with `AddCustom`, the
  outputs of operations Veusz lacks as values, and the label functions as
  their present text. What is lost is reported.

## 8. Stages

| Stage | Content | Done when | Status |
|---|---|---|---|
| A: baseline | Reference version, extracted spec, golden corpus, issue triage, CI skeleton | Every problem has evidence and a priority | Done |
| B: early GUI and risky prototypes | GUI on three systems, embedded CPython, HDF5, the full xy workflow, a minimal wheel, image embedding and OLE prototypes | Representative documents run on the new model, from the GUI and from Python | Done |
| C: core alpha | Document, data, text, undo, basic GUI, 2D export, automated packages | GUI, Python and CLI give the same results; save and reload keep the meaning | Done (0.0.1–0.0.4) |
| D: compatibility | All 2D and 3D widgets, data, fitting, compatibility level, `veusz.embed`, translations | All required features; no serious differences on old documents | In progress: GUI checks on macOS/Linux, `\marker{...}` / MathML text, the defects left in `future_plan.md` §1, correcting wrong numbers inherited from Veusz (D23), POSIX FIFO capture, and `feusz.embed` parity remain |
| E: improved beta | Interaction, fitting, bars, implicit functions, colour API, #840/#842, signed packages | Each feature passes its tests | In progress: security/trust fixes, thread-safety & crash fixes, Python runtime/wheel fixes, version sync, and signing remain |
| F: release for migration | Migration guide, supported systems, known differences, distribution channels | §9.3 | Not started |
| G: extensions | Documents in images, OLE, plugins, icons, manual, web site | Each feature's acceptance tests | Partly done (PNG embedding, OLE) |
| H: variables, functions and analysis | §7.6, in six steps (`future_plan.md` §7) | Each step can be released alone: its tests pass and existing documents give the same results | Built 2026-12-25 |

Large features are not developed at the same time. AI parallel work
helps but is never assumed in estimates.

## 9. Quality

### 9.1 Tests

- C++ unit tests (Qt Test), Python API tests (pytest), compatibility
  tests against Veusz' output (`test_golden`, `test_render`).
- GUI scenario tests, offscreen (`test_gui_smoke`).
- Performance (`test_perf`), resource failures (full disk, refused
  memory), sanitizers, fuzzing of documents and of the data readers.
- Install-to-uninstall tests on clean systems.

### 9.2 Judging compatibility

- Structure: the widget tree, setting values, data, axis ranges and
  expression results.
- Appearance: compared with fixed fonts. Tolerances are set item by
  item. A missing axis, data or key, or a change of scientific meaning,
  is a serious difference, and none is allowed.
- Any claim of "almost the same" states the number of cases tested and
  lists the differences.

### 9.3 Release for migration

- No unimplemented features within the agreed scope.
- No serious bugs: wrong numbers, damaged documents or missing output.
- Supported systems and known differences are documented.

## 10. Distribution

- CI builds and tests every push on Windows, macOS and Linux. A tag
  `v*` builds the packages and a draft GitHub release, which the owner
  publishes.
- Packages: Windows, macOS (disk image, signed ad hoc), Linux
  (AppImage), each with the Python Feusz embeds. Wheels for
  `pip install feusz`.
- Signing: Authenticode on Windows, Developer ID and notarisation on
  macOS, in Takuro Hosomi's name. Secrets in GitHub Environments.
- PyPI: the `feusz` wheel has the core, the Python API and headless
  drawing with Qt Gui bundled. It must install without a Qt
  development setup, and it is tested beside PyQt and PySide.
- Linux: AppImage, Flatpak, and an APT repository or PPA. Debian and
  conda-forge have their own reviews.
- Translations: Veusz' `.ts` files carried over and matched to Feusz'
  keys. Translators' credits kept.
- Documentation in Sphinx, with the API generated. The web site is
  feusz.github.io.

## 11. Licence

- Feusz is GPL-3.0-or-later. Veusz is GPL-2.0-or-later, and its
  copyright notices stay on the parts derived from it.
- Third-party parts keep their licences: `kde-*.svg` (LGPL-2.1), Qt
  (LGPL-3.0), nanobind (BSD-3), CPython (PSF), HDF5 (BSD-3), zlib and
  libaec. `qtmml` (LGPL-2.1) is not bundled yet (MathML is not drawn).
  Contours are traced by Feusz' own code, not matplotlib's nc_cntr.
- Everything is recorded in `THIRD_PARTY_LICENSES.md` *(several
  packaging/attribution gaps found in the `a8a5a30` review are tracked
  in `future_plan.md`)*.

## 12. Risks

| Risk | Answer |
|---|---|
| A full rewrite is large for one person | The extracted spec, and stages with acceptance conditions |
| Compatibility with arbitrary Python | Checked first (stage B, done) |
| Running documents as Python | The three layers of §5 (remaining gaps tracked in `future_plan.md`) |
| Qt loaded twice in one process | Tested beside PyQt6; wheel infix check must fail closed on all platforms |
| New Qt or Python versions regress | Tried in CI first; versions fixed per release |
| numpy wheels missing for the newest Python | CI detects it; the bundled Python waits |
| Shared mutable state across snapshot workers & COM STA re-entrancy | Keep snapshots and caches immutable or synchronized; guard modal/COM re-entrancy (`knowledge.md` §3.5, §4.1) |
| Release supply chain and version drift | Pin workflow actions and AppImage tools with checksums; validate `CMakeLists.txt`, `pyproject.toml`, and `vcpkg.json` versions on every CI run |
| Signing and distribution work | Automated from stage C |
