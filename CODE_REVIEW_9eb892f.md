# Feusz independent code review: commit 9eb892f

Reviewed 2026-12-13 at commit `9eb892f` (after the remediation in `ce0069e`).
This review is separate from `CODE_REVIEW.md`, which covered `33df658`. It does
not repeat findings already fixed there. It reports what remains or is new.

## Summary

The core design holds up. Datasets are immutable and shared with history, and
edits go through reversible operations. Saving is atomic. The renderer emits a
display list that every output and the GUI consume. The trust model for
documents that are Python programs is sound. The C++ document parser survived
240 randomly mutated documents without a crash or a hang. All 16 test targets
pass.

The most important remaining problems are of four kinds:

1. **An untrusted document can hang Feusz.** The expression allow-list stops
   code execution. It does not stop unbounded computation, and evaluation has no
   timeout or cancellation. A downloaded document with one expression freezes
   the GUI on first draw and blocks batch export indefinitely.
2. **Some figures are silently wrong.**
   - Box-plot whiskers are inverted when the data has ties at a quartile.
   - Log color scaling blanks an entire image if any pixel is zero or negative.
   - Histogram datasets can drop the maximum value.

   In each case the export still succeeds.
3. **SVG export and large scatter plots do not scale.** A 100,000-point scatter
   plot takes 49 s to export as SVG, and 1,000,000 points take 491 s. Most of
   that time is spent compiling the same regular expression for every number.
   Each marker also keeps about 3.7 KB in the display list. A 1,000,000-point
   PNG export peaks at 3.9 GB of memory.
4. **Files saved as `.vsz` or `.vszh5` can contain Feusz-only settings.** Veusz
   cannot load them. The README offers `.vszh5` "for exchange".

| # | Severity | Area | Finding | Evidence |
|---|---|---|---|---|
| 1 | High | Reliability, security | Untrusted expressions can hang or exhaust memory, with no way to cancel | Reproduced |
| 2 | High | Scientific | 1.5·IQR box-plot whiskers are inverted when quartiles are tied | Reproduced |
| 3 | High | Scientific, UX | Log color scaling blanks the whole image when any value ≤ 0 | Reproduced |
| 4 | Medium | Scientific | Histogram datasets can drop the maximum value | Reproduced |
| 5 | High | Interoperability | `.vsz` and `.vszh5` saves contain settings Veusz cannot read | Reproduced (Feusz side) |
| 6 | High | Performance | SVG export compiles a regular expression for every number | Measured |
| 7 | Medium | Performance, memory | About 3.7 KB of display-list memory per marker | Measured |
| 8 | Medium | Performance, architecture | Any edit discards every derived-dataset result | Measured |
| 9 | Low | Performance | QDP and Gnuplot importers compile a regex for every line | Code trace |
| 10 | Medium | Architecture | Fitting renders the whole page to find an axis range | Code trace |
| 11 | Low | Architecture | Fit covariance is computed twice and the result is never read | Code trace |
| 12 | Medium | Architecture | Evaluation and rendering run on the UI thread with process-wide state | Code trace |
| 13 | Low | Numerical | One `±inf` value stretches the autoscaled axis to ±10¹⁰⁰ | Reproduced |
| 14 | Low | UX | Every Python-module script prints `QThreadStorage` warnings on exit | Reproduced |
| 15 | Medium | Testing | No sanitizer, fuzz, performance or Veusz-loadability checks | Verified gap |

**Evidence levels.**
- **Reproduced:** observed on this build.
- **Measured:** timed or memory-profiled on this build.
- **Code trace:** follows from the cited code; not run end to end.
- **Inherited:** the code appears to follow Veusz's algorithm, so Veusz probably
  behaves the same way. This does not make the result correct.

## Method and limits

- **Build and platform.** Linux x86-64 Release build. Qt 6.10.2, Python 3.14.4,
  numpy 2.3.5, GCC 15.2. The suite passed with
  `QT_QPA_PLATFORM=offscreen ctest --test-dir build -j8` (16/16, 24.7 s).
