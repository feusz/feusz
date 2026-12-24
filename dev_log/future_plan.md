# Feusz future plan

Updated 2026-12-25. Work still to do, roughly in order of priority. The
next large work is §7 (variables, functions and analysis). The plan is `project_plan.md`; background is in `knowledge.md`.

## 1. Priority corrections (review of `a8a5a30`)

The first review read the code only. A second pass on 2026-12-23 ran the
riskiest claims against the Release build and compared them with the
Veusz 4.2.1 source (method and results in `development_log.md`). So:
- the reproduced defects (§1.1) and the other findings (§1.2, §1.3) are
  corrected;
- §1.4 holds behaviour that is the same in Veusz 4.2.1. It is not a
  porting error; wrong numbers there are corrected one by one (D23);
- §1.5 lists claims that were checked and dropped.

### 1.1 Reproduced defects

The defects found in the second pass are corrected (2026-12-23; see
`development_log.md`). None is left.

### 1.2 Overall design and architecture corrections

All are corrected (2026-12-24; see `development_log.md`), but for what needs
other systems: see §2 and §5 (Signing, Publishing).

### 1.3 Specific implementation corrections

All are corrected (2026-12-24; see `development_log.md`). None is left.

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
| Broken axes: `bisect_left - 1`, positions from all breaks, the added start step | `axis.cpp` / `axisbroken.py` | No visible fault found: in an xy plot, markers at the axis minimum and at a part's start were drawn. Find a failing case first |

Corrected so far (for the migration guide):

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
| Links to files with an option that is false or 0 where its default is not, such as `mult=0.0` of the Gnuplot plugin | The option is not saved, so the default is used when the document is opened | Saved |

### 1.5 Claims checked and dropped

Do not work on these again without new evidence.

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

## 2. Near-term verification on real systems and CI

1. **Verify on real systems.**
   - Use the GUI on macOS and Linux. CI runs every test there, but
     offscreen only.
   - Print on a real printer, and exercise the Release build in Office.
   - Check PowerPoint's in-place behaviour, which needs a slide view.
   - Verify the installed macOS and Linux packages, and that Python's
     licence is in them. Windows passed the
     installed SVG and bundled Python checks.
2. **First runs of CI jobs that have not run yet.**
   - The workflows changed on 2026-12-24: actions pinned to commits, the
     AppImage tools by checksum, `check_version.py`, and the wheel built
     without the application.
   - The weekly fuzz job (`.github/workflows/fuzz.yml`) has not had a
     scheduled run. `fuzz_data.py` has run on Windows only, without
     sanitizers, which may find more.
   - Check the revised CI jobs on all three hosted runners, including
     failure log collection and package version checks.
   - Qt Image Formats: that the CI finds the module on all three systems,
     and that the packages and the wheel hold its TIFF and WebP plugins
     (`smoke_test.py` and the wheel's test check it).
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
  Secrets in GitHub Environments. Sign the macOS bundle from the inside
  out before notarisation, instead of with `codesign --deep`.
- **Publishing:** wheels for Linux (`auditwheel`) and macOS (`delocate`);
  the `feusz` wheel on PyPI, tested beside PyQt and PySide and without a
  Qt development setup. Linux: Flatpak, and an APT repository or PPA.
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

## 7. Variables, functions and analysis (stage H)

The design and the owner's decisions are in `project_plan.md` §7.6 and
D25–D33. Each step can be released alone. For every step:
- tests first, for the core, the commands, the GUI, undo, saving and
  reopening;
- the existing documents (golden, render and Veusz comparison tests) give
  the same results;
- saving as `.vsz` reports what Veusz cannot hold;
- untrusted documents get no new way around the limits of
  `project_plan.md` §5.

### Step 1: foundation

- A graph of what each dataset, definition and operation uses. Compute
  again only what depends on a change, in place of
  `Document::clearEvaluations()`, also in snapshots drawn on worker
  threads.
- Detect parts that depend on themselves. Pass failures on to what
  depends on them.
- One place for the names of all parts: folders, scopes, unique new
  names, renaming in expressions, plugin fields and labels.
- `MainWindow::setDataMode(bool)` becomes a choice among several modes.
  Decide the shortcuts: Ctrl+E switches Plot and Data, and Ctrl+1 is
  already Zoom 1:1.
- A common frame for the new modes: list, editor, preview and uses.

### Step 2: variables

- `SetVariable`; numbers with errors, texts, dates; expressions that use
  datasets, such as `mean(y)`. Definitions cannot use datasets now.
- Decide how errors are carried through expressions (datasets already do
  so) and what is done with errors that are not independent.
- A display format for each variable, used by `%{{ name }}%`.
- Old constants shown as variables; "Other definitions" for the rest.
- The Variables mode.

### Step 3: functions

- `SetFunction` with parameters, domain and template. Old function
  definitions shown as functions or helper functions.
- The function widgets and the implicit function take a registered
  function or an expression typed in, with "Register as function".
- New kinds: (x, y)(u) in 2D and surfaces (x, y, z)(u, v) in 3D.
- `EQ()`: expression to text. Test signs, powers, fractions, nesting,
  names with underscores, and the fallback to the source.
- "Show in plot" and "Insert value".
- The Functions mode.

### Step 4: analysis

- `AddOperation`: name, inputs, settings, outputs, automatic or manual.
  Results of manual operations are saved, with what is needed to know
  that they are out of date after reopening.
- Dataset plugins, filters and histograms shown as operations, made by
  the old commands too.
- Variables as outputs of plugins; a statistics operation.
- Out-of-date marks in lists and labels, and a warning on export.
- The Analysis mode. The dialogs of the Data menu lead to it.

### Step 5: fitting

- A fit operation with the present fitting code: parameters, errors, χ²,
  R² and so on as variables, the fitted function as a function, the
  covariance kept for the bands.
- Confidence and prediction bands drawn by the function plot.
- `SUMMARY()`.
- The fit widget taken out of the Insert menu and toolbar; "Convert to
  analysis" as one undo step, with the same curve, numbers and band.
  `Add('fit')` and its Fit action keep working. Test Veusz documents and
  scripts that use them.

### Step 6: variables in plot settings

- Settings of numbers, distances and colours that take a variable. Decide
  the way it is written, how Properties shows it, and how it goes with
  the binding widget, which already sets settings from data.
- Avoid cycles: a plot setting must not feed back into a calculation.

### Later

- Functions of three running variables, and 3D implicit functions.
- More operations: derivatives, integrals, smoothing, peaks.
