# Feusz future plan

Updated 2026-12-23. Work still to do, roughly in order of priority. The
plan is `project_plan.md`; background is in `knowledge.md`.

## 1. Priority corrections (review of `a8a5a30`)

The first review read the code only. A second pass on 2026-12-23 ran the
riskiest claims against the Release build and compared them with the
Veusz 4.2.1 source (method and results in `development_log.md`). So:
- §1.1 holds defects that were **reproduced**. Do these first;
- §1.2 and §1.3 hold the other findings. Unless an item says otherwise,
  it comes from reading the code and has **not been run**: reproduce it
  with a failing test before changing anything;
- §1.4 holds behaviour that is the same in Veusz 4.2.1. It is not a
  porting error; wrong numbers there are corrected one by one (D23);
- §1.5 lists claims that were checked and dropped.

### 1.1 Reproduced defects, in order

1. **Files that crash or hang Feusz.** Each needs only a crafted or
   damaged file, and ends the process.
   - FITS (`tableColumns()` in `readfits.cpp`): a binary table whose
     column is wider than its row (`TFORM1 = '100000000D'` with
     `NAXIS1 = 2`) is read outside the file: access violation. The
     check `offset > rowBytes` comes after the read. A negative
     `NAXIS1` (-5760) makes the header walk go back and loop for ever.
     Validate `NAXISn >= 0`, the row width and the data size (without
     overflow) before reading.
   - NPY (`parseNpy()` in `importplugins.cpp`): the product of `shape`
     overflows. `(4294967296, 4294967296)` passes the length check as 0
     items: access violation on import. Use a checked product. Check
     other readers that multiply shapes the same way.
   - QDP (`pushData2D()` in `importplugins.cpp`): `dg 0 1 1 2 2`, or a
     negative first number, indexes the names with `num - 1`: access
     violation. Refuse a group number below 1.
   - Nesting: 3000 nested lists in a script, 100000 nested braces in a
     label and 3000 nested grids overflow the stack. Limit the depth in
     the script parser, the text parser and the widget tree.
   - `CreateHistogram` with `numbins=10**10` does not return. Limit the
     number of bins.
   - `Axis::fixedTicks()` does not return for a huge offset (step 0.5,
     offset 1e16): `for (double k = first; k <= last; ++k)` cannot
     advance above 2^53. Count with an integer and limit the number of
     ticks. (A small step on a large axis range is already handled.)
2. **`import feusz` crashes when the first drawing is made on a worker
   thread.** `ensureGui()` creates the `QGuiApplication` on whichever
   thread draws first. One `svg()` on a `threading.Thread` ends the
   program with an access violation, every time. If the main thread has
   drawn once before, threads work. Create the application on the main
   thread (at import), or refuse with a clear error on another thread.
   This matters for web servers, Jupyter back ends and thread pools.
