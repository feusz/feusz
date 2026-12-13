# Feusz code review: open issues

Updated 2026-12-13. This file replaces two earlier reviews:
- the review of `33df658` (18 findings);
- the review of `9eb892f` (15 findings).

Every finding in both was fixed and has regression tests. All 17 CTest
targets pass on Linux, and all 16 targets of a local ASan/UBSan build pass.

What remains is listed below. It is either:
- work a fix left only partly done;
- validation that could not be run on the Linux development machine.

## 1. Process-wide state and document teardown

*Low · Architecture.* What remains of 9eb892f #12 and 33df658 #17.

**Done.**
- Export and the page view render on workers from document snapshots
  (`Document::snapshot()`).
- The page view shows a page drawn within 150 ms at once. A slower one
  replaces the old page when it is ready; until then the old page is
  marked "Drawing…".
- A newer change cancels the page being drawn (`CancelScope`), in trusted
  documents too.
- Values a snapshot derives are adopted by the document if its data has
  not changed since (`Document::adoptEvaluations()`).
- Copy as image and exporting the shown page wait for the page being
  drawn (`PageView::finishDrawing()`).
- Waits release the GIL when the console holds it
  (`ExpressionEvaluator::allowingOtherThreads()`).
- Fitting from the property editor runs on a worker, with Cancel. Actions
  that only compute register a `WidgetActionOperation`, which returns the
  operation to apply.
- Printing draws its pages on a worker, each page once, with Cancel. The
  pages are then painted onto the printer on the UI thread.
- `runInBackground()` (`src/app/backgroundwork.h`) shows a progress dialog
  with Cancel for export, fitting and printing.

**Open.**
- **Process-wide state.** Workers still reach some process-wide state:
  - the expression evaluator, set once at start-up;
  - the picture cache, locked;
  - the driver's `_compiled` and `_contexts` caches, under the GIL.

  This is safe as used today, but it is not enforced. Pass the evaluator
  to the render context explicitly before adding more kinds of workers.
- **Python waits.** A worker evaluating Python holds the GIL during each
  evaluation. A console command started meanwhile waits for it.
- **Remaining UI-thread work.** These still run synchronously on the UI
  thread:
  - the first 150 ms of drawing a page;
  - painting onto a printer;
  - fits run from Python or the console (`Action('fit')`).
- **Document teardown.** The GUI still deletes dialogs, views and docks
  that depend on the document by hand before replacing it (33df658 #17).
  Group these lifetimes in one document session object.

## 2. Validation not yet run

*Medium · Compatibility, testing.*

- **Veusz loads Feusz's `.vsz` files.**
  - On the Feusz side the check passes: Feusz-only statements become
    `#feusz: ` comments, and the round trip is tested.
  - Veusz 4.2.1 itself has never read these files. In the first CI run
    (`c79725b`), installing Veusz from PyPI failed: PyPI has only its
    source, which needs sip, PyQt6 and a matching Qt to build. The job
    then skipped the check and still passed.
  - CI now installs the prebuilt Veusz from conda-forge, and a failed
    install fails the job. This has not run yet.
  - `.vszh5` is not part of the check.
- **CI jobs.** The ASan/UBSan job passed in its first run, including 150
  fuzz cases. `.github/workflows/fuzz.yml` was not committed, so the weekly
  fuzz has never run.
- **Windows EMF playback (33df658 #14).**
  - Gradients and translucent paths are composited into a 300 dpi raster,
    and the encoded pixels are checked.
  - Playback in Word or PowerPoint has not been verified. Neither have
    the OLE round trips.
- **Native Windows and macOS.** All behaviour checks ran on Linux only. Two
  areas are untested elsewhere:
  - the export and page-view workers, and cancellation;
  - the Python `atexit` shutdown.
- **Installed bundles (33df658 #18).** The packaged SVG smoke check ran
  against a local executable, not an installed release bundle.

## 3. Resource limits that are bounded but not tight

*Low · Performance, reliability.* From 33df658 #10 and #13, and 9eb892f #1.

- **Bulk edits.** Bulk edits in the data editor commit one replacement
  per dataset, and `bulkEditMemory` measures them on a 100,000-row dataset
  with errors:
  - pasting 1,000 rows keeps 1.6 MB for undo, one copy, in 4 ms;
  - filling 50,000 cells keeps another 1.6 MB, in 124 ms.

  Peak memory during an edit is not measured.
- **Raster limit.** The 512 MiB limit applies to each image, not to a whole
  export.
- **HDF5 saves.** These are staged beside the destination and replace it
  atomically. This can need two new copies of the file on disk.
- **No allocation-failure tests.** No tests inject allocation failures or a
  full disk.
- **Untrusted documents.**
  - Each Python call is checked against the deadline. Work inside one C
    call is not, and each array it gets is limited to about 4M elements
    or the size of the document's own data.
  - One numpy operation on arrays of that size, such as `sort` or
    `cumsum`, still runs to completion.
  - There is no memory limit beyond the size checks. A subprocess with an
    OS memory limit would close this gap.

## Suggested order

1. Commit `.github/workflows/fuzz.yml`. Check that the conda-forge Veusz
   installs on CI and loads the files.
2. Pass the evaluator to the render context explicitly.
3. Test on Windows: EMF playback in Office, OLE round trips, and
   cancelling export, fitting and printing.
4. Add allocation-failure injection tests.
