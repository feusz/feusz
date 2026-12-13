# Feusz code review: open issues

Updated 2026-12-13. This file replaces two earlier reviews:
- the review of `33df658` (18 findings);
- the review of `9eb892f` (15 findings).

Every finding in both was fixed and has regression tests. All 17 CTest
targets pass on Linux, and all 16 targets of a local ASan/UBSan build pass.
In the latest CI run, every job's tests pass on Linux, Windows, macOS
and under ASan/UBSan, and 150 fuzz cases find nothing.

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
- One `DocumentSession` (`src/app/documentsession.h`) owns the document,
  its command interface, and every view, dock and dialog given it.
  - Dialogs are made by `make<T>()`, which passes the document; docks
    and the page are bound with `bind()`.
  - Closing deletes them in reverse order, while the document is still
    there.
  - `MainWindow` keeps its views as `QPointer`s, which become null when
    the session goes.
  - `noWidgetOutlivesItsDocument` opens every tool, opens another
    document, and fails on any widget made since the window was built
    that is still there. A dialog made outside the session fails it,
    naming the dialog (checked by making `CustomDialog` that way).

**Open, by design for now.**
- **Python waits.** A worker evaluating Python holds the GIL during each
  evaluation. A console command started meanwhile waits for it.
- **UI-thread work.** The first 150 ms of drawing a page, painting onto
  a printer (Qt printers are not thread-safe), and fits run from Python
  or the console (`Action('fit')`) stay on the UI thread.

## 2. Validation

*Medium · Compatibility, testing.*

- **Veusz loads Feusz's `.vsz` files.** Veusz 4.2.1 (conda-forge) now
  runs on CI. It exported 51 of the 52 saved documents.
  - The other, `FDR_example`, imports `FDR_sample_data.csv`, which is not
    in the repository (too large). Veusz cannot export the original
    either. The check now runs Veusz on the original when a saved copy
    fails, and skips the document if the original fails too. It fails
    if more are skipped than checked, so a broken Veusz still fails the
    job. Not yet run on CI.
  - Each failure is posted as a public error annotation on the run.
  - `.vszh5` is not part of the check.
- **Weekly fuzz.** `.github/workflows/fuzz.yml` is committed (`d06eff6`)
  but has not had its first scheduled run.
- **Windows EMF playback (33df658 #14).** Gradients and translucent paths
  are composited into a 300 dpi raster, and the encoded pixels are
  checked.
  - *Verified 2026-12-13 in Word and PowerPoint on Windows 11.*
    Six golden documents were exported to EMF and inserted through COM
    automation. PowerPoint exported each slide as PNG, and Word went
    through PDF. Each was compared with Feusz's own 150 dpi PNG:
    - vector EMF (`axis_function`, `example_csv`, `3d_surface`): mean
      difference 1.5–4.1 of 255;
    - raster fallback (`shapes`, `functions`, `polar`, translucent fills):
      2.7–4.6 of 255.
    - Word places the picture 2–7 px lower on its page, with no scaling.
      Corrected for that, its difference is 0.8–3.0.
    - Text, axes, markers, error bars, 3D surfaces and translucent
      overlaps all match.
  - Not covered: gradient fills (none of the six documents has one), and
    `markerspolygon`, a Python program that needs `--unsafe-mode`.
  - Design note: one translucent item turns the whole page into a 300 dpi
    bitmap (about 12.5 MB for a 15 cm page) with no vector text left.
    Office shows it correctly, but it cannot be scaled cleanly or edited
    there. Compositing only the translucent items would keep the rest
    vector.
  - With `QT_QPA_PLATFORM=offscreen`, the Windows Qt finds no fonts, so
    text exported that way is drawn as empty boxes. Check text output
    with the `windows` platform.
- **OLE round trips.** *Verified 2026-12-13 in Word and PowerPoint on
  Windows 11* (Debug build, `feusz_ole` registered per user), driven by
  COM automation and UI Automation:
  - **Insert.** Insert Feusz Plot gives a `Feusz.Plot.1` object
    (425 pt square), drawn in both, and starts Feusz linked to it
    ("Plot in <document>").
  - **Edit and save.** Add graph, then Save in Feusz, replaces the
    container's picture: in Word its EMF grew from 47,772 to 91,688
    bytes.
  - **Size.** An object resized to 150% (Word) or 125% (PowerPoint)
    keeps that size when Feusz saves into it again.
  - **Container closes first.** Closing the document while Feusz is
    linked makes Feusz say saves no longer reach it.
  - **Save and reopen.** The `.docx` and `.pptx` keep the object, its
    size and its picture. Editing it again opens the saved document,
    with `graph2`.
  - **Gap: a misleading message.** Closing the container before the
    editor has connected makes Feusz say "QLocalSocket::connectToServer:
    Invalid name". That is how Qt reports a pipe that no longer exists
    on Windows; a plainer message would say the plot's document was
    closed.
  - Not covered: printing on a real printer, a Release build, and
    PowerPoint's in-place behaviour without a window (`DoVerb` needs a
    slide view).
- **Native Windows and macOS.** CI runs the whole suite there, workers
  and cancellation included, offscreen. Nobody has used the GUI on
  either.
- **Cancelling in the GUI.** `cancelBackgroundWork` (test_gui_smoke,
  with Python) checks print, export and a fit from the property editor.
  - Each draws a page or fits a function that would take about 20 s,
    and the test clicks the progress dialog's Cancel after 0.8 s.
  - Print returns "Printing cancelled". Export says "Export cancelled"
    and writes no file. The fit says "Cancelled: nothing changed" and
    adds no undo step.
  - Each stops within about a second on Windows (Debug).
  - The test clicks the Cancel button itself: `QProgressDialog::cancel()`
    does not emit `canceled()`, which is what Feusz listens to.
  - Gap: a Cancel that arrives while export is writing the file still
    reports "Export cancelled", but the file is written. The cancel
    flag is checked only before writing starts.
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
  - *Accepted risk (owner's decision, 2026-12-13).* Untrusted Python
    stays in process, under the allow-list, the deadline and the size
    limits. Two alternatives were considered and set aside:
    - a numpy allocator (`PyDataMem_SetHandler`) with a byte budget;
    - a worker process with OS limits (Job Objects on Windows,
      `RLIMIT_AS` on Linux; macOS only kill-on-timeout).
    Revisit if documents from untrusted sources become a common use.

## Suggested order

1. Push, and confirm the Veusz check passes with `FDR_example` skipped.
2. ~~Test on Windows: EMF playback, OLE round trips, cancelling export,
   fitting and printing.~~ Done (see §2). Printing on a real printer and
   a Release build remain.
3. ~~Group the document-bound GUI objects in one session object.~~ Done
   (`DocumentSession`, see §1).
4. ~~Run untrusted Python in a subprocess with an OS memory limit.~~
   Not done: accepted risk (see §3, "Untrusted documents").