- **Paths traced.**
  - Opening a document and deciding whether to trust it (`MainWindow::openFile`,
    `batch.cpp`).
  - The expression sandbox (`src/python/driver.py`).
  - Derived-dataset evaluation and its cache (`Document::evaluated`).
  - Fitting (`fit.cpp`), box plots, histograms (datasets and the plot widget),
    color maps and images.
  - Autoscaling of axes.
  - The display list and the SVG, PDF and PNG writers.
  - Saving files and linked-file paths, sockets and processes.
- **Dynamic checks.**
  - A mutation fuzz of 240 documents derived from `tests/data/golden` and
    `tests/data/selftests`, each run through `feusz --export`.
  - Timing and peak memory (`/usr/bin/time`) of exports with 20k to 1M points.
  - A micro-benchmark of `svgNumber`.
  - Edge-case scripts run through the `feusz` Python module. Rendered PNGs were
    inspected visually.
- **Not done.**
  - No testing on Windows or macOS, so the OLE server, EMF and the packaged
    bundles were not exercised.
  - Veusz itself was not run. "Veusz cannot load" in finding 5 follows from
    Veusz 4.2.1 lacking those settings.
  - `perf` is not permitted on this machine, so the time in finding 6 is
    attributed by benchmark and by turning markers and lines off separately,
    not by sampling.
  - Most of the GUI code (`dataeditor.cpp`, `propertyeditor.cpp`) was only
    spot-checked.

---

## 1. Correctness and reliability

### 1. High · Reproduced · Untrusted documents can hang or exhaust memory, with no way to cancel

`_validate()` (`src/python/driver.py:185-212`) allows only a small set of AST
nodes, names from the allow-list, and calls by name. This blocks code
execution, and the tests cover that (`tests/core/test_python.cpp:475`). The only
check on resource use is syntactic. It rejects `a**b**c`, exponents above 1000
and large shifts. These expressions all pass validation:

```
((9**999)**999)**999      # pow chain: only the right operand is checked
sum(range(10**15))        # range is lazy; sum/max iterate it in C
max(range(10**18))
ones(10**11)              # an 800 GB allocation request
'a'*10**11
```

All rendering and evaluation runs on the calling thread. There is no
`QThread`, `QtConcurrent` or `std::thread` anywhere in `src/`, and no
`PyErr_SetInterrupt` or watchdog. This document is **not trusted**, so it is
evaluated under the allow-list:

```python
SetDataExpression('y', 'max(range(10**18))+arange(3)', linked=True)
... an xy widget plotting y ...
```

`timeout 15 feusz --export out.svg hang.vsz` exited 124, killed after 15 s.
In the GUI, `openFile()` succeeds, the first page draw evaluates the expression,
and the window freezes. The user can only kill the process.

**Impact.** Opening a downloaded file is the scenario the trust model exists
for. A malicious or simply careless document can freeze the application
reliably, and unattended batch exports in CI never finish.

**Recommendation.**
- Do not rely on syntax checks for resource limits.
- Evaluate untrusted expressions with a deadline. Either:
  - Run evaluation in a worker thread and inject `KeyboardInterrupt`
    (`PyThreadState_SetAsyncExc`, or `Py_AddPendingCall` from a watchdog
    thread). Pure-Python loops then stop. numpy kernels finish their current
    call.
  - Or run untrusted evaluation in a subprocess with `RLIMIT_AS` and a
    wall-clock limit. This is the only way to bound memory.
- Make the deadline report through the existing evaluation log
  ("Evaluation exceeded N s"), so the document still opens.
- Keep the syntactic checks as a first line, but also check the left operand of
  `Pow`. Reject `range`/`sum`/`max` over non-constant large bounds only if a
  cheap heuristic is wanted.

---

## 2. Scientific and numerical correctness

### 2. High · Reproduced, inherited · 1.5·IQR box-plot whiskers are inverted when quartiles are tied

`calculateStats()` (`src/render/boxplot.cpp:111-120`) sets the top whisker to
`cleaned[lower_bound(Q3 + 1.5·IQR) - 1]`. That is the largest value strictly
below the fence. If a value equals the fence it is excluded. When IQR = 0,
which is common with integer or Likert-scale data, the fence equals Q3 and the
whisker drops *below the median*.

Data `[0, 1, 1, 1, 1, 2]`: median 1, Q1 = Q3 = 1.

