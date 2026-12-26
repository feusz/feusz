# Feusz knowledge

Updated 2026-12-26. This file holds what was learned while building
Feusz:
- facts about Veusz;
- design decisions and how the designs work now;
- pitfalls in building and testing.

The plan is `project_plan.md`; what was built when is in
`development_log.md`.

## 1. Working on Feusz

### 1.1 Rules

- **The spec is the contract.** Widget types, settings, defaults and
  commands come from `spec/veusz-4.2.1.json`, made by
  `tools/spec_extract`. Fix the extractor rather than editing the file.
  Feusz' additions go in `spec/feusz-extensions.json`, and
  `tools/spec_extract/extract_spec_texts.py` is run after editing it.
  Its modifiers:
  - `"after": ""` puts a setting first;
  - `"hide"` hides a Veusz setting in the UI but keeps it in files;
  - `usertext` gives a setting another label.
  When reproducing Veusz behaviour, cite the Veusz source in a comment.
- **Before calling something a porting error, read the Veusz source.**
  Several "wrong" results are the same in Veusz 4.2.1 (list in §7). Correct those with wrong numbers one by one
  and record each as a known difference (D23).
- **Reproduce a review's claim before fixing it.** Also check that the
  settings let the bad value through: many guards that look missing in
  `src/render` are in the setting's limits.
- **Every document change goes through `Document::applyOperation()`**
  (or `CommandInterface`), so that it can be undone and observers hear
  of it. Operations refer to widgets and settings by path.
- **GUI code never keeps a `Widget*` across document changes.** Undo can
  delete widgets; keep paths and resolve them when used.
- **Python value fidelity:** settings keep Python types (int or float,
  tuple or list) through `src/core/pyrepr.h`, so `.vsz` files round-trip
  exactly.
- `src/core` depends on Qt Core only. In `src/python`, include the
  Python and nanobind headers before Qt's, because Qt's `slots` macro
  breaks them.
- Builds are warning-free (`FEUSZ_WARNINGS_AS_ERRORS=ON` in CI). Style is
  `.clang-format`. Files start with an SPDX line *(currently missing on
  several `CMakeLists.txt` files and `extract_veusz_spec.py`; ported
  Veusz files must also retain Veusz' copyright and modification notice
  per GPL-3.0 §5(a))*.
- Private documents are kept in `corpus_private/`, which is git-ignored.

### 1.2 Building on Windows

- `cmake` and `ninja` are on the PATH only inside the Visual Studio
  developer shell. Import `Microsoft.VisualStudio.DevShell.dll` and run
  `Enter-VsDevShell -DevCmdArguments '-arch=x64'` first. Outside it the
  build can silently do nothing and leave old executables.
- For MSVC and Ninja use `tools/ci/msvc-cmake.cmd` for configuration
  and builds. A mismatch between the encoding of CMake's detected
  `/showIncludes` prefix and the compiler's output can silently drop
  header dependencies. The helper selects UTF-8 for both. Start with a
  fresh build tree if dependency data was lost. In a developer prompt,
  `ninja -C build-release -t deps` should list `oleplot.h` for both
  `test_ole.cpp.obj` and `test_native_ole.cpp.obj`.
- `build` is the Debug tree and `build-release` the Release tree.
- In a Debug build, a failed MSVC assertion opens a dialog. Offscreen,
  that dialog is invisible, so a test seems to hang with no modal widget
  shown. Suspect an assertion, such as `std::clamp(x, 0, -1)`.

### 1.3 Tests

- CTest runs 22 targets in the full Windows build. `test_gui_smoke`
  takes about 5 minutes in Debug and 45 seconds in Release on the
  development machine. See `Testing/Qt/<test>.txt` for Qt assertions
  even when the executable writes nothing to stdout.
- `cmake/FeuszTests.cmake` clears Python home overrides for tests.
  On Windows it supplies Qt's DLL directory and redirects each test's
  profile and AppData into the build tree. This includes child processes.
- Run them with `QT_QPA_PLATFORM=offscreen`, and run a single GUI test
  function by name with `QTEST_FUNCTION_TIMEOUT` set.
- `test_golden` compares Feusz with Veusz itself on all of Veusz'
  examples. Regenerate its data with `tools/spec_extract/make_golden.py`
  only when the reference Veusz changes.
- `FEUSZ_TEST_MODE` sends preferences to a test location and turns off
  the update check. `FEUSZ_SMOKE_SCREENSHOT=<file.png>` saves a
  rendering for review.
- `tools/ci/fuzz_data.py` changes the tests' data files and imports them.
  Give a new reader or import option an entry in `SOURCES`, and an
  extreme size or nesting a case in `fixed_cases()`. A function that calls
  itself for nested data needs a limit on depth, and must go through each
  child only once.