3. **A failed expression silently gives an empty dataset.**
   `SetDataExpression(name, expr)` is not linked by default.
   `CommandInterface::SetDataExpression` (and `link2D`) computes the
   values once and discards the log, so a syntax error, an unknown
   dataset or an expression refused by the allow-list all make a static
   empty dataset. There is no exception or warning, and
   `Export(strict=True)` succeeds. Veusz creates the dataset too, but
   writes the reason to the document's log. Return the log as warnings
   (Python: `RuntimeWarning`; loading: `LoadResult::warnings`; GUI:
   refuse, as Veusz' dialog does).
4. **Documents made with the Python API are untrusted, silently.** In
   `feusz.Document()` and `feusz.embed`, the user's own program cannot
   use method calls (`b.mean() + b`), comprehensions or
   `AddCustom('import', 'os', ...)`, and with item 3 gets `[]` without a
   message. This contradicts "programs written for Veusz run unchanged".
   **Decided (D22):** documents made by the API are trusted, because
   the calling program already has all rights. Set this in
   `feusz.Document()` and `feusz.embed`. The decision does not name
   documents read with `Load()`: keep them untrusted, make sure that
   loading into a trusted document does not trust the file, and give
   the caller an explicit way to trust it.
5. **Problems on loading are not reported.**
   - Python `Load()` drops `LoadResult::warnings` (`bindDocument` checks
     only `ok`). A missing linked file loads with no message and no
     datasets.
   - Bytes that are not UTF-8 become U+FFFD without a warning
     (`loadDocumentFile`). Saving then loses the text for good. Report
     the position, or refuse.
6. **Files saved for Veusz hold content Veusz cannot read, silently.**
   `mode = 'stacked-relative'` and `ImportFile(..., blockfolders=True)`
   are written as ordinary commands with no warning; see §1.2 item 4.
   (`auto:<palette>` on a line is handled: `auto` plus a `#feusz:` line.)
7. **Untrusted code: limits that can be passed.** In the evaluator:
   `array([1, 2], 'O')` is accepted, `zeros(3000, dtype='S100000')`
   takes 300 MB, `outer(a=..., b=...)` by keyword and
   `[0] * int64(50000000)` skip the size checks. A `#feusz:` comment in
   a document that is a Python program is run as code. Also a wrong
   refusal: `zeros(n, int)` and `array(b, int)` fail, because `int` is
   wrapped as a function.
8. **Page names are used as paths on export.** A page may be named
   `..\escaped`. With `%PAGENAME%`, exporting to `sub/` then writes
   outside `sub` (seen on Windows). Replace path separators, `:` and
   reserved device names in `exportFileName()`. A widget may also be
   named `..`, which paths cannot reach.
9. **FITS `BLANK` is ignored.** With `BLANK = -32768` and
   `BSCALE = 0.1`, an undefined pixel is plotted as -3276.8. Astropy,
   which Veusz uses, should give NaN for it (from its documentation, not
   run here). `TNULLn` in tables is ignored too; check what Veusz gives
   first.
10. **Python API gaps.** Export refuses WebP, AVIF and also TIFF in this
    build (TIFF needs Qt Image Formats); `svgtextastext=True` and
    `compatlevel=-1` raise `NotImplementedError`; `_repr_png_()` and
    `__version__` are missing; `GetColormap` returns a list;
    `dpi=0` and `dpi=nan` report "Cannot allocate bitmap" instead of a
    wrong value.

The weekly fuzz job cannot find most of item 1. It changes bytes of
`.vsz` files only. Add `.fits`, `.npy`/`.npz`, `.h5`, `.qdp`, CSV and
binary inputs, deep nesting, and runs with a limit on memory.

### 1.2 Overall design and architecture corrections

1. **Security and trust boundary (`project_plan.md` §5).**
   - *Untrusted Python allow-list & resource limits (`src/python/driver.py`):*
     replace the open callable check on `numpy.fft`/`numpy.linalg`
     with explicit per-module symbol allow-lists (`test` is reachable;
     it only runs where `pytest` is installed, which the packages do not
     include, so this is hardening rather than an open escape), with
     size estimates for `tensordot`, `matrix_power` and the like; disallow leading-underscore names
     (`_B_`, `_C_`, `__builtins__`) in `_add_definition` (replacing them
     removes resource guards or breaks the document's own names; no
     escape was found); fail closed
     on keyword-argument size/broadcast checks, normalize positional
     and keyword `dtype` via `np.dtype()` with a byte budget (blocking
     `hasobject`, huge string/subarray dtypes), handle `numpy.integer`
     and `bool` in `_binop`, guard `ast.Subscript`, and enforce
     `_MAX_ELEMENTS` in `evaluate2d` (`xyfunc`/`xyz`), `evaluate_function`,
     `evaluate_grid`, and built-in dataset plugins.
   - *Untrusted command & file-read boundary (`src/core/vszreader.cpp`,
     `src/core/clipboard.cpp`, `src/core/importplugins.cpp`):* file reads by
     untrusted documents (`AddImportPath`, `ImportFile*`,
     `ImportFITSFile`, QDP `@` includes) **stay allowed for local files,
     network paths and devices (D21)**, so add no path checks; the
     readers themselves must be safe on any content (§1.1 item 1); restrict
     `pasteWidgets()`, `pasteDatasets()`, and `runCommandsOnDocument()`
     to context-specific command allow-lists instead of
     `ScriptRunner::Live`; restore a `#feusz:` line only outside string
     literals, once, and only if it parses as one known document command
     with literal arguments. Do this for Python programs too: dropping
     the lines there would lose Feusz-only settings.
   - *Trust UX & persistence (`src/app/mainwindow.cpp`,
     `src/app/preferencesdialog.cpp`, `src/pymodule/`):* hide/disable
     "Add to trusted locations" for PNG-embedded documents; mark
     documents trusted on `saveFile()`; implement bounded, deduplicated
     hash-based trust per §5.3 (or explicitly amend §5.3); check
     `isUnsuitableTrustLocation()` in `Preferences > Security`; use
     case-insensitive + symlink-resolved (`canonicalFilePath()`) checks
     on macOS/Windows; and
     make documents of `feusz.Document` / `feusz.embed` trusted (D22,
     §1.1 item 4).
2. **Concurrency, snapshots and object lifetime (`knowledge.md` §3.5, §4.1).**
   - *Immutable snapshots:* remove shared mutable state from
     `PluginCall` (`src/core/derived.h/.cpp`) by moving plugin
     evaluation caching into per-document `Document::m_evaluations` and
     storing `std::weak_ptr<const Dataset>` in `PluginCall::outputs`;
     synchronize or isolate `Picture`'s `QSvgRenderer` cache
     (`src/render/picture.cpp`, `shapes.cpp`) and `threed/scene.cpp`'s
     `init_fragments_size`.
   - *Python runtime & console concurrency:* synchronize lazy
     `python::initialize()` / `initializeInProcess()` with a mutex or
     `std::call_once` (`src/python/runtime.cpp`); scope `Console::run`
     `sys.stdout`/`sys.stderr` redirection to the console thread (or
     queue to GUI thread) so worker threads cannot touch `QTextEdit`;
     fix `_limits.__enter__()` (`driver.py:428-445`) to check
     cancellation before mutating `_state.deadline` and avoid caching
     cancelled/timed-out `_contexts` in `_add_definition`.
   - *GUI modal & window lifecycle:* rework `runInBackground()`
     (`src/app/backgroundwork.cpp`) so cancelling keeps modality active
     until the worker exits and never risks deleting a stack-allocated
     `QProgressDialog` if `parent` closes during `QEventLoop::exec()`;
     heap-allocate the initial `MainWindow` in `main.cpp` with
     `Qt::WA_DeleteOnClose` (and guard `showing()`/`openInWindow()`
     with `isVisible()`); eliminate raw `Widget*`/`QTableWidgetItem*`
     held across modal dialogs (`mainwindow.cpp:2573`,
     `exportdialog.cpp:466`, `palettedialog.cpp:329`); register
     `qAddPostRoutine` to clear static `QIcon`/`QPixmap`/`QSvgRenderer`
     caches before `QApplication` teardown.
   - *COM STA re-entrancy & wire framing (`src/ole/`, `src/olelink/`):*
     detach `editor` and hold local AddRef'd `site` / `QPointer<EditChannel>`
     guards before outgoing STA COM calls (`SaveObject`, `ShowObject`,
     `emit received`); do not call `readPendingEdits()` in
     `Close(OLECLOSE_NOSAVE)`; serialize `EditMessage::text` as UTF-8
     (or raise `maxEditMessageBytes` to cover UTF-16 64 MiB + 64 MiB
     EMF); verify pipe client PID (`GetNamedPipeClientProcessId`),
     avoid passing `--ole-key` on the command line, and bound pending
     pipe connections and buffer reads.
3. **Python runtime, wheels and build decoupling (`project_plan.md` §4.4, §10).**
   - Validate `FEUSZ_PYTHONHOME` (version/ABI/architecture) before
     `Py_InitializeFromConfig`, omit hardcoded build-host
     `FEUSZ_PYTHON_HOME` when `FEUSZ_BUNDLE_PYTHON=ON`, and add a
     versioned writable user `site-packages` directory to `sys.path`
     (so packaged users can install `iminuit` and other libraries).
   - Decouple `src/render` and `src/pymodule` from `FEUSZ_BUILD_APP`
     in `CMakeLists.txt`, request `Python` `Development.Embed` only
     when building the app or tests, check `find_package(nanobind)`
     before `FetchContent` (pinning `FetchContent` to a commit SHA),
     fix the `LOCATION`-based Qt infix check in
     `src/pymodule/CMakeLists.txt` to fail closed on all platforms,
     bundle `qtimageformats` / `os.add_dll_directory` on Windows, and
     add Linux (`auditwheel`) and macOS (`delocate`) wheel builds.
4. **Format contracts, Veusz dialect and API parity (`project_plan.md` §6, §7.4).**
   - Support WebP and AVIF in `render::exportFormats()` (including
     alpha), ship the Qt Image Formats plugins (TIFF, WebP), and `ExportDialog` dynamically from `QImageWriter`.
   - Complete `Dialect::Veusz` and `feuszOnlyFeatures()` for
     `SettingSpec::feuszChoices`, `auto:<palette>`, `Palette` customs,
     and Feusz-only `LinkedFile` arguments (`blockfolders`,
     `groupfolders`, `splitcolumn`); align `SetToReference` list
     round-trip and `ScriptRunner::finish()` partial-load status.
   - Align `feusz.Document.Export()` with `batch.cpp` (accept
     `svgtextastext=True`, positive `pdfdpi`/`svgdpi`, and `DocColors`
     names; validate `dpi`/`quality`); implement `compatlevel` in
     `feusz.embed.Embedded`, `_repr_png_()` for Jupyter, `numpy.ndarray`
     return from `GetColormap()`, optional `mode=` on `Load`/`Save`,
     `feusz.__version__`, and clear dropped-feature messages for
     `.eps`/`.ps` and `Embedded` methods.
5. **Release process, supply chain and licence compliance (`project_plan.md` §10, §11).**
   - Synchronize versions in `CMakeLists.txt`, `pyproject.toml`, and
     `vcpkg.json` (currently `0.0.2` despite tags `v0.0.3`–`v0.0.4`),
     delete stray git tag `push`, and run `check_version.py` across all
     three files on every CI run (not only on tags).
   - Pin third-party GitHub Actions to commit SHAs, pin and SHA-256
     verify `linuxdeploy` / `linuxdeploy-plugin-qt` / `appimagetool`
     instead of mutable `continuous` URLs in `release.yml`, fix input
     quoting and UBSan flags in `fuzz.yml`, and replace deprecated
     `codesign --deep` with bottom-up signing before notarization.
   - Fix legal/packaging omissions: ensure `bundle_python.py` copies
     from `platlib` as well as `purelib` and check in a built Linux
     and macOS package that CPython's `LICENSE.txt` is there (the script
     copies the whole library folder, where python.org and setup-python
     builds keep it); include `LICENSE` and
     `THIRD_PARTY_LICENSES.md` in the wheel and `src/app/icons/LICENSE-icons`
     in app packages; add `nodes.py`, `toolsplugin.py` and
     `tests/data/selftests/*` to `THIRD_PARTY_LICENSES.md`; restore
     Veusz copyright notices on `scene3d.cpp`, `axis3d.cpp`,
     `plotters3d.cpp`, and `tutorial.cpp`; remove stale `kde_*.svg`
     from the "may be adopted later" line; add missing SPDX headers to
     `CMakeLists.txt` files and `extract_veusz_spec.py`; and include
     Feusz' copyright and third-party license access in `AboutDialog`.