| | Feusz | Tukey |
|---|---|---|
| Bottom whisker | 1 | 1 |
| Top whisker | **0** | 1 |
| Outliers | **0, 1, 1, 1, 1, 2** (every point) | 0, 2 |

The rendered plot shows a whisker drawn from the box down to 0, and markers on
the median itself. The second box in the same plot, with spread-out data, is
correct.

**Recommendation.**
- The top whisker should be the largest value ≤ fence: use `upper_bound` (numpy
  `searchsorted(side='right')`) minus one. The bottom whisker (`lower_bound`) is
  already correct.
- Add the tied case to `test_render`.
- If Veusz compatibility is wanted for old documents, gate the fix on the
  compatibility level rather than keeping the wrong statistics as the default.

### 3. High · Reproduced, inherited · Log color scaling blanks the whole image when any value ≤ 0

`dataValueRange()` (`src/render/image.cpp:46-60`) takes the automatic minimum
over all non-NaN values. `applyScaling()` in log mode
(`src/render/colormap.cpp:192-196`) then computes `1/(log max − log min)`. With
a zero minimum this is `1/inf = 0`. Each fraction becomes `inf·0 = NaN`, and
`colorOfFraction()` maps NaN to transparent.

A 10×10 image with values 1…100 renders correctly. Setting **one** pixel to 0
produces a completely empty graph. The export succeeds without warnings, and
`strict=True` does not catch it, because nothing is reported as skipped.
Detector images and count maps routinely contain zeros.

**Recommendation.**
- In log mode, take the automatic minimum over positive finite values only.
- Draw non-positive pixels transparent, and add a note to the render
  diagnostics. That note should surface in the GUI and in strict export.
- Apply the same rule to the colour bar, so it agrees with the image.

### 4. Medium · Reproduced, likely inherited · Histogram datasets can drop the maximum value

With automatic limits, the bin edges are built as `i·delta + minval`
(`src/core/derived.cpp:101-115`). The last edge can round below `maxval`.
`counts()` then discards the maximum as out of range (`v > edges.back()`). In a
sample of 75 (minval, maxval, bins) combinations, 8 lose the maximum.

```
CreateHistogram on [0.1, 0.4, 0.5, 0.97], 3 bins, Auto limits
Feusz:  [1, 2, 0]  total 3 of 4
numpy:  [1, 2, 1]
```

The log branch has the same issue: `exp(log(maxval))` can be below `maxval`.
The histogram **plot widget** (`src/render/histo.cpp`) uses numpy-style
`linspace` edges and is not affected.

**Recommendation.** Set the first and last edges to `minval` and `maxval`
exactly, as `numpy.linspace` does. Better still, share one edge routine between
`derived.cpp` and `histo.cpp`.

### 13. Low · Reproduced, inherited · One `±inf` value stretches the autoscaled axis to ±10¹⁰⁰

`updateRangeAuto()` (`src/render/plotters.cpp:191-219`) skips NaN but not
infinity, following numpy's `nanmin`/`nanmax`. `axisticks.cpp:107-108` then
clamps the axis to ±10¹⁰⁰. With `y = [inf, 1, 2]` the y axis runs to 10¹⁰⁰,
and the finite data collapses onto the axis line.

**Recommendation.** Ignore non-finite values in automatic ranges. Infinite
points are not drawn anyway.

### Fitting: no defect found, and two notes

- Fitting validates its inputs and outputs well. It checks uncertainties,
  degrees of freedom, finite results and bounds, and leaves settings unchanged
  on failure.
- The 20-iteration limit on Levenberg–Marquardt (`fitLM`, with non-convergence
  treated as failure) was a suspect. I re-implemented the algorithm without the
  limit. Logistic, double-exponential and Gaussian fits from poor starting
  points all converged within 20 accepted steps, or did not converge at all. I
  found no case where the limit rejects a fit that would have converged.
- `FitStatistics` reports standard errors scaled by reduced χ², as lmfit does.
  This is consistent with the confidence bands. The unscaled covariance
  computed by `fitWidget` is never shown (see finding 11).

---

## 3. Performance and resource efficiency

The `xy` widget was exported with default markers and line. RSS is peak
resident memory.