- With offscreen Qt on Windows, no fonts are found, so exported text is
  drawn as boxes. Check text output with the `windows` platform.
  Setting `QT_QPA_FONTDIR` changes metrics and breaks `dragLabel`.
- Qt details that tests depend on:
  - Test file drops by sending a drag-enter event before the drop.
    Reordering a list is local to the pressed handle. Send a mouse
    move with the left button held, then release it or press Escape.
  - A dock that is tabified but not in front still reports
    `isVisible()`. Its `visibleRegion()` is empty, so use that to see
    which tab is in front.
  - `QProgressDialog::cancel()` does not emit `canceled()`. Click the
    Cancel button instead.
- On CI, macOS needs generic font names and wider tolerances in
  excerpt comparisons. GCC 15 is stricter than MSVC.

### 1.4 Compatibility patterns

- **Old values converted on reading.** `CommandInterface::Set` converts
  settings that Feusz no longer uses, before the value is set and (by
  design) in the same undo step (`applyOperationJoined` / batch;
  currently outside a batch it still pushes two operations — tracked in
  `future_plan.md`):
  - `convertOldColorSetting`: the old `Color/palette` and
    `paletteInvert`;
  - `withThemePalettesAsAuto`: `auto:theme…` becomes `auto`;
  - `convertOldBindingSetting`: a binding's old `mode`, `dataset` and
    `list`.
  The old settings stay in the spec as hidden, so old files still load.
- **Veusz' own commands keep their meaning.** For example, `Rename` and
  `MoveWidget` do not rewrite links; only GUI operations do
  (`OperationFollowLinks`).
- **Saving for Veusz.** Feusz-only content is reported, or written as
  `#feusz:` comments that Veusz skips. For example, `auto:<palette>` is
  saved as `auto` with a comment line. A choice of
  Feusz' own (`feuszChoices`) is saved as the nearest one of Veusz
  (`valueForVeusz()`; without one, Veusz uses its default), then the
  comment. A new choice needs an entry there. A linked import with an
  argument of Feusz' own (`LinkedFile::feuszArguments()`; add new ones)
  is saved as its values, then the import as a comment, which replaces
  them in Feusz. Dropping the argument instead would give Veusz other
  dataset names. In HDF5 files these values go in the script, because
  the datasets of the file are set last and would replace the link.
  `feuszOnlyFeatures()` reports all of these except `Palette` customs,
  whose colormap Veusz reads. A `#feusz:` line is
  restored only between statements and only if it is one command that
  `classify()` applies, with literal arguments; any other stays a
  comment, because in a Python program it would be run as code. So what a
  save writes in a comment must be one such command per line. Do not
  simply skip the lines in Python programs: their Feusz-only settings
  would be lost.
