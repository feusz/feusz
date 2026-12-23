# Feusz future plan

Updated 2026-12-23. Work still to do, roughly in order of priority. The
plan is `project_plan.md`; background is in `knowledge.md`.

## 1. Near term

1. **Verify on real systems.**
   - Use the GUI on macOS and Linux. CI runs every test there, but
     offscreen only.
   - Print on a real printer, and test a Release build with OLE.
   - Check PowerPoint's in-place behaviour, which needs a slide view.
   - Run the packaged SVG smoke check against an installed bundle.
2. **First runs of CI jobs that have not run yet.**
   - The weekly fuzz job (`.github/workflows/fuzz.yml`) has not had a
     scheduled run.
   - The Veusz load check with `FDR_example` skipped (its data file is
     not in the repository).
3. **Small gaps found in checks.**
   - A Cancel that arrives while export writes the file still says
     "Export cancelled", but the file is written. The flag is checked
     only before writing starts.
   - OLE: closing the container before the editor connects shows Qt's
     "QLocalSocket::connectToServer: Invalid name". It should say that
     the plot's document was closed.
4. **Loose ends of recent designs.**
   - Dataset folders:
     - the `run1.x` notation does not follow renames;
     - the plugins' multiple-dataset field (`FieldDatasetMulti`) is not
       a tree;
     - the Create and Filter dialogs do not use `DatasetPicker`;
     - importing several files does not warn about files of another
       type;
     - no GUI test drops several files on the import dialog.
   - Palettes: matplotlib colour maps cannot be imported (they have no
     standard file format).
   - Bindings: no GUI test drags a row through a real drag (the test
     calls the drop handler directly).

### Follow-up on the review of 25a513a

- On real Word and PowerPoint installations, check that a refused save
  leaves the editor modified, that the same edit can be retried and that
  a newer edit remains unsaved. The native test uses a stand-in host.
- Check the version reported by each installed package on the next
  release run. The workflow now compares the tag, CMake and wheel
  versions before building and checks the packaged executable afterwards.

## 2. Known differences from Veusz' UI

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

## 3. Veusz' open issues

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

## 4. Stages E–G (from the plan)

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
  axes, importing matplotlib figures, 3D implicit functions, adaptive
  refinement of implicit functions, matplotlib-style norms (symlog,
  centred, boundaries) and shared named colour scales.
- **Data formats:** Parquet, Excel and SQLite, after demand is checked.

## 5. Revisit only if circumstances change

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
