# Feusz code review: open issues

Updated 2026-12-13. This file replaces two earlier reviews:
- the review of `33df658` (18 findings);
- the review of `9eb892f` (15 findings).

Every finding in both was fixed and has regression tests. All 17 CTest
targets pass on Linux, and all 16 targets of a local ASan/UBSan build pass.
CI for `bc187a7` passed on Windows, macOS and ASan/UBSan; on Linux only
the Veusz check failed (section 2).

What remains is listed below. It is either:
- work a fix left only partly done;
- validation that could not be run on the Linux development machine.

## 1. Threads and document lifetime

*Low · Architecture.* What remains of 9eb892f #12 and 33df658 #17.

**Done.**
- Export, printing, fitting from the property editor, and the page view
  work on workers from document snapshots (`Document::snapshot()`), with
  Cancel (`CancelScope`, `runInBackground()`).
- Values a snapshot derives are adopted by the document if its data has
  not changed since (`Document::adoptEvaluations()`).
- Waits release the GIL when the console holds it.
- The process's expression evaluator is atomic, and a thread can use
  another for its own work (`EvaluatorScope`). Tests no longer swap the
  process's evaluator while a page view worker may read it.
- Opening another document closes the tools bound to the old one and
  stops the page still being drawn from it
  (`replaceDocumentWithToolsOpen`).

**Open, by design for now.**
- **Python waits.** A worker evaluating Python holds the GIL during each
  evaluation. A console command started meanwhile waits for it.
- **UI-thread work.** The first 150 ms of drawing a page, painting onto
  a printer (Qt printers are not thread-safe), and fits run from Python
  or the console (`Action('fit')`) stay on the UI thread.
- **Document teardown.** `MainWindow::setDocument()` still deletes the
  views and docks bound to the document one by one, and modeless dialogs
  register with `documentTool()`. A test covers this now, but a document
  session object owning them all would make a missed one impossible.

## 2. Validation

*Medium · Compatibility, testing.*

- **Veusz loads Feusz's `.vsz` files: fails on CI.** This is the one
  failing CI job (`bc187a7`, ubuntu-latest).
  - Veusz 4.2.1 installed, but `setup-micromamba` ignored `channels:`
    (not one of its inputs). The cause of the failure is in the job log,
    which needs repository admin rights to read.
  - Now: conda-forge is passed in `create-args`, the command falls back
    to `$MAMBA_EXE`, and a command that cannot run is reported instead of
    ending the script. The first five failures and a summary are posted
    as public error annotations.
  - Next run: read the annotations, then fix Feusz's writer or the check.
  - `.vszh5` is not part of the check.
- **Weekly fuzz.** `.github/workflows/fuzz.yml` is still not committed,
  so it has never run. (The ASan job's 150 fuzz cases pass.)
- **Windows EMF playback (33df658 #14).** Gradients and translucent paths
  are composited into a 300 dpi raster, and the encoded pixels are
  checked. Playback in Word or PowerPoint, and the OLE round trips, have
  not been verified.
- **Native Windows and macOS.** CI runs the whole suite there, workers
  and cancellation included, offscreen. Nobody has used the GUI on
  either.
- **Installed bundles (33df658 #18).** The packaged SVG smoke check ran
  against a local executable, not an installed release bundle.

## 3. Resource limits that are bounded but not tight

*Low · Performance, reliability.* From 33df658 #10 and #13, and 9eb892f #1.

**Done.**
- Bulk edits keep one copy of the dataset for undo (`bulkEditMemory`).
- A full disk and refused memory are tested (`TestResourceFailures`, on
  Linux, in a child process with `RLIMIT_FSIZE` and `RLIMIT_AS`):
  - saving in all four formats fails with an error and keeps the file
    saved before, leaving no temporary files;
  - SVG, PDF and PNG export fail with an error;
  - a bitmap under the 512 MiB limit that memory cannot hold fails with
    an error and writes no file;
  - HDF5 prints nothing of its own to stderr; its errors are exceptions
    (it used to print its error stack when saving).

**Open.**
- **Raster limit.** The 512 MiB limit applies to each image, not to a whole
  export.
- **HDF5 saves.** These are staged beside the destination and replace it
  atomically. This can need two new copies of the file on disk.
- **Out-of-memory in the GUI.** Only the Python module is tested this
  way; a `std::bad_alloc` from a GUI action is not.
- **Untrusted documents.**
  - Each Python call is checked against the deadline. Work inside one C
    call is not, and each array it gets is limited to about 4M elements
    or the size of the document's own data.
  - One numpy operation on arrays of that size, such as `sort` or
    `cumsum`, still runs to completion.
  - There is no memory limit beyond the size checks. A subprocess with an
    OS memory limit would close this gap.

## Suggested order

1. Commit `.github/workflows/fuzz.yml`, push, and read the Veusz check's
   annotations; fix what Veusz rejects.
2. Test on Windows: EMF playback in Office, OLE round trips, and
   cancelling export, fitting and printing.
3. Group the document-bound GUI objects in one session object.
4. Run untrusted Python in a subprocess with an OS memory limit.