### 1.3 Specific implementation corrections

- **Core (`src/core/`):**
  - *Memory safety & parser limits:* (FITS bounds, QDP `dg` and
    NPY shapes: §1.1) eliminate O(F²×R) reparsing and accept
    `QMetaType::Int` in `fitsHduIndex()`; fix `chopped(1)` UB in
    `parseNpy()` and `NaN` sort UB in `importGnuplot2D()`
    (`importplugins.cpp`); give a negative `offset` in `importBinary()`
    its own message (it is refused now, as "shorter than its array"); cap inflated bytes in `.npz` `zipMembers()`
    and HDF5 `readValues()` (with RAII `H5Treclaim`) and guard cyclic
    HDF5 links + 2D axis validation (`readhdf5.cpp`); reject negative
    shapes (`ImportStringND(shape=(-1, -4))` is accepted, run),
    overflows and deep blank-line recursion in `readND()` /
    `DatasetND` (`simpleread.cpp`, `dataset.cpp`); fix `sliceIndices()`
    overflow and catch `ScriptSyntaxError` in `arrayimport.cpp`; fix
    `floatToDateParts()` `int64_t` overflow and `year == 0` ->
    `days[-1]` OOB read in `dates.cpp`.
  - *Scientific & document correctness:* report `NaN` in `binmanual`
    (it is dropped without a message, run); fix `Document::evaluated()`
    leaving an empty entry when an evaluation throws (it lasts until the
    next change of the document, not for ever);
    reset root widget settings (`/StyleSheet`, `width`, `height`,
    `colorTheme`) in `clearDocument()` and don't leave `fileName` set
    on failed load; reject `"."`/`".."` and empty widget names (`widget.cpp`,
    `operations.cpp`); fix `OperationWidgetMove::apply()` rename-before-detach
    and `OperationFollowLinks::referenceBetween()` climb bound using
    source depth; join deprecated setting conversions into one undo
    step (`commandinterface.cpp`); reject `undo`/`redo`/`clearHistory`/
    `setCompatLevel` during an open batch; handle `FloatChoice` /
    `IntOrAuto` in `Setting::fromUIText()` and `minval`/`maxval` on
    `IntOrAuto`; fix `LinkedFile::saveText()` dropping falsy plugin
    fields with non-falsy defaults (e.g. `errorsin2d=False`, `mult=0.0`)
    and make `g_clipboard` `thread_local`; add `"ImportFileFITS"` to
    `knownCommands()` and forward `shape`/`encoding` in `ImportFileND`;
    fix `DatasetExpression` / `DatasetRange` empty `std::optional`
    dereferences; handle `QVariantMap` in `datasetrename.cpp`
    `variantNames()` and rewrite `../` refs when folder depth changes;
    handle dataset `a` + folder `a/b` collisions in `writeDatasetsHdf5()`
    and NUL chars in HDF5 script/text; fix `readcsv.cpp` leading blanks
    on error-resolved columns, `pastedata.cpp` invalid names,
    `datasetedit.cpp` negative `column` OOB, `binding.cpp` `BoolSwitch`
    / escaped quotes / loop-disabled `bindingOf()`, `preferences.cpp`
    `LongLong` truncation / unbounded `*_History*` map, and `spec.cpp`
    `"groups"` `markFeuszOnly` / `"after": ""`.