- Expanding a Veusz setting into several Feusz settings when reading
  breaks `test_golden` round trips, `SETTING()` references (#597) and
  plugins that set the setting again. Hide the setting instead.

- **Nesting is limited**, because scripts, labels and the widget tree
  are handled by recursion (worker threads have small stacks):
  - 200 brackets in a script, Python's own limit;
  - 200 groups in a label. Deeper braces are ignored and their text is
    kept;
  - 100 widgets, counting the axes a graph adds, so that a document that
    can be made can also be loaded again.

## 2. Facts about Veusz 4.2.1

- Undo is limited to 10 steps (`doc.py:217`). `.vsz` is run with `exec`
  (`loader.py:164`). `safe_eval` uses a blacklist. Preferences are read
  with `eval`.
- **Automatic colours:** `auto` takes the theme's k-th colour. k counts
  the plotters that use `auto`, and restarts for each graph
  (`widgets/graph.py:276`, also graph3d and non-orthogonal graphs).
- The colour map of `MarkerFill` has no "none"; its default is `grey`.
  Points are coloured by value only when `Color/points` has a dataset.
- A colour map whose first value is negative is stepped, so discrete
  themes and continuous maps can share one representation.
- Text datasets cannot pick datasets: `names[1]` in an expression gives
  an empty dataset, and there is no function that looks a dataset up by
  name.
- Dataset names may contain anything except backquotes. HDF5 import
  makes names like `/grp/x` when leaf names repeat. `$FILENAME` in the
  import dialog includes the extension.
- #758 (assigning several datasets to several widgets in turn) is in
  4.2.1: `onSettingChangedIteratively`, `vals[i % len(vals)]`.
- Veusz itself cannot export `FDR_example`, because its data file is
  missing from the examples.
- The tutorial and many dialogs come from Qt Designer files, which is
  why their sizes differ from Feusz' dialogs.

- `SetDataExpression` is not linked by default. The values are computed
  once, and a failure leaves an empty static dataset. Veusz writes the
  reason to the document's log; Feusz gives it as a warning.
- The `default` of plugin fields `FieldText` and `FieldCombo` is `None`.
  Only the dialog shows `''` or the first item.

## 3. Designs in use

### 3.1 Data mode and dataset editor (E1–E12, 2026-12-09)

| # | Decision |
|---|---|
| E1 | The dataset editor is part of the main window, not a separate window, and is never shown with the plot |
| E2 | A vertical bar on the far left switches between Plot and Data modes |
| E3 | The Data pane, History and Console are shared by the modes. Changed 2026-12-26: the Data pane is on the left in Data mode and hidden at first in Variables, Functions and Analysis, and the Console is a dock along the bottom |
| E4 | Dataset kinds are shown by an icon plus small marks for origin and state |
| E5 | Copy and paste with Excel and CSV editors; Veusz' `{clipboard}` import |
| E6 | Editing a dataset linked to a file first asks to unlink it |
| E7 | Sheets: folders by default, or tags (a dataset with several tags is on several sheets) |
| E8 | Sorting by one column sorts the shown columns together, in one undo step |
| E9 | Renaming a dataset finds what refers to it and offers to update it |
| E10 | Ctrl+E switches between Plot and the mode used last (changed 2026-12-26). In Data mode, Ctrl+D fills down |
| E11 | References that a rename connects to an existing name are only reported |
| E12 | Copied tables also carry an HTML table |

New in the Data pane switches to Data mode and puts the new dataset's
name into editing in the table header.

**The window (2026-12-26):**
- One toolbar, always as high, refilled for each mode by `fillBar()`
  (`mainwindow_bars.cpp`). An action exists once; the bar, the menus and
  the command search (Ctrl+Shift+P) show the same one.
- "Add to: page / graph" says where curves, equations and results go
  (`targetGraph()`). It is the graph chosen in Plot mode, and stays when
  the mode changes.
- What can be added is one table, `insertGroups()` (`insertgroups.cpp`),
  for the Insert menu and the bar. New kinds of operation go into
  `AnalysisPane::newGroups()`; those not named there are under "More".
- `accentColor()` is Feusz' blue where the system's accent is a grey, as
  a button filled with grey looks disabled.
- `MainWindow::tellKeys()` puts a command's key after its status tip and
  follows changes of either.
- The three modes show the real page (`PartsPane::setPage()`,
  `PageView::setPreview()`). A page view that is covered is not drawn; it
  catches up when it is shown.
- `PageView` sets its own minimum size from the page. A least height for
  it belongs to the widget around it.
- `Operation::commands()` gives what an operation did as script lines.
  What has no exact command is a comment, never a command that does
  something else. A new operation without it is a comment by default.
- The layout saved in the settings has a version (`kLayoutVersion`). Raise
  it when docks or toolbars change, or the old state hides new ones.
- Of panes in one place as tabs, only the one in front has the place's size.
  Those behind may never have been laid out (after `restoreState()`), so their
  `size()` is not to be used.
- Qt's Windows 11 style (6.9) sets the palette of the current row's editor when
  the mouse is over the row, for the editor's `backgroundRole()`. A check box in
  a list needs another role than Button, or its check is white on white.
  Tests on the `offscreen` platform do not show this: it has another style.

Decided for the window, with the reasons. (Three agents gave opinions, and the
owner chose; the plan itself was removed once built, see `git log --
dev_log/UI_plan.md`.)
- **Modes on the left, no ribbon and no tabs on top.** Height is what a plot
  lacks most, a ribbon would double the choice of the mode, and Qt has none.
  Tabs are kept for documents or pages, should there be several.
- **A button always makes the same thing.** It does not take the kind used
  last (but for the axes tool, whose arrow shows the others).
- **New, Duplicate and Delete are over the list** they act on, not on the bar.
  The exception are the new operations of the Analysis mode, asked for after
  the first trial.
- **The bar has what is used often.** Print, full screen, cut, copy, paste,
  rename and palettes are in the menus and where the thing itself is.
- **Shapes and pictures are no annotations.** These tell what the data mean:
  labels, keys and colour bars. `binding` is a rule, not a graph, so it is in
  the Insert menu only.
- **The accent colour** is for what is chosen and for the main action of a
  mode, so that the colours of the plots stand out. States also differ by
  shape or text, not by colour alone.
- **The console is a dock along the bottom**, between the panes, as an entry
  and the plot it changes are looked at together. It never opens by itself;
  a mark on its button tells of errors. An entry is one step to undo, but only
  the document goes back, not Python's variables or files written.
- **No notebook.** The order in which cells ran is a hidden state, the
  opposite of a document that knows what depends on what. Jupyter is served by
  `import feusz`.
- **What is told as a command is exact**, or a comment.
- **Back and Forward** change what is looked at, never the document.

### 3.2 Dataset folders and data scopes (H1–H5, 2026-12-22)

Owner's decisions:
- H-D1: hierarchy and import first;
- H-D2: `/` as the separator;
- H-D3: the import Folder defaults to `$BASENAME`;
- H-D4: the data browser groups by folder by default;
- H-D5: data scopes, which also narrow the dataset choices.

How it works:
- **Folders are virtual**, derived from names. `run1/x` makes a folder
  `run1`. The file format is unchanged, and Veusz sees a dataset named
  `run1/x`.
- **Names** (`src/core/datapath.*`) are canonical:
  - no leading `/`, no empty parts, no `.` or `..`;
  - `/a` and `a` are the same dataset;
  - a dataset `a` and a dataset `a/b` may both exist.
- **References** follow file-system rules: `/` is absolute, anything
  else is relative to the scope, and `..` goes up.
- **Scopes are strict.** A relative name is looked up only inside the
  scope, never in its parents, because silently using the root's `y` for
  a missing `run2/y` would plot wrong data.
- **`dataScope`** is a setting first in the Properties of containers and
  plotters, not of axes, keys or colour bars. Scopes compose down the
  tree: empty means inherit, `/a` is absolute, `b` and `..` are relative
  to the parent. Going above the root finds nothing.
- **Derived datasets** (expressions, filters, histograms) and the Python
  API resolve from the root, so their commands mean the same as in
  Veusz.
- **In expressions**, write names with `/` in backquotes, or use the
  attribute notation `run1.x`. A dataset wins over a folder of the same
  name, so `x.mean()` still works. Reference scans and renames follow
  the dataset prefix of a dotted chain, leaving later attributes intact.
  Names that cannot be written as identifiers need backticks. A
  backtick-quoted reference cannot carry an error suffix like `_serr`.
- **The import dialog** passes the Folder as part of `prefix`, so commands
  and links stay Veusz'. Other options:
  - `blockfolders` (Standard), `groupfolders` (HDF5) and `splitcolumn`
    (CSV) are Feusz' arguments, False by default, and kept in links;
  - several files at once need a variable in the Folder.
- **Renaming** a dataset or folder updates settings, expressions,
  derived datasets and `dataScope`s in one undo step. A name is written
  relative if it is inside the scope, otherwise absolute.
- **Commands:**
  - `GetDatasets(folder, recursive)`, `GetFolders`, `RenameFolder`,
    `MoveDatasets`, `DeleteFolder`;
  - `DatasetReference(name, widget)` gives the name as written in a
    widget's scope (used by plugins);
  - Export as HDF5 writes folders as groups.

### 3.3 Colours (2026-12-22 and 12-23)

The owner reshaped this design several times. The final model:

- **Fixed:** a colour (`red`, `#rrggbb`, `theme3`, a custom name) or
  `auto`, which is Veusz' automatic colour. `auto` uses the theme
  colours, numbered over all plotters in the graph (`AutoColors`). Theme
  colours and named colours are edited in Custom definitions → Colors.
- **Series:** `auto:<palette>`, or `auto:-<palette>` for reversed.
  Plotters that use the same palette share it out in tree order,
  counted per palette, from 0.1 to 0.9 for continuous palettes. A
  plotter can instead be placed by its Series value. Each part (line,
  marker fill, marker line, error bars, bar fills and lines) can use its
  own palette.
- **Points:** the part's `colorMap` with the values of `Color/points`.
  `MarkerLine/colorMap` and `ErrorBarLine/colorMap` are Feusz'.
- **Choosing the mode:** the F, S and P buttons beside each colour
  field. The mode is read from the existing values, so there is no new
  file format. P is detected when `colorMap` is not "none"; for Veusz'
  `MarkerFill` (default `grey`), only when Points has a dataset.
- **Color mapping:** the `Color` group in Properties, always shown under
  a collapsed heading. Its fields:
  - Series value;
  - Point values;
  - Min value, Max value, Value scaling;
  - Hide outside range.
- **The main `color`** of xy, function, fit, histo, nonorthpoint,
  point3d and function3d is hidden but kept in files. Parts still refer
  to it by default.
- **Apply to other parts** copies a colour to the other parts of the
  same widget, for each selected widget. A part in Points mode gets
  "none" when the source has no colour map.
- **Fills (2026-12-26, after LabPlot).** The first row, Type, is Color,
  Gradient or Pattern, and only what that type uses is shown after it. Type is
  no setting: it is read from Veusz' `style` (solid or a pattern) and Feusz'
  `gradient` of solid fills, and sets them in one step. Choosing a type also
  shows a hidden fill. A gradient has two colours and five directions;
  transparent ends come from colours transparent by themselves. The back colour
  is what is between the lines of a pattern, so it is there for patterns only.
- **Transparent colours** (`transparent`, `#rrggbbaa`) stay so in fills, and
  Transparency is added to them (`withTransparency()`); see §7.
- **Palettes** are colour maps only. The categorical `theme:` palettes
  were removed, and old values are converted to `auto`.
  - Edit → Palettes edits them: stops, interpolation in sRGB, OKLab,
    OKLCH or HSV, discrete or continuous, reverse, range.
  - Previews show three colour-vision types and greyscale.
  - Imports read GIMP `.gpl`, ParaView JSON and the library's JSON.
  - The library is `palettes/*.json` in the settings folder.
  - A JSON array of evenly spaced RGB or RGBA samples (channels 0–1)
    imports as an sRGB map. See the matplotlib example in the README.
  - In a document, a palette is a Veusz colormap plus Feusz' custom
    `palette` definition. Renaming a palette updates the settings that
    use it.

### 3.4 Bindings (2026-12-22 and 12-23)

- A `binding` widget, a child of a page, graph or grid, sets one setting
  of many widgets.
- **Settings:**
  - `values`, one field read in this order: a dataset name; a comma
    list (quoted items stay text); a quoted text; a number; an
    identifier as text; a Python expression;
  - `targets`, relative paths whose order matters (reordered by
    dragging);
  - `onShort`: `keep` warns, `cycle` repeats as in #758.
- **Push, not pull.** On each document change, values are written into
  the targets in the same undo step. Saved files, and Veusz, keep the
  values.
- A setting held by two bindings goes to the first. Loops write nothing.
  Both cases show as problems.
- Bound settings are greyed, with "Go to binding" and "Unbind (keep the
  value)". "Bind to dataset…" in the setting menu of several selected
  widgets creates a binding.
