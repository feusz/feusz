# Feusz independent code review

Reviewed 2026-12-13 at commit `33df658`. This is a review of the integrated project, including the HDF5 changes. The original findings and line numbers below describe that revision.

## Remediation and verification · 2026-12-13

The working tree contains the following changes since the review.

| Findings | Change | Verification |
|---|---|---|
| 1–3 | Preserve round-trip numeric precision, empty datasets and names requiring quoting. Python loads into a fresh document and replaces the active one only on success. | Python round trips including adjacent doubles, failed load and root reset, core and HDF5 suites |
| 4–7 | Use absolute fractional uncertainties and inverse-variance R². Filter on the independent variable, check sample counts after masking and reject invalid solver results before changing settings. | Analytic Python fit cases and render tests |
| 8 | Normalize reversed image coordinates and orient the corresponding pixels during resampling. | Reversed nonlinear and smoothed image checks |
| 9 | Report missing XY inputs with widget paths. Surface skipped plots in exports and offer strict failure in batch and Python. | Missing-series exports and SVG stroke check |
| 10, 15 | Stage bulk edits by dataset and translate visible rows to source rows during paste. | GUI editor tests including filtered paste. Retained memory has not been profiled. |
| 11 | Normalize by binned weight before accumulating histogram fractions. | Weighted fraction and cumulative cases |
| 12 | Account for history incrementally and check preserved definitions without copying all datasets per command. | One local run creating 2,000 datasets took 0.0104 s compared with 0.895 s in the review. This is illustrative timing. |
| 13 | Check raster dimensions and allocations, propagate failures, read doubles directly and stage HDF5 saves on the destination volume. | Render and HDF5 suites. The 512 MiB raster limit applies per image. Staging and atomic replacement can require two new file copies on disk. |
| 14 | Composite gradients and translucent paths at 300 dpi for EMF. | Checked the encoded blended pixels. Native Office playback remains unverified. |
| 16 | Use event-driven capture startup and cancellable host waits. Keep edits dirty until acknowledged and avoid redundant page refreshes. | Offscreen GUI tests with local sockets. Large page rendering can still occupy the UI thread. |
| 17 | Scope active Python context per thread, retain the GIL while drawing and close document-bound tools before replacing the document. | Python and GUI suites. Shared document access across threads remains unsupported. |
| 18 | Add numerical and image checks, enforce full-build fixture counts and per-document tolerances, and inspect a packaged SVG for the series stroke. | Ran the new SVG check against the local executable. Installed bundles still need release testing. |

On Linux with Qt 6.10.2, all 16 CTest targets passed in 22.18 s using
`QT_QPA_PLATFORM=offscreen ctest --test-dir build -j4 --timeout 90 --output-on-failure`.
The comparison covered 89 documents, matching 60,907 of 61,039 reference
units with 12 unmatched Feusz units. Existing fixture exceptions remain.
The Windows OLE and optional PyQt coexistence cases were skipped.
Independent Veusz loading, native Windows and macOS testing, and injected
resource exhaustion remain outstanding validation work.

## Original decision at 33df658

**Prioritize data preservation and scientific correctness before recommending Feusz for publication workflows.** I could save two different measurements and read them back as the same value, obtain a high R² for a constant fit, and remove intermediate image bands by reversing an axis. All 16 test targets passed on the same build.

The first fixes should protect the original measurements and the user's current document. Next, correct fit validation and image mapping, then make incomplete exports observable. Those defects can produce credible-looking files without an obvious failure.

| Priority | Findings | Primary consequence |
|---|---|---|
| High | 1–3 | Lost measurements, datasets, or unsaved work |
| High | 4–8 | Incorrect statistical results or misleading figures |
| High | 9–10 | Incomplete exports and excessive memory during ordinary edits |
| Medium | 11–16 | Ambiguous numerical conventions, format differences, performance and GUI reliability |
| Medium | 17–18 | Architectural coupling and gaps in regression detection |

**Evidence.** Reproduced means observed on this build. Code trace means the behavior follows from the cited implementation without a full end-to-end test. Risk identifies a failure condition or design limitation whose impact was not measured. Source locations refer to the reviewed commit.

## Scope and execution paths