- **Render and scientific plotting (`src/render/`):**
  - *Crashes, UB and hangs:* filter non-finite points in 3D
    `LineSegments::getFragments` and `ClipContainer` (preventing `NaN`
    `std::stable_sort` crash); guard `std::isfinite(num)` in
    `formatEngineering()` (`numberformat.cpp:99`); check null `QImage`
    before `constScanLine(0)` in `volume3D` / `surface3D`; validate `gridVals()`
    output size (`plotters3d.cpp`); cap `breakLongLines`,
    add cancellation + degenerate-triangle guard in `BSPBuilder`, and
    cap the histogram's auto bin count (`histo.cpp`). NaN and infinite
    points with a line in point3d (4000 points) and NaN colours in
    volume3d drew without a crash, so check these two under UBSan.
  - *Scientific & plotting accuracy:* (broken axes, 3D log functions,
    `transformFromAxis` and `DateTicks`: §1.4) preserve `NaN`s
    and shorter lengths in `barplot.cpp` `stacked-relative` (Feusz' own
    mode); check cropping in `image.cpp` for the claimed fatal error
    (images off the range, on reversed and on log axes drew normally);
    fix `fit.cpp` bounded `jacobian()`
    one-sided differences, scaled `deltaderiv`, `fitLM` cancellation,
    exact-fit `correl`/`aic`/`bic`, `fitBand()` large-`sigma` tail,
    `outExpr` `_` identifier regex, `fitRange` on function/broken axes,
    and `yserr` `NaN` masking; align `ContourTracer::band()` saddle
    disambiguation and boundary predicate with `lines()`; guard `log`/
    `sqrt` edge cases in `contourLevels()`; replace $O(M^2)$ `joinLines`
    in `implicit.cpp` with hash-indexed $O(M)$, add cancellation,
    respect axis `parr1..parr2` bounds, and cap `quadtree` points; fix
    `palette.cpp` `"nonorthgraph"` -> `isNonOrthGraph`, negative/`NaN`
    fraction clamping, `inverted()` `start`/`end`, and ParaView
    descending `RGBPoints`; support `nonorthpoint` and 2D line/marker-line/
    errorbar colormaps in `colorbar.cpp` (and fix `vertManual`
    direction); propagate `logAxis` and `NaN` filtering across `fit`,
    `boxplot`, `barplot`, `image`, and `vectorfield` auto-ranges; fix
    reversed label-mode axes (`axis.cpp:1049`), multiple linked axes in
    `renderer.cpp` `toLinked`, `RecordingEngine::drawPolygon`
    unclosed 3D seams and `dashOffset`, `DisplayList` transparent-start
    gradients, `widgetsAt()` clip check, `clipLine()` `NaN`/`Inf`,
    `round2delt(0.0, ...)` / `DBL_MAX`, `colormap.cpp` reversed
    `"squared"` and `log` `min == max`, `emfwriter.cpp` raster check
    before `expanded()`, `text.cpp` `\marker{...}` stub, `nonorth.cpp`
    `Ternary/fracsize == 0` & `binding` skip warnings, and latent
    `Mat3`/`Mat4::transpose()` & `PropSmartPtr::operator=`.