| Points | SVG | PDF | PNG |
|---|---|---|---|
| 20,000 | 9.5 s | — | — |
| 100,000 | **49 s**, 40 MB file, 218 MB RSS | 2.1 s, 233 MB | 1.0 s, 478 MB |
| 1,000,000 | **491 s**, 403 MB file, 1.3 GB RSS | 18 s, 1.3 GB | 7.6 s, **3.9 GB** |

Splitting the 20,000-point case shows where the time goes:

| Variant | SVG | PNG at 200,000 points |
|---|---|---|
| Line only (markers off) | 0.84 s | 0.43 s, 110 MB |
| Markers only (line off) | 9.1 s | 1.7 s, 854 MB |

### 6. High · Measured · SVG export compiles a regular expression for every number

`svgNumber()` (`src/render/svgwriter.cpp:12-20`) trims zeros with
`QString::remove(QRegularExpression(...))`, which builds and compiles a new
PCRE2 pattern on every call. A circle marker writes about 26 numbers. A
stand-alone benchmark of the same function on 200,000 calls gave:

```
fresh regex: 16,630 ns per call    static regex: 698 ns per call  (24×)
```

At 17 µs per number, 20,000 markers take about 9 s, matching the measurement.
SVG is a main publication format. The export dialog blocks the GUI for the whole
time.

**Recommendation.**
- Make the pattern `static const`, or trim the zeros by hand. Do the same at
  `src/render/numberformat.cpp:36-38`.
- `svgPathData()` also builds a `QStringList` of small strings. Appending to one
  reserved `QString` would remove most of the remaining allocation.

### 7. Medium · Measured · About 3.7 KB of display-list memory per marker

`plotMarkers()` (`src/render/markers.cpp:185-211`) adds one `PathItem` per
point. Each `PathItem` holds its own translated `QPainterPath` (heap elements,
plus the vector-path cache Qt adds once it is painted), optional `Fill` and
`Stroke` copies (a `std::variant` of 184 bytes), and per-item owner indices.
Measured: (854 MB − 110 MB) / 200,000 ≈ 3.7 KB per marker. The GUI keeps the
same list for every displayed page. `batch.cpp:218-237` keeps every exported
page's list until the export ends.

**Recommendation.**
- Add a display-list item for a run of markers: one shape, one style, and an
  array of points, with optional per-point colour and scale.
- Painters can stamp a cached path or pixmap. SVG can emit `<symbol>` and
  `<use>`. PDF through `QPainter` can draw the run directly.
- This also shrinks SVG output by about 5–10×.

### 8. Medium · Measured · Any edit discards every derived-dataset result

`Document::evaluated()` (`src/core/document.cpp:399-409`) clears all cached
derived values whenever `m_changeset` has changed. Every operation advances the
changeset, including moving a label. Expressions, dataset plugins, filters and
histograms are therefore recomputed after every edit.

With two expression datasets of 2 million elements:

| Action | Time |
|---|---|
| Export, unchanged document | 0.27 s |
| Move a label (`Set('label1/xPos', …)`), then export | 0.48 s |

Expensive plugins make each property edit in the GUI correspondingly slower.

**Recommendation.** Results of derived datasets depend only on datasets,
customs, trust and linked files. `replaceDatasetEntry`, `replaceCustoms` and
`setTrusted` already clear the cache explicitly. Replace the changeset check
with a data epoch that only those paths advance, and audit for other inputs
(the document file name for relative paths, the compatibility level).

### 9. Low · Code trace · QDP and Gnuplot importers compile a regex for every line

`src/core/importplugins.cpp:125` and `:857` call
`line.split(QRegularExpression("\\s+"))` inside the line loop. That costs
about 17 µs per line, or about 17 s for a million-line file. The main CSV and
text readers already use static patterns.

---

## 4. Architecture and code structure

### 10. Medium · Code trace · Fitting renders the whole page to find an axis range

With `fitRange`, `plottedRange()` (`src/render/fit.cpp:237-251`) calls
`renderPage()` on the fit's page to read one axis's plotted range. Fitting is a
document action, and it depends on the full renderer and every other widget on
the page. The cost is a complete page render, including every derived dataset
(see finding 8). The fit widget is drawn as part of that render, so this is
also a re-entrancy hazard as the renderer grows.

**Recommendation.** Expose axis-range resolution as its own function. The
renderer already resolves axis dependencies before drawing.

### 11. Low · Code trace · Fit covariance is computed twice and the result is never read