| Path | What was traced |
|---|---|
| Documents | GUI open, Python Load, script parsing, command dispatch, operations, history, datasets, linked reloads, text and HDF5 persistence |
| Computation | Static and derived datasets, evaluation cache, Python callbacks, fitting, error propagation, histogram binning and normalization |
| Drawing | Widget traversal, axis dependencies, XY and image mapping, 3D points, volume filtering and BSP ordering, display lists, picking and export |
| User workflows | Document replacement, editing and pasting, filters, capture, export options, copy and Office editing |
| Delivery | CMake options, Python bindings, CI, package smoke tests, golden documents and drawing comparisons |

The core owns the widget tree and immutable dataset values. Commands generally become reversible operations. A changeset invalidates evaluated data. The renderer resolves axis dependencies, then emits a display list and separate interaction and diagnostic information. The GUI, batch tool, Python module and Office integration consume different subsets of that result. This separation makes headless testing practical. The most consequential defects occur when one layer assumes another has validated data, preserved precision or surfaced a warning.

### Method and limits

- Linux x86-64, Release, GCC 15.2, Qt 6.10.2, Python and HDF5 enabled. Ninja reported the existing build up to date. No clean rebuild or sanitizer run.
- `QT_QPA_PLATFORM=offscreen ctest --test-dir build -j4 --timeout 90 --output-on-failure` passed 16/16 in 26.18 seconds. Local sockets were enabled for the GUI and edit-link tests.
- Ran the verbose Veusz comparison separately. It compared 89 documents, matching 60,907 of 61,039 reference drawing units with 12 unmatched Feusz units. The five named 3D cases covered errors, functions, points, surfaces and volumes. The surface matched 10,981 of 10,983 units. Counts measure drawing commands, not pixel equality or numerical validity.
- Used temporary files, the built Python extension, the batch executable and decoded PNG pixels from SVG for independent checks. Timings below are illustrative single runs.
- This was a project-wide, risk-based review. It did not verify every line, external plugin, translated dialog, printer, packaged installer, macOS or Windows UI, live Office host, or the behavior of an independently installed Veusz. No claim of exhaustive correctness or interoperability is implied.

## Correctness and reliability

### 1. High · Reproduced · Saving can erase significant digits

**Locations** — `src/core/dataset.cpp:15–22,79–89,187–221,248`, `src/core/vszwriter.cpp:113–145,198–206`, `src/render/excerpt.cpp:349`, `src/app/exportdialog.cpp:467`, `src/app/mainwindow.cpp:1542`.

The numeric serializer uses bare `%e`, giving six digits after the decimal point. A first save is already lossy. Measurements of 10,000,000 and 10,000,001 became indistinguishable. Error columns, 2D axis coordinates, nD values, embedded PNG documents, editable Office content and copies made through the excerpt script share this path. The original rendered picture may look correct while its editable data has changed.

| Input | After .fsz | After native .fszh5 and .vszh5 1D storage |
|---|---|---|
| 10000000, 10000001, 1.23456789123456 | 10000000, 10000000, 1.234568 | All three unchanged |

An HDF5 extension alone does not guarantee binary storage. After tagging the value 10000001 with `lab/a`, even an `.fszh5` round trip produced 10000000. The slash forces the tagged dataset into the script. The Veusz nD fallback also uses the text serializer.

**Fix and test.** Use locale-independent shortest round-trip formatting or `max_digits10` for persistent numeric data. Keep display rounding separate. Compare reloaded doubles directly with original values across text, HDF5 fallbacks and embedded documents. Include adjacent representable doubles, nonfinite values and very small error bars.

### 2. High · Reproduced · Text documents lose empty datasets and rename some others

**Locations** — `src/core/dataset.cpp:25–27,69–94`, `src/core/simpleread.cpp:201–263,730–816`.

Saving an empty numeric dataset named `empty` and reopening the file produced an empty dataset list. A dataset named <code>a/&#96;b</code> reappeared as `a/`. The writer surrounds unusual names with backticks and sends the result through the import descriptor grammar. A literal backtick ends the name. An empty import has no value from which to construct a data column. Expressions, tags and widgets still point at the original name.

**Fix and test.** Use a literal `SetData` representation for empty arrays and names the descriptor cannot express. Assert exact names, lengths, tags and downstream expression results after reload. Include collisions with an existing shortened name.

### 3. High · Reproduced · Python Load mixes documents and destroys the old one on failure

**Locations** — `src/python/runtime.cpp:991–1001`, `src/core/vszreader.cpp:1174–1185,1250–1257,1412–1419,1450–1465`, `src/app/mainwindow.cpp:1405–1445`.