- **Python runtime & plugins (`src/python/`):**
  - (`SortTextPlugin` reverse: §1.4) add NULL
    checks after `PySet_New` / `PySequence_Tuple` (`runtime.cpp:170`);
    check `_MAX_LENGTH` before `_substitute` and skip backticks inside
    strings; fix `LANG({...})` in untrusted documents (`ast.Dict`);
    flatten tuple rows in `dataset_plugin`; validate `y`-prefix in
    `datasetValues`; return `NotImplemented` in `Node.__eq__`; register
    `setColorFunctions` unconditionally in `NB_MODULE(_core)` and guard
    post-`_shutdown` `ensureGui()` in `src/pymodule/module.cpp`.
- **GUI and application (`src/app/`):**
  - *Crashes & responsiveness:* catch `feusz::Error` in
    `DataEditor::updateUsages()` (grouped settings such as
    `Color/points`: `resolveWidget()` throws on the path of a settings
    group and never returns null; read closely, not run),
    `PageView::dateAxesAt()` (same call, when the page drawn is older
    than the document), `DataTableModel::commitCells()`,
    `MainWindow::selectTypeAndName()`/`updateSelectMenu()`, and
    `PropertyEditor` `SortTargets`; remove synchronous
    `QFileInfo::exists()` from `RecentFilesButton::fillMenu()` (D15 /
    §4.3) and stop calling `watchFile(false)` from `updateTitle()` on
    every edit; make `CaptureDialog::FileSource` non-blocking /
    threaded so POSIX named pipes (FIFOs) do not hang the UI.
  - *Interaction & portability:* fix `PropertyEditor::sliderEditor()`
    destroying the slider after 1 drag tick and `listEditor()` pushing
    duplicate undo steps; pass `dataScope()` in `PropertyEditor::withDataButton()`;
    fix `PageView::wheelEvent()` prioritizing `d.y()` over `d.x()` and
    cancel active drag cleanly on `showDrawn()`/`setSelectedPath()`;
    stop `ImportDialog` from re-parsing files and wiping HDF5/FITS
    selections on `Document::changed`; fix `ExportDialog` `browse()`
    clobbering path / `.jpeg`/`.tif` suffix, stale `m_currentPage`,
    overwritten `m_pageList`, and hidden `m_embed` when `Also: PNG`;
    reset `QApplication::setPalette(QPalette())` instead of
    `startPalette` in `applyColorScheme()` and improve dark-mode
    contrast; resolve `Ctrl++`/`Ctrl+-` zoom conflict in Data mode and
    macOS `Cmd+H` Replace shortcut; fix locale mismatches in
    `DataCreateDialog::reEdit()` and `CaptureDialog::startCapture()`
    (and timer `int` overflow / `reject()`); fix `DataEditor::clearCells()`
    setting error columns to `0.0` instead of `NaN`; fix
    `HistoDataDialog::reEdit()` clearing stale manual bins; update
    `LineSet`/`FillSet` on palette rename and empty-state buttons in
    `PaletteDialog`; fix `DataBrowser` CSV default path with folder `/`,
    drag-drop in non-folder grouping, multi-select Edit Data, and
    Delete in checkable mode; clean up `TutorialDock` flash/tab buttons
    on close and remove dropped EPS text; allow digits and empty symbol
    lists in `CustomDialog`; skip `offerTutorial()` / update check on
    `--ole-edit` and fix Windows `attachConsole()` clobbering
    redirected `stdout`; check `QSaveFile::write()` returns.
