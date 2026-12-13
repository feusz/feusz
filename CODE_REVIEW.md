# Feusz code review: open issues

Updated 2026-12-13. This file replaces two earlier reviews:
- the review of `33df658` (18 findings);
- the review of `9eb892f` (15 findings).

Every finding in both was fixed and has regression tests. All 17 CTest
targets pass on Linux, and all 16 targets of a local ASan/UBSan build pass.

What remains is listed below. It is either:
- work a fix left only partly done;
- validation that could not be run on the Linux development machine.

## 1. Rendering and evaluation still run on the UI thread

*Medium · Architecture, usability.* Partly fixed: 9eb892f #12, and 33df658 #16 and #17.

**Done.**
- `Document::snapshot()` makes an independent copy of a document for
  another thread.
- `CancelScope` and `RenderOptions::cancel` stop rendering and Python
  evaluation, in trusted documents too.
- The Python driver keeps its deadline and cancel state per thread.
- The export dialog renders and writes on a worker, from a snapshot, with
  Cancel.

**Open.**
- **Page view.** `PageView::rebuild()` (`src/app/pageview.cpp`) still renders
  the page synchronously on every document change. A slow trusted
  expression or a large 3D page still freezes the window and cannot be
  cancelled. Rendering on a worker needs:
  - a page that can arrive later, with the previous one shown until then;
  - picking, dragging and in-place editing while a render is pending;
  - coalescing of renders requested in quick succession.
- **Other synchronous callers.** These still render on the UI thread:
  - copy as image and the OLE copy (`mainwindow.cpp`);
  - printing;
  - fitting.
- **Process-wide state.** Workers read this state while it is unguarded:
  - the expression evaluator (`setExpressionEvaluator`);
  - `Preferences::instance()`;
  - `g_unsafeMode` in `mainwindow.cpp`;
  - the driver's `_compiled` and `_contexts` caches (the GIL protects them).

  This is safe today only because the export dialog is modal while its
  worker runs. Pass the evaluator and preferences to the render context
  explicitly before adding more workers.
- **Document teardown.** The GUI still deletes dialogs, views and docks
  that depend on the document by hand before replacing it (33df658 #17).
  Group these lifetimes in one document session object.

## 2. Validation not yet run

*Medium · Compatibility, testing.*

- **Veusz loads Feusz's `.vsz` files.**
  - On the Feusz side the check passes: Feusz-only statements become
    `#feusz: ` comments, and the round trip is tested.
  - Veusz 4.2.1 itself has never read these files. The CI step
    `tools/ci/veusz_load_check.py` will check it. It installs Veusz from
    PyPI and skips the check, with a warning, if the install fails.
  - `.vszh5` is not part of the check.
- **The new CI jobs have not run on GitHub yet.** These are the ASan/UBSan
  job, the weekly fuzz workflow (`.github/workflows/fuzz.yml`) and the
  Veusz check. Locally:
  - 270 fuzz cases on the release build and 60 on the sanitized build
    found no failures;
  - the sanitized test suite passes.
- **Windows EMF playback (33df658 #14).**
  - Gradients and translucent paths are composited into a 300 dpi raster,
    and the encoded pixels are checked.
  - Playback in Word or PowerPoint has not been verified. Neither have
    the OLE round trips.
- **Native Windows and macOS.** All behaviour checks ran on Linux only. Two
  areas are untested elsewhere:
  - the export worker and cancellation;
  - the Python `atexit` shutdown.
- **Installed bundles (33df658 #18).** The packaged SVG smoke check ran
  against a local executable, not an installed release bundle.

## 3. Resource limits that are bounded but not tight

*Low · Performance, reliability.* From 33df658 #10 and #13, and 9eb892f #1.

- **Bulk edits.** Bulk edits in the data editor now commit one replacement
  per dataset. Peak and retained memory for paste, fill, replace and undo
  have not been profiled.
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

1. Read the results of the first GitHub runs of the new CI jobs. In
   particular, check whether Veusz installed and loaded the files.
2. Move the page view to a worker, using the snapshot and cancellation
   already in place. Then pass the evaluator and preferences explicitly.
3. Test on Windows: EMF playback in Office, OLE round trips and export
   cancellation.
4. Profile memory of bulk edits, and add allocation-failure injection
   tests.