- Moving or renaming a target rewrites the paths.
- In the data browser, "Create text dataset of names" makes a list of
  dataset names to bind to dataset settings.
- A binding has no Formatting. When Properties and Formatting are tabs
  of one dock, Properties comes to the front for such widgets, and
  Formatting returns for the next widget that has some, unless the user
  chose a tab in between.

### 3.5 Threads and document lifetime

- Export, printing, fits and page drawing work on document snapshots
  (`Document::snapshot()`) on workers, with `CancelScope`. A snapshot's
  results are adopted only if the data has not changed
  (`adoptEvaluations`).
- `EvaluatorScope` lets a thread use its own expression evaluator.
- One `DocumentSession` owns the document, its command interface and
  every view, dock and dialog bound to it. They are closed in reverse
  order while the document still exists. `noWidgetOutlivesItsDocument`
  tests this.
- Still on the UI thread: the first 150 ms of drawing a page, painting
  on printers (Qt printers are not thread-safe), and fits run from
  Python.
- A worker evaluating Python holds the GIL during each evaluation, so a
  console command waits.
- **The console** runs Python on its own thread, one entry at a time in the
  program. It reaches the document only by `_feusz.call`, which the UI
  thread serves; the document is never touched from the console's thread.
  Stop raises `KeyboardInterrupt` there, or refuses the command that waits.
  It acts at the next Python step, so a long call into C ends first.