The GUI loads a candidate document. Python resets its runner and loads into its current document. The clearing helper removes children, datasets, customs and preserved statements but leaves root settings. Loading a default-width HDF5 file into a document set to 31 cm retained 31 cm. Opening the same file in a fresh object yielded 15 cm. A second probe loaded a file with a valid page command followed by an invalid setting. Load raised an error, then the old dataset list and pages were gone.

**Fix and test.** Construct a fresh document and runner, complete the entire load including HDF5 data and tags, then publish both together. On failure retain the prior runner, filename, root settings, history and data. Check both successful and failed replacements of a nonempty document, including stylesheet settings and a failed linked import.

## Scientific and numerical correctness

### 4. High · Reproduced · Relative errors give negative observations extreme weights

**Locations** — `src/render/fit.cpp:281–303,364–375,703–719`.

With observations `[-10, 10, 20]`, relative error 0.1 and no supplied errors, FitStatistics returned weights `[100000000, 1, 0.5]`. The floor is applied to signed `y * err`. Equal magnitudes therefore differ by a factor of 10¹⁶ in their contribution to the squared objective. Separately, explicit errors `[1, 0, 1]` returned an infinite weight. Action failed later while storing an infinite chi-square.

**Fix and test.** Compute relative uncertainty from magnitude, define a documented policy near zero, and reject or explicitly mask invalid uncertainties before either solver or statistics sees them. Verify sign symmetry and diagnostics for zero uncertainty.

### 5. High · Reproduced · Weighted R² can show 0.956 for a constant model

**Locations** — `src/render/fit.cpp:706–724`, `src/pymodule/module.cpp:130–185`.

For `x=[0,1,2]`, `y=[0,10,10]`, symmetric errors `[1,10,10]`, and model `a+0*x`, LM found `a≈0.19607` and reported R² ≈ 0.95610. This model is the weighted constant baseline itself. It explains essentially none of the variation relative to that baseline. The code computes an arithmetic mean and then uses weighted squared deviations from it.

**Fix and test.** For weighted R² use the mean weighted by inverse variance in the denominator. Alternatively expose a separately named unweighted metric computed consistently. Document behavior for a constant response. Require an intercept-only fit to yield approximately zero R² on nonconstant data with unequal errors.

### 6. High · Reproduced · Filtering can leave an underdetermined fit that is still committed

**Locations** — `src/render/fit.cpp:137–171,364–375,549–572,613,775`.

With two free parameters and `y=[1, NaN, NaN]`, the initial sample-count check passed. The finite mask left one point. FitStatistics reported `nfree=-1`. The fit action returned normally and wrote `dof=-1` and chi-square ≈ 100. The count is checked before masking. The solver records failed convergence, but the action commits parameters and diagnostics regardless and its registered callback discards the report. Python statistics also divide by at least one while the widget uses a sentinel for nonpositive degrees of freedom.

**Fix and test.** Validate effective sample count after every mask. Distinguish an exactly determined fit from one with estimable uncertainty. Reject invalid results before constructing operations. Expose nonconvergence and require explicit acceptance of partial results. Test singular models, exhausted iterations and both available fitters. Verify unsuccessful fits leave the old settings and undo stack intact.

### 7. High · Reproduced · Fitting x as a function of y filters the wrong coordinate

**Locations** — `src/render/fit.cpp:274–281,308–334`.

For variable `y`, the dataset lookup already swaps the inputs so that `xvals` holds the independent variable. The mask switches again. With `x=[100,110,120,130,140]`, `y=[0,1,2,3,4]`, model `a+b*y` and fit limits 1 through 3, three points qualify. Feusz reported no degrees of freedom. Overlapping ranges can silently choose a different subset.

**Fix and test.** Name the arrays by role and always filter the independent values. Normalize reversed plotted limits. Test explicit bounds and the plotted-range option in both orientations. The code describes a Veusz convention here, so document any legacy mode explicitly.

### 8. High · Reproduced · Reversed axes corrupt resampled image colors

**Locations** — `src/render/image.cpp:75–115,122–148,270–317`, `tests/render/test_render.cpp:2872–2919`.

I exported an image with one row `[0,1,2,3]`, x edges `[1,10,100,1000,10000]`, y edges `[0,1]`, grey color map, logarithmic x and `resample-pixels`. I decoded the embedded 371 × 372 PNG from the SVG and sampled the centers of four equal log intervals.