- **OLE, packaging, CI and docs:**
  - Fix `metafileExtent()` signed 32-bit overflow (`plotstorage.cpp:178`),
    `IPersistStorage::Load()` silently replacing an empty stream,
    `CoReleaseServerProcess()` shutdown / `LockServer` `runningServer`
    guard (`nativeserver.cpp`), and `olePlotServerProblem()` quote
    parsing (`oleclipboard.cpp`).
  - Check `feusz_unresolved` and multi-dir `Python_RUNTIME_LIBRARY_DIRS`
    in `FeuszPackaging.cmake`; verify `feusz_ole.exe` in `smoke_test.py`;
    validate `spec/feusz-extensions.json`, `spectexts.cpp` freshness,
    and all Python tools in `ci.yml`; add `.fsz`/`.fszh5` MIME types to
    Linux desktop packaging; clean up temp dirs in `veusz_load_check.py`.
  - Fix `README.md` (corrupted `\x0c` byte in `bin\feusz_ole.exe` on
    line 279, outdated status banner, missing `Network`/`PrintSupport`/
    `Svg` Qt components, missing `src/render` in repo layout, broken
    `plan §` references).

### 1.4 Behaviour inherited from Veusz 4.2.1

Compared with the reference source: Feusz does the same as Veusz here.
Principle 6 (`project_plan.md` §3) says that a document's meaning does
not change, while §9.3 allows no wrong numbers. **Decided (D23):**
wrong numbers are corrected one by one, and each is recorded as a known
difference. Rows without a case that shows a fault need one first. For
each change: a test with the correct numbers, `test_golden`
and `test_render` updated with the reason, and the difference listed for
the migration guide.