- **`import feusz` and threads:** Qt needs its `QGuiApplication` made on
  the main thread. Made on a worker, the process crashed in the first
  drawing (Windows platform) or at exit (offscreen). `ensureGui()`
  therefore refuses to make it on a thread other than Python's main one,
  whichever thread imported feusz. `feusz.init_drawing()` makes it; after
  that any thread may draw. It is not made on import, which would take
  over 300 ms instead of about 40, and would need a display for programs
  that draw nothing. The module does not release the GIL while drawing,
  so threads do not draw in parallel.
- **Rules** (each was broken once; corrected 2026-12-24):
  - Snapshots share datasets with the document, so a dataset is never
    changed once made. What is computed from it is kept by each document
    (`Document::pluginValues()`, evaluations).
  - Python is started once (`std::call_once`), by whichever thread needs
    it first. The console takes over `sys.stdout` only for its own thread
    and command.
  - `QProgressDialog::cancel()` hides the dialog at once.
    `runInBackground()` shows it again and keeps input and closing away
    from the window until the worker has stopped.
  - Keep no `Widget*` or `QTableWidgetItem*` over a modal dialog; look the
    path up again. Clear static icon and picture caches with
    `qAddPostRoutine()`.
  - Every `MainWindow` is on the heap with `Qt::WA_DeleteOnClose`, the first
    one too.