| Axis | Expected grey levels | Observed |
|---|---|---|
| 1 to 10000 | 0, 85, 170, 255 | 0, 85, 170, 255 |
| 10000 to 1 | 255, 170, 85, 0 | 0, 0, 0, 255 |

Cropping accounts for either direction, but the sampler advances through x edges as if ascending and y edges in one fixed direction. Taking minimum and maximum output coordinates loses orientation. Smooth resampling shares the helper.

**Fix and test.** Normalize each edge array and reverse the corresponding image dimension together, or implement direction-aware lookup. Check both axes, irregular edges, both resampling modes and partially cropped views against known cell colors.

### 9. High · Reproduced · A missing series can produce a successful batch export

**Locations** — `src/render/xyplot.cpp:735–742`, `src/render/renderer.cpp:70–78,107–150`, `src/render/renderer.h:40–52`, `src/app/batch.cpp:196–237`, `src/app/exportdialog.cpp:481–490`, `src/pymodule/module.cpp:68`.

A document containing a graph and an XY plot referring to `absent_x` and `absent_y` produced a 7,271-byte SVG with exit code zero and empty stdout and stderr. Axes alone can satisfy a file-size smoke check. The renderer can collect skipped types, but the export paths extract only the display list. Some empty or unresolved data paths also lack a specific diagnostic.

**Fix and test.** Carry structured diagnostics with widget path, dataset and reason through rendering and export. Distinguish intentionally hidden or empty data from unresolved inputs. Show warnings in the GUI, expose them in Python and provide a strict batch mode that fails before publishing incomplete output. Test a two-series plot with only one missing series.

## Performance and resource efficiency

### 10. High · Code trace · A single paste can retain thousands of full dataset copies

**Locations** — `src/app/dataeditor.cpp:124–129,302–315,1830–1865,2604–2632`, `src/core/datasetedit.cpp:72–76,255–270,456–468`, `src/core/operations.h:229–240`, `src/core/document.cpp:136–141,365–374`.

Pasting into existing cells calls the normal single-cell editor per value. Each numeric edit copies the column vectors, and its operation retains old and new dataset references. A batch groups the operations for undo but retains every intermediate dataset. Trimming occurs after construction and always keeps the newest step.

Changing 1,000 cells in a 100,000-row single-double column can retain about 800 MB of intermediate numeric storage alone. This is a size estimate, not a measured peak. Error columns make it larger. The default 256 MiB undo budget cannot prevent that peak.

**Fix and test.** Stage edits per dataset, validate them once and commit one replacement per dataset. Keep the before and after versions only. Instrument retained bytes and peak memory for paste, fill, replace and undo. Verify one undo restores the original data and tags.

### 11. Medium · Code trace · Weighted histogram fractions depend on the units of the weights

**Locations** — `src/render/histo.cpp:265–271,325–371,382–415`.

The histogram accumulates weights and then divides fraction modes by the number of data items. Two in-range samples weighted 10 each give a cumulative endpoint of 10. Multiplying all weights by a constant changes the reported fraction. Density separately divides by the total without checking for zero, for example when every sample is outside the selected bins.

**Fix and test.** Define whether the denominator includes all valid samples or only in-range samples. Normalize weighted fractions by the corresponding weight sum, or explicitly label this as weight per observation. Handle zero totals and signed weights. Test invariance under uniform weight scaling and the area of a density over unequal bins.

### 12. Medium · Measured trend · Repeated dataset creation scales approximately quadratically

**Locations** — `src/core/document.cpp:135–155,332–375`, `src/core/vszreader.cpp:1396–1409`.

Creating fresh Python documents and issuing one `SetData('x'+str(i), [1.0])` per dataset took 0.012, 0.052, 0.226 and 0.895 seconds for 250, 500, 1,000 and 2,000 datasets respectively. Doubling the count roughly quadrupled elapsed time. The timing includes Python dispatch. Code inspection identifies a contributor rather than proving exclusive attribution. Every edit rebuilds the set of current datasets and walks history. Loading scripts pays for undo history that is cleared on completion.

**Fix and test.** Profile the workload, maintain incremental ownership and byte counters, and use a transactional load path that avoids constructing disposable undo history. Benchmark many small datasets separately from a few large arrays.

### 13. Medium · Risk · Intermediate image allocations and HDF5 reads bypass output limits