| Behaviour | Where (Feusz / Veusz) | Suggestion |
|---|---|---|
| Error bars of a density histogram divide by the number of bins, not of values. 100 values in 2 bins: density 1.0 with errors -7.05/+8.12 | `derived.cpp` / `histo.py:129` | Fix: the numbers are wrong |
| `function3d` on log axes: the steps stay logarithms | `plotters3d.cpp` / `function3d.py` `getGridVals` | Fix: wrong positions |
| `Axis3D::transformFromAxis` gives `exp(v / datascale)` | `axis3d.cpp` / `axis3d.py` | Fix with the row above |
| Text sort plugin ignores Reverse (run: returns a, b, c) | `datasetplugin.py` in both (`dout[::1]`) | Fix in `adapt_veusz_plugins.py`, not by hand |
| Date ticks: sign of `deltamin` | `axisticks.cpp:299` / `axisticks.py:483` | Find a case that shows it first |
| Broken axes: `bisect_left - 1`, positions from all breaks, the added start step | `axis.cpp:834,870` / `axisbroken.py` | No visible fault found: in an xy plot, markers at the axis minimum and at a part's start were drawn. Find a failing case first |
| Fitting: fixed step `1e-5` for the derivatives, without regard to scale | `fit.cpp` / `fitlm.py` | Scale the step; check with parameters of 1e-10 and 1e10 |

### 1.5 Claims checked and dropped

Do not work on these again without new evidence.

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
  a poisoned cache, but §1.1 item 3.

## 2. Near-term verification on real systems and CI

1. **Verify on real systems.**
   - Use the GUI on macOS and Linux. CI runs every test there, but
     offscreen only.
   - Print on a real printer, and exercise the Release build in Office.
   - Check PowerPoint's in-place behaviour, which needs a slide view.
   - Verify the installed macOS and Linux packages. Windows passed the
     installed SVG and bundled Python checks.
2. **First runs of CI jobs that have not run yet.**
   - The weekly fuzz job (`.github/workflows/fuzz.yml`) has not had a
     scheduled run.
   - Check the revised CI jobs on all three hosted runners, including
     failure log collection and package version checks.
   - The Veusz load check with `FDR_example` skipped (its data file is
     not in the repository).
3. **Check the updated interactions on a desktop.**
   - Try dragging binding targets with a mouse on each supported system,
     including Escape and releasing outside the list. The offscreen test
     drives the handle with press, move and release events.
   - Check cancellation while the final file is being committed on a
     slow drive. A write already in progress finishes before export stops.

### Follow-up on the review of 25a513a

- On real Word and PowerPoint installations, check that a refused save
  leaves the editor modified, that the same edit can be retried and that
  a newer edit remains unsaved. The native test uses a stand-in host.
- Check the version reported by each installed package on the next
  release run. The workflow now compares the tag, CMake and wheel
  versions before building and checks the packaged executable afterwards.

## 3. Known differences from Veusz' UI

From the side-by-side check on 2026-12-14. Some may be intended; decide
each one (fix, or record as a deliberate difference).

| # | Where | Difference |
|---|---|---|
| 1 | Properties | A blank strip on the left for grouped settings' arrows. Veusz shows a "+" in the label |
| 2 | Data pane | Type is always "numeric". Veusz shows "1D", "2D", "Expression" and so on |
| 3 | Status bar | No "Opened <file>" message |
| 4 | Preferences | No "Override system locale" option; another tab order; no Plugins tab |
| 5 | Default styles | Formatting in one list, not in tabs |
| 6 | Dialogs | Open at the size of their contents, often smaller than Veusz' (Reload, Custom definitions) |
| 7 | Export | File names with "/" on Windows |
| 8 | Filter | Narrow name column; the boxes are in the name column, not in a Select column |
| 9 | File menu | Export before Print |
| 10 | Insert menu | Widgets in submenus by kind; Veusz has one menu with Shape as a submenu |
| 11 | Shortcuts | Redo Ctrl+Y (Veusz Ctrl+Shift+Z); Copy as Image Ctrl+Shift+C (Ctrl+Alt+C); Rename F2 (none) |
| 12 | Help | Example documents disabled in development builds; Python Diagnostics is Feusz' own |