### 3.6 Shared editing and rendering rules (2026-12-23)

- Use `Document::applyBatch` for synchronous edits that own their undo
  step. Exceptions roll back the operations and preserve redo. The
  callback must propagate failures and must not open a nested batch.
  Gestures spanning events still use explicit begin and end calls.
- `render::planExport` resolves destinations before rendering. Keep
  CLI paths literal. Python selects per-page naming for placeholders.
  The dialog chooses the mode and supplies the translated replacement
  for a combined PDF. Only the dialog asks for overwrite confirmation.
- `PlotData::extendRange` ignores nonfinite values and requires positive
  values on logarithmic axes. Veusz 2D combines symmetric and asymmetric
  errors on each side. Point3D visits each error separately. Keep these
  choices explicit when adding plotters.

## 4. Windows Office integration

### 4.1 OLE plots

- ActiveQt failed: Word's site answered `CanInPlaceActivate()` with
  S_FALSE, `DoVerb(SHOW)` failed, and the object stayed blank. A small
  native COM server replaced it (`src/ole`).
- The server is an STA local server registered with
  `CoRegisterClassObject`. It implements `IOleObject`, `IDataObject`,
  `IPersistStorage` and `IViewObject2`.
- Editing starts the normal `feusz.exe`. The two are linked by a local
  socket, not files. Each save sends the picture back
  (`SaveObject`, view and data advise). The editor waits for the host
  to accept the save. A failure leaves the edit available for retry,
  even if the text and picture have not changed. The container still
  controls when it writes its document to disk.
- The storage stream `FeuszDocument` holds a magic number, the size in
  HIMETRIC and the command script. Reading checks the size (64 MiB at
  most) and lengths before allocating. The script is read as commands,
  never run as Python.
- The picture is vector EMF from `render::writeEmf()`. The EMF frame
  and reference device are set to the object's extent; otherwise Word
  adopts the page's physical size on update.
- Registration is a separate, explicit command (`-regserverperuser`).
  Builds never register. Registration must run in the real user's
  session to be visible to Office.
- **Calls to the container can call back.** While `SaveObject()`,
  `ShowObject()` or an advise sink runs, the container may set another
  site, close the plot or let go of it. Hold the object and what is called
  (`ComPtr`), look at the members again afterwards, and take the editor's
  process out of its member first (`closedDuringSave`).
  - `Close(OLECLOSE_NOSAVE)` must not read waiting edits: reading one
    saves it.
  - Messages hold the document as UTF-16, so `maxEditMessageBytes` counts
    its 64 MiB twice.
  - `CoReleaseServerProcess()` returning 0 atomically suspends class
    objects, so a delayed 250 ms retry timer cannot receive new
    activations; both `~PlotObject()` and `LockServer(FALSE)` should
    respect `runningServer`.
- Verified 2026-12-13 in Word and PowerPoint, Debug build: insert,
  edit, save, resize, closing the container first, and saving and
  reopening the `.docx` and `.pptx`.

### 4.2 Clipboard

- Edit > Copy offers the OLE plot (`Embed Source`, `Object Descriptor`)
  before EMF, `image/png` and DIB, so that Ctrl+V in Word and PowerPoint
  embeds an editable plot. Copy as Image offers Office's PNG and SVG.
- Making Ctrl+V embed the OLE plot and also offering PNG and SVG in
  Paste Special could not be done together. This covered:
  - every combination of standard formats tried;
  - the formats Office offers when it copies its own embedded objects;
  - a custom `IDataObject`.
- This is not proven impossible: no public specification fixes Office's
  choice of formats. It holds for the Office version tested
  (16.0.20625). Imitating Office's private formats was rejected as
  fragile.
- Ctrl+V in the GUI and COM's `Paste` choose the same formats, so COM
  can be used to test pasting.
- Clipboard converters must stay alive after Feusz exits.

### 4.3 EMF

- Gradients and translucent paths are composited into a 300 dpi raster.
- Checked in Word and PowerPoint against Feusz' PNG. The mean difference
  was 1.5–4.6 of 255. Word places the picture 2–7 px lower on its page.

## 5. Accepted risks and limits