**Locations** — `src/render/image.cpp:128–145,159–166,260–307`, `src/render/export.cpp:24–40`, `src/core/readhdf5.cpp:173–207,632–636,665–674`, `src/core/writehdf5.cpp:159–186`.

The 512 MiB bitmap limit applies to the final page raster. Color mapping and nonlinear resampling allocate separate images before that check and write through scan lines without checking for allocation failure. Even vector output can use those intermediate images. The HDF5 reader allocates a raw buffer, copies it to converted values and may copy again into rows. The writer stages a whole extra file in the system temporary directory. A large document may exhaust temporary storage despite adequate space at the destination.

**Fix and test.** Check dimensions and allocations at every raster boundary, propagate a useful failure and avoid publishing a blank image. Read numeric arrays directly into final storage or bounded slabs. Measure peak memory and temporary disk demand, including failed saves. Use injected allocation failures for deterministic tests.

## Usability, compatibility and interoperability

### 14. Medium · Code trace · EMF changes the meaning of transparent and gradient fills

**Locations** — `src/render/emfwriter.cpp:113–117,172–199,218–236,269–282`, `src/render/painter.cpp:53–67`, `src/render/svgwriter.cpp:101–139`, `src/app/mainwindow.cpp:1536–1542,2164–2165`.

EMF path handling checks whether alpha is nonzero, then creates solid RGB brushes and pens. It does not use gradient stops. Raster images have a separate alpha path. A translucent uncertainty envelope can cover points in Office even when the screen and SVG show the points through it. This is a backend difference inferred from code, without a Windows host test.

**Fix and test.** Provide an explicit compositing or raster fallback for unsupported groups, or warn about fidelity loss. Render a confidence band over markers and a gradient through the Windows playback path and compare sampled colors against the Qt reference.

### 15. Medium · Code trace · A filtered spreadsheet can paste into hidden rows

**Locations** — `src/app/dataeditor.cpp:1849–1865,1995–2022,2052–2067,2593–2601`.

The row filter hides view rows. Multi-row paste advances by physical model row from the current index. When rows 1 and 3 are visible and 2 is hidden, a two-line paste starting at 1 changes rows 1 and 2. Find and replace explicitly skip hidden rows. The conflicting policies make an edit hard to inspect.

**Fix and test.** Define filtered editing consistently. Either map values to visible rows or prompt before modifying hidden rows. Test rectangular pastes, selected ranges and undo after clearing the filter.

### 16. Medium · Code trace · Synchronous waits can freeze the editing window

**Locations** — `src/app/capturedialog.cpp:62,95–101`, `src/app/mainwindow.cpp:1474–1482,1540–1545`, `src/app/pageview.cpp:60–65,187–208`, `src/core/preferences.cpp:54`.

Capture waits up to 10 seconds for connection or startup. An embedded plot save can wait 60 seconds for its host on the GUI thread. The default page policy also rebuilds synchronously on document change, and assigning the same page path can trigger a refresh during selection. These are upper bounds and code paths, not observed stall durations.

**Fix and test.** Use asynchronous socket and process completion with cancellation, keep the edited document dirty until acknowledgement, and coalesce redundant refreshes. Measure responsiveness using a delayed host and a large 3D page. Verify selection changes with unchanged content avoid rebuilding geometry.

## Architecture and quality assurance

### 17. Medium · Risk · Lifetime and execution context are spread across global and UI state

**Locations** — `src/python/runtime.cpp:36,200–206,554–558,760–764,1039–1043,1142–1146`, `src/core/document.cpp:392–421`, `src/app/mainwindow.cpp:1110–1150`.

Python callbacks use process-global active runner and evaluation-document pointers. Some scopes restore previous values, while the script entry resets the runner to null. Evaluation also updates mutable caches behind a const document API. The GUI manually deletes document-bound dialogs, views and docks before swapping the document. This arrangement depends on serial execution and careful teardown. I did not reproduce a race or dangling pointer.

**Fix and test.** Define one scoped execution context with uniform nesting semantics and explicit ownership of each document session. Group document-dependent UI lifetimes. Before introducing background rendering, isolate immutable render inputs and establish a Python execution policy. Test nested callbacks and switching documents with modeless tools open.

### 18. Medium · Verified test gap · Regression checks can accept lost scientific information