- `fitLM()` computes a covariance at the end (`fit.cpp:178-192`), including one
  more pass of finite-difference derivatives. `fitWidget()` ignores it and
  computes another through `covariance()` (`fit.cpp:539`).
- `fitWidget()` returns a `FitReport` with errors and covariance. The only
  caller (`registerWidgetActions`) discards it.

Each Jacobian evaluation calls into Python once per parameter.

**Recommendation.** Remove the unused computations, or show the parameter
uncertainties in the GUI, which users of fits will expect.

### 12. Medium · Code trace · Evaluation and rendering run on the UI thread with process-wide state

- Expression evaluation, plugins, fitting, rendering and export all run
  synchronously on the caller's thread.
- Global state:
  - `setExpressionEvaluator()` / `expressionEvaluator()`
  - `Preferences::instance()`
  - `g_unsafeMode` (`mainwindow.cpp`)
  - `g_runner` (`runtime.cpp`)
  - the `_compiled` and `_contexts` caches in `driver.py`
- `Document` is documented as not thread-safe, and `evaluated()` mutates a
  `mutable` cache from `const` methods. The earlier review noted that large
  page renders hold the UI thread. Finding 1 shows the consequence for
  security.

The large UI classes make this hard to change incrementally:
- `MainWindow`: 2,684 lines
- `DataEditor`: 2,778 lines
- `PageView`: 2,342 lines
- `tests/app/test_gui_smoke.cpp`: 7,492 lines in one file

**Recommendation.**
- Move toward a snapshot-then-render model. `Document` already shares immutable
  datasets, so a snapshot of the widget tree and datasets is cheap.
- Render and evaluate on a worker, keeping one Python worker under the GIL. The
  UI then stays responsive and evaluation can be cancelled.
- Pass the evaluator and preferences explicitly to the render context rather
  than reading globals.

---

## 5. Usability and user experience

- **Finding 3.** A blank image with no message is the worst kind of failure for
  a plotting tool. The render diagnostics behind `strict` should cover
  data-dependent failures such as NaN scaling and empty plots after masking,
  not only skipped widget types.
- **Finding 1.** The GUI cannot interrupt a computation, and there is no
  progress indication for long renders or exports. Even with the worker model of
  finding 12, a "Cancel" path for export and evaluation is needed.

### 14. Low · Reproduced · Every Python-module script prints `QThreadStorage` warnings on exit

Every script that imports `feusz` ends with:

```
QThreadStorage: entry 1 destroyed before end of thread 0x…
QThreadStorage: entry 0 destroyed before end of thread 0x…
```

This is harmless but noisy in CI logs, and users report it as a bug. It
indicates that Qt objects are torn down from the interpreter's exit path in the
wrong order. Shut down the `QCoreApplication` and render resources explicitly
in an `atexit` hook, before interpreter finalization.

---

## 6. Compatibility and interoperability

### 5. High · Reproduced (Feusz side) · `.vsz` and `.vszh5` saves contain settings Veusz cannot read

`settingSaveText()` (`src/core/vszwriter.cpp:34-37`) omits Feusz-only settings
only when they are at their defaults. The file extension is not considered.
Saving a document with a bounded fit as `compat.vsz` and `compat.vszh5` writes
these lines into both files:

```
Set('lowerBounds', {'a': 0.0})
Set('fitter', 'lm')
```

Veusz 4.2.1 has neither setting, and `Set()` on an unknown setting aborts
loading. The same applies to Feusz-only widget types (`spec/feusz-extensions.json`
`newWidgets`).

The README says "Veusz HDF5 (`.vszh5`) for exchange". A user following it gets
a file Veusz cannot open, without being warned.

**Recommendation.** When saving to `.vsz` or `.vszh5`, do one of the following:
- Refuse, listing the Feusz-only features in use.
- Warn, and write those statements in a form Veusz ignores, such as comments
  that Feusz's reader restores.

Add a CI check that loads saved `.vsz` files in Veusz. Veusz can be installed
with pip, and `veusz --export` works headless.

### Positive observations

- Linked data paths are rewritten relative to the save location
  (`linkedfile.cpp:49`, `vszwriter.cpp:203-208`).