- **Untrusted Python stays in process** (owner's decision, 2026-12-13).
  - It is protected by the allow-list, a deadline checked at each Python
    call, and size limits of about 4M elements per array or the size of
    the document's data.
  - Work inside one C call and memory beyond the size checks are not
    bounded.
  - Rejected alternatives: a numpy allocator with a byte budget
    (`PyDataMem_SetHandler`), and a worker process with OS limits.
- **How the size checks work (`driver.py`).** Operators, comparisons and
  indexing become calls of guards, and every function of an untrusted
  context is wrapped. A wrapper measures the arguments (`_Measure`),
  resolves dtypes, and estimates the result with the function's entry in
  `_SIZES`, by parameter name; without an entry the arguments are taken
  to be broadcast together. If an estimate fails, the call is refused.
  - A function added to `_SAFE_NUMPY` or `_SAFE_SYMBOLS` whose result can
    be larger than that needs an entry in `_SIZES`; one written in C may
    also need its parameter names in `_PARAMETERS`.
  - Do not call `numpy.shape()` or `asarray()` on a list before it is
    measured: they build the whole array.
- The untrusted allow-list refuses comprehensions and method calls. Code
  that Feusz itself needs to run on document values (for example
  `evaluate_texts` for binding values) is a dedicated function in
  `driver.py`, not a wrapper expression.
- **Distinction between accepted risks and security bugs (review of
  `a8a5a30`):** running untrusted expressions in process (and
  unbounded work inside a single C call) is an accepted risk, whereas
  ways around the size checks,
  decompression bombs, and bounds errors in the data readers are
  unintended bugs, to be fixed. File reads
  by untrusted documents are not among them (next item).
- **Untrusted documents may read any file** (owner's decision D21,
  2026-12-23): local files, network paths and devices, through
  `ImportFile*`, `AddImportPath` and QDP `@`. Veusz documents with
  linked data need this. The accepted risks (from reasoning, not
  tested):
  - on Windows, opening `\\host\share` can send the user's
    credentials to that host;
  - a device or a slow network path can block loading;
  - data from a local file can end up in a document that is then shared.
  Crashes in the readers are not accepted; they are bugs.
- Resource failures are tested on Linux with `RLIMIT_FSIZE` and
  `RLIMIT_AS`. Saves in all four formats keep the earlier file, and
  exports fail cleanly.

## 6. Working with AI agents

- Several agents (Claude, GPT/Codex) were used. A claim from another
  agent's plan was checked against the source before it was adopted.
- Say for each finding whether it was run, read or only suspected. Of
  the static review of `a8a5a30`, several claims proved false or
  inherited from Veusz when run (§7 and §8). Run
  crash and hang cases in a separate process with a time limit.
- Agents' sandboxes may run as another Windows account. Registry
  changes made there (OLE registration) are invisible to the user's
  Office.
- Commits must not contain local absolute paths, user names or the
  private corpus. Check the staged diff before committing.
- Planning notes that are not for the repository (`CLAUDE.md`,
  `docs/plan`, `CL*.md`) are git-ignored.

## 7. Numbers and drawings that differ from Veusz on purpose

Principle 6 (`project_plan.md` §3) says that a document's meaning does not
change, while its §9.3 allows no wrong numbers. **Decided (D23):** Veusz' wrong
numbers are corrected one by one. For each: a case that shows the fault, a test
with the correct numbers, `test_golden` and `test_render` updated with the
reason, and a row here, for the migration guide.

| Behaviour | Veusz 4.2.1 | Feusz |
|---|---|---|
| Error bars of density histograms (`CreateHistogram`, `errors=True`). 100 values in 2 bins of 0.5: density 1.0 | Divided by the number of bins: -7.05/+8.12 | Divided by the number of values, as the density is: -0.14/+0.16 |
| Surfaces of `function3d` (`z=fn(x,y)` and the like) over logarithmic axes | Drawn at the logarithms of the positions | Drawn at the positions |
| `function3d` over axes with a Scale (`datascale`) other than 1, except `x,y,z=fns(t)` | The function gets the numbers on the axis, and is drawn at these times the scale | The function gets the numbers of the data (axis / scale), and covers the axis |
| Boxes of `volume3d` on logarithmic axes with a Scale other than 1 | Misplaced | At their points |
| Reverse of the dataset plugin `Sort Text` | Ignored | Reverses the order |
| Hide of 3D axes | Ignored: the axis is drawn | The axis is not drawn; plots keep their places |
| Fits with Veusz' own fitter (`fitter='lm'`, or without iminuit) whose parameters are far from 1. A decay with a rate of 5e-11 | Wrong values, reported as a good fit | The same fit as in other units |
| Fits limited to the range of an axis (`fitRange`) with a Scale (`datascale`) other than 1 | The scaled numbers on the axis are compared with the data: other points are fitted, or none | The points on the axis are fitted |
| The function with its values (`outExpr`) of a fit: names with `_`; negative values before `**`; data given as an expression | `a_1` is taken as `a`, `_` and `1`; `-1.5**2`; `2.0*xd+1` | `a_1` is replaced; `(-1.5)**2`; `2.0*(xd+1)` |
| Contour fills of a flat area at the lowest level | Empty | Filled |
| Lines with steps under 0.01pt: functions with many steps, contours, implicit curves. A function with 100000 steps over 10cm | Cut at each such step, or not drawn at all | Drawn whole |
| Colours with the scaling `squared` from a high to a low value | All the first colour | The whole colour map |
| Colours with the scaling `log` when all values are equal | Transparent | The first colour |
| Automatic range of a log axis with a fit, bars, boxes, an image, contours or a vector field that have values of 0 or below | From 1e-99 | From the least positive value |
| Automatic range of an axis with a fit whose data have a missing value | The data are left out | The other values |
| Automatic range of an axis to which several axes are linked | From the plots on the last of them | From the plots on all |
| Labels of an axis in the mode `labels` that goes from high to low | None | Shown |
| The name of a dataset within a string of an expression: `len('a x b')` with a dataset `x` | Replaced, so the expression fails | Text |
| Values in the gap of a vertical broken axis | Placed from the top: 5 above 9 | In the gap |
| Cumulative density histograms. 100 values in 2 bins of 0.5 | The densities are added without the bins' widths: 1 and 2 | The integral of the density, which ends at 1: 0.5 and 1 |
| Automatic range of `stacked` and `stacked-area` bars whose datasets have different lengths | Up to the end of the shortest dataset, so later bars may be cut off | All the bars |
| Colour bar of points whose markers' fill has no colour map or is hidden | The fill's map | The map drawn: of the border, the line or the error bars |
| Undefined numbers in FITS tables (`TNULLn`; run with astropy 8.0.3) | Binary tables: the number itself, such as -99. ASCII tables: 0 for integers, NaN for decimals; 0 for an empty integer cell | NaN |
| `ImportFileND()` with `shape` or `encoding`, as the import dialog saves its links | Both are ignored when the document is opened, so the data have another shape | Used |
| Fills with a colour transparent by itself (`transparent`, `#rrggbbaa`) | Transparency takes the place of the colour's own, so at 0 `transparent` is white | See-through; Transparency is added |
| Lines and other parts with such a colour and a Transparency above 0 | The same | Transparency is added |
| Links to files with an option that is false or 0 where its default is not, such as `mult=0.0` of the Gnuplot plugin | The option is not saved, so the default is used when the document is opened | Saved |

## 8. Claims checked and dropped

From the review of `a8a5a30`. Do not work on these again without new evidence.

- `PageView::wheelEvent()`: no fault in the order of the two directions.
- `applyColorScheme()` with the palette the application started with: Qt
  takes it as the system's, which it follows again.
- `volume3D`, `surface3D`: `constScanLine(0)` of an empty image gives no line,
  and none is read. Images off the range, reversed or on log axes are cropped
  without an error. Bindings are only allowed where they are not reported.
  `evaluate_grid()` checks the shape of its result.
- Automatic date axes may start one interval before the tick below the data
  (the sign of `deltamin`, `bestTickFinder()`), as in Veusz: kept so by the
  owner's decision (2026-12-24).
- `RecordingEngine::drawPolygon` does not close the outlines of 3D
  surfaces, to match the SVG of Veusz; its pens have no dash offset.
- `emfwriter.cpp` expands markers before it looks for transparent colours,
  and then looks at the expanded list, so none are missed.
- Negative and NaN colour fractions in `palette.cpp` are handled.
- An error cleared in the data editor becomes 0, "no error", on purpose
  (Veusz #640).
- The returns of `QSaveFile::write()`: `commit()`, which is checked, fails
  after a failed write.
- `columns <= 0` in a key, `aspect <= 0` and `surfacesteps < 2`: the
  settings refuse such values, so the code is not reached. An infinite
  tick label scale is refused as well.
- A colour map with a huge `-stepN`: `AddCustom` refused both forms
  tried. A hatch spacing of 0.00001pt finished normally.
- A UTF-8 byte order mark: such a file loads.
- Defaults in `plugin_field.py`: Veusz' `default` is `None` too for
  `FieldText` and `FieldCombo`. Only its dialog shows `''` or the first
  item.
- A dataset expression that stays empty after its input is defined: not
  a poisoned cache. The expression had failed, which is now reported.
- Blank cells before a header `+-` that comes below the first rows of a CSV
  file are left out of the data on its left. The error bars start at that
  header too, so the two still match; keeping the blanks would move them apart.
- NUL characters in the script of an HDF5 document: it has them escaped.
- NaN and infinite points or colours in 3D plots: no undefined behaviour
  (ASan and UBSan). The colours of lit surfaces cannot overflow: the settings
  limit the lights.