## 4. Veusz' open issues

`veusz_issues_triage.csv` has the status of each issue (2026-12-23: 63
fixed, 106 resolved, 137 open, 9 open but not verified, 91 not
relevant). Every open issue is listed below.

- **macOS:** #837 (stay open after the last window), #836 (Cmd+W closes
  tool windows), and the unverified #548, #665, #666, #801, #833. Check
  them on a Mac.
- **Need reporters' files or a special setup:** #249, #444, #477.
- **Features, by group.** When choosing, count duplicate requests
  together (for example #403 and #802).

| Group | Open issues |
|---|---|
| Axes and ticks | #128/#495, #350, #544, #561, #686, #791 (probability axis), #352/#549 (polar angle range), #803 |
| Broken axes | #285, #370, #416, #490, #701 |
| Keys | #434, #517, #582 |
| Plot types | #117, #199/#325, #270, #289, #309, #359, #376, #387, #467, #474, #481, #580, #586, #591, #637, #650, #651, #709, #784, #800 |
| Drawing on the page | #45, #81, #106, #183, #337, #448, #500, #576, #624, #698, #726, #805 |
| Text | #66, #175, #222/#792, #273, #460, #506, #716 |
| Data import | #19, #146, #200, #203, #303, #321, #349, #398, #403/#802, #543, #557, #704, #817, #828 |
| Data and analysis | #97, #137, #138, #139, #195, #225, #265, #290, #296, #402, #411, #530, #579, #584, #647, #717, #718, #742/#827 (partly met by folders), #820 |
| Documents and scripting | #85, #167, #169, #193, #343, #346, #384, #392, #397, #515, #588, #668, #678, #776, #777, #778 |
| Export and integration | #274, #287, #560, #612, #631, #681, #825 |
| Plugins | #34, #89, #153, #489, #614, #664, #764 |
| SVG pictures and 3D | #65/#571 (QtSvg), #295, #317, #442 |
| Packaging | #722, #734, #755 (a user's own Python), #831 (signing and notarising) |
| Documentation | #735 |
| Other | #497 (z-order of shared axes), #807 (the fit's X and Y data first among its settings) |

## 5. Stages E–G (from the plan)

- **Signing:** Authenticode, Developer ID and notarisation (#831).
  Secrets in GitHub Environments.
- **Publishing:** the `feusz` wheel on PyPI, tested beside PyQt and
  PySide and without a Qt development setup. Linux: Flatpak, and an APT
  repository or PPA.
- **Release for migration (stage F):** a migration guide, the table of
  supported systems, the known differences from Veusz, distribution
  channels.
- **Documentation:** a Sphinx manual with the API generated, and English
  getting-started material with editable samples. Web site at
  feusz.github.io.
- **Plugins:** a signed static catalogue in `feusz/plugins`, searchable
  and installable from the application. Python plugins first.
- **Icons:** new application, splash and menu icons (low priority). The
  application icon is provisional.
- **Documents in images:** decide SVG, PDF and WebP one by one. Check
  where metadata is lost (image optimisers, pasting into Office).
- **Performance:**
  - measure startup with unreachable recent files (target in the plan,
    §4.3);
  - screen LOD that keeps extremes;
  - finer redraws only after measurements;
  - long-run tests for memory, caches and threads.
- **Veusz' slow start (D15):** find the cause on three systems and
  write a workaround for Veusz users.
- **Later scientific features:** wind roses, streamlines, probability
  axes, importing matplotlib figures, 3D implicit functions, true
  level-by-level adaptive refinement (with a point budget) for implicit
  functions (current `quadtree` mode refines all sign-change cells in
  one flat pass), matplotlib-style norms (symlog, centred, boundaries)
  and shared named colour scales.
- **Data formats:** Parquet, Excel and SQLite, after demand is checked.

## 6. Revisit only if circumstances change

- **Untrusted Python in a separate process.** Accepted risk for now (see
  `knowledge.md`). Revisit if documents from untrusted sources become
  common.
- **Raster limits per export.** The 512 MiB limit is per image, not per
  export.
- **HDF5 saves** can need two new copies of the file on disk.
- **Out of memory in the GUI.** Only the Python module is tested.
- **EMF with translucency** turns the whole page into a 300 dpi bitmap.
  Compositing only the translucent items would keep the rest vector.
- **OLE clipboard:** Word and PowerPoint could not be made to paste an
  editable object by default and also offer PNG and SVG. Re-test if a
  new Office version changes its choice of formats.