**Locations** — `tests/core/test_golden.cpp:368–385`, `tests/core/test_hdf5.cpp:355–437`, `tests/render/test_render.cpp:3971–4102`, `tools/packaging/smoke_test.py:73–99`.

The round-trip checks compare text produced through the same serializer on both sides. Both sides can round the original value identically. The drawing comparison rejects unexpected Feusz units with exceptions, but missing reference units are largely informational. The final count threshold is only more than 30 documents. File-size smoke checks can accept a plot without its series. The 132 unmatched reference units in this run are not 132 proven defects. Some are degenerate shapes or moved labels.

**Fix and test.** Add independent oracles for dataset arrays and metadata, known analytic fits, plot orientation, and actual series presence. Require per-fixture reference coverage in both directions with documented tolerances. Pin the expected fixture inventory per build configuration. Keep package smoke tests and add one scientific invariant per output family. Include independent Veusz loading and Windows EMF playback in release validation.

## Reproduction notes

From the repository root, run Python with `PYTHONPATH=build/python QT_QPA_PLATFORM=offscreen`. The following short probes use the existing module and temporary files. The expected corrected behavior is described in findings 1–7.

```python
import tempfile
from pathlib import Path
import feusz

with tempfile.TemporaryDirectory() as tmp:
    p = Path(tmp) / "probe.fsz"
    d = feusz.Document()
    d.SetData("a", [10000000.0, 10000001.0, 1.23456789123456])
    d.SetData("empty", [])
    d.SetData("a/`b", [1, 2])
    d.Save(p)
    back = feusz.Document(p)
    print(back.GetDatasets(), back.GetData("a")[0])
    d.Set("/width", "31cm")
    d.Load(p)
    print(d.Get("/width"), back.Get("/width"))
    p.write_text("Add('page')\nSet('wrong', 2)\n", encoding="utf-8")
    try:
        d.Load(p)
    except RuntimeError as exc:
        print(exc, d.GetDatasets())

def fit(x, y, errors=None, **options):
    d = feusz.Document()
    d.Add("page")
    d.To("page1")
    d.Add("graph")
    d.To("graph1")
    d.SetData("x", x)
    d.SetData("y", y, symerr=errors)
    d.Add("fit", xData="x", yData="y", fitter="lm", **options)
    return d

d = fit([0, 1, 2], [-10, 10, 20], defErrType="relative", defErr=0.1)
print(d.FitStatistics("fit1")["weights"])
d = fit([0, 1, 2], [0, 10, 10], [1, 10, 10],
        function="a+0*x", values={"a": 1.0})
d.Action("fit", widget="fit1")
print(d.Get("fit1/values"), d.FitStatistics("fit1")["rsquared"])
d = fit([0, 1, 2], [1, float("nan"), float("nan")],
        defErrType="relative", defErr=0.1)
d.Action("fit", widget="fit1")
print(d.Get("fit1/dof"))
```

The next probe checks finding 8 using Pillow to read the image from the SVG. The second row of samples should be the reverse of the first.

```python
import base64
import io
import re
import feusz
from PIL import Image

d = feusz.Document()
d.SetData2D("img", [[0., 1., 2., 3.]], xedge=[1., 10., 100., 1000., 10000.],
            yedge=[0., 1.])
d.Add("page")
d.To("page1")
d.Add("graph")
d.To("graph1")
d.Set("x/log", True)
d.Set("y/min", 0.)
d.Set("y/max", 1.)
d.Add("image", data="img", colorMap="grey", drawMode="resample-pixels")
for lo, hi in [(1., 10000.), (10000., 1.)]:
    d.Set("x/min", lo)
    d.Set("x/max", hi)
    encoded = re.search(r'data:image/png;base64,([^"]+)', d.svg()).group(1)
    image = Image.open(io.BytesIO(base64.b64decode(encoded))).convert("RGB")
    print([image.getpixel((int(image.width * k / 8), 1))[0] for k in (1, 3, 5, 7)])
```

## Suggested implementation order

1. Protect the original data and previous document. Add direct numeric and metadata assertions before changing serialization.
2. Establish a single validated sample set for fitting and statistics. Add independent weighted baselines and mask tests.
3. Correct image orientation and propagate export diagnostics. Gate these on pixel and series checks.
4. Batch edits by dataset and benchmark history accounting. Bound intermediate resources.
5. Address platform fidelity, UI responsiveness and document-session ownership with targeted integration tests.