- Text, HDF5, export, preference and stylesheet saves all use `QSaveFile`.
- The OLE local server is user-only (`UserAccessOption`) and protected by a
  token.

---

## 7. Testing and quality assurance

### 15. Medium · Verified gap · No sanitizer, fuzz, performance or Veusz-loadability checks

`ci.yml` builds and runs `ctest` on three operating systems, and runs static
checks of the Python tools. Missing:

| Missing check | Would have caught |
|---|---|
| Resource-limit cases in the sandbox tests (they test only escapes) | 1 |
| Statistical edge cases: tied quartiles, zeros under log scaling, the maximum on the last edge | 2, 3, 4 |
| Loading Feusz-saved `.vsz` / `.vszh5` files in Veusz | 5 |
| A performance budget, e.g. 100k-marker SVG in under 5 s and peak RSS under a limit | 6, 7, 8 |
| ASan / UBSan build on Linux | Memory errors in the C++ parser, HDF5 and EMF code |
| Fuzzing of the `.vsz` parser and HDF5 reader | Parser robustness regressions |

On the positive side, the golden comparison against Veusz's own output (89
documents) and the image checks are a strong base. A simple mutation fuzz
(240 documents, 4 seeds) found no crashes or hangs in the parser and renderer,
so a nightly fuzz job is cheap insurance.

**Recommendation.**
- Add a Linux job built with `-fsanitize=address,undefined`.
- Add the fuzz harness as a nightly or scheduled job. Store crashing inputs as
  regression cases.
- Add the specific regression tests listed above.
- Add a small performance test that fails on large regressions rather than
  measuring precisely.

---

## Suggested order of work

1. **Finding 6.** A one-line fix (static regex) with a 10–24× faster SVG
   export.
2. **Findings 2, 3 and 4.** Small, local changes that fix silently wrong
   figures. Add a regression test for each.
3. **Finding 5.** Warn or refuse when Feusz-only features are saved in Veusz
   formats, and add the Veusz-load check to CI.
4. **Finding 1.** Add an evaluation deadline for untrusted documents. Start
   with a watchdog that interrupts Python, then consider a subprocess for memory
   limits.
5. **Finding 8.** Use a data epoch for derived-dataset caching.
6. **Finding 7.** Add a marker-run display-list item.
7. **Findings 10–12 and 15.** Decouple fitting from rendering, move evaluation
   and rendering off the UI thread with cancellation, and add sanitizer, fuzz
   and performance jobs to CI.

## Reproduction notes

Everything below ran on the build at `9eb892f` with `QT_QPA_PLATFORM=offscreen`.
Python scripts add `build/python` to `sys.path`.

- **Hang (1).** A `.vsz` file containing
  `SetDataExpression('y','max(range(10**18))+arange(3)',linked=True)` and an xy
  widget plotting it. Run `timeout 15 feusz --export out.svg hang.vsz`; it
  exits with 124.
- **Validator acceptance (1).** Run `_validate()` from `driver.py` on the
  expressions listed in finding 1. All are accepted. `9**9**9` and
  `x.__class__` are rejected.
- **Box plot (2).** Plot `d.SetData('a',[0,1,1,1,1,2])` with a `boxplot` widget
  and export a PNG.
- **Log image (3).** `SetData2D` of `i*10+j+1` on a 10×10 grid, `image`
  widget with `colorScaling='log'`. Set `[0][0] = 0` and export a PNG.
- **Histogram (4).**
  `CreateHistogram('v','h','hv',binparams=(3,'Auto','Auto',False))` on
  `[0.1,0.4,0.5,0.97]`.
- **Saving in Veusz formats (5).** Add a fit with `fitter='lm'` and
  `lowerBounds={'a':0.0}`, then `Save('compat.vsz')` and
  `Save('compat.vszh5')`. Search both files for `lowerBounds`.
- **Performance (6–8).** Documents with
  `SetDataExpression('x','arange(N)*1.0')` and `'sin(x/1000.)'`, timed with
  `/usr/bin/time -f '%e s %M kB' feusz --export out.{svg,pdf,png}`. The
  marker and line variants used `Set('marker','none')` and
  `Set('PlotLine/hide',True)`.
- **Infinite value in autorange (13).** `SetData('y',[inf,1,2])`, export an
  SVG, and read the tick labels.
