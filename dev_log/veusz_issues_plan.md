# Veusz' open issues in Feusz: triage and plan

On 2026-12-20, every open issue of Veusz was checked against Feusz at 3c59cd0.
This one judges them against the code: by reproducing them with
`import feusz` (Debug build), by reading the code, and for some by running
Veusz 4.2.1's document layer beside Feusz.

`veusz_issues_triage.csv` has one row for each issue: its status here and what was found.

| Status | Issues | Meaning |
|---|---|---|
| not relevant | 91 | Veusz' build, packaging, sip/PyQt, EPS or `--listen`; code Feusz does not use; questions; no information |
| resolved | 81 | Feusz has it, or the problem does not occur in Feusz |
| open | 200 | Still missing or still wrong in Feusz |
| open (not verified) | 34 | Could not be checked here: macOS only, an attached file needed, or GUI steps not tried |

"Resolved" for vector and bitmap exports (#328, #382, #407, #658 and the
others marked "not reproduced") rests on how Feusz is built: one display
list drawn to the screen and to every format, with Qt 6's QPdfWriter at the
page size. The original files were not tried.

## Bugs reproduced in Feusz

Feusz behaves wrongly here, mostly because Veusz' code was ported
unchanged. Each has a clear fix.

| Issue | Problem | Where |
|---|---|---|
| #848 | Polar radian labels: `11π/6` shows as `π/6` (every leading `1` is stripped, as Python's `lstrip('1')`) | `render/nonorth.cpp` |
| #288 | 3D axes: hiding the tick labels also hides the axis label | `render/axis3d.cpp` `addLabels()` |
| #804 | `\phi` gives U+03C6, the same glyph as `\varphi`; LaTeX's `\phi` is U+03D5 | `render/textsymbols.inc` |
| #331, #846 | CSV: blanks at the top of a column are dropped, which shifts the values up, even with "blanks as data" | `core/readcsv.cpp` |
| #126 | CSV: `None` or `NaN` text in the first row makes the column text | `core/readcsv.cpp` |
| #427 | CSV: columns with the same header become one dataset | `core/readcsv.cpp` |
| #593 | `Y+1` as xy data loses Y's error bars (`X+1` keeps X's) | expression evaluation of plotter data |
| #606 | A lambda's argument named like a dataset is replaced by the dataset | `python/driver.py` `_substitute()` |
| #521 | `BASENAME()` is not defined while a document runs as a program | document runner |
| #283, #453 | Stacked bars are filled from zero, so a translucent bar shows the one above it | `render/barplot.cpp` `drawStacked()` |
| #82, #724 | Lines and shapes reach half their width past their ends (square caps) | `render/style.cpp` |
| #170, #818 | Status bar: axis values are always `%#.4g`, and dates show as numbers (the picker is fine) | `app/pageview.cpp` `axisValuesText()` |

Checked against Veusz 4.2.1, which behaves the same: #540 (`2000-1-2
7:3:7.228` stays text). #659 (`YYYY-MM-DDThh:mm:ss.sss` is refused) follows
Veusz' format syntax, which needs `|T|`. Both are worth fixing.

## Plan

### Step 1: the reproduced bugs (small, each with a test)

1. **#848, #288, #804, #82/#724.** Fixes in a single function each.
   - #804 changes how Veusz documents are drawn, so record it in
     `differences` (plan D20).
   - #82/#724: add a cap-style setting (default `square`, as Veusz), not a
     new default.
2. **CSV reading (#331/#846, #126, #427, #540, #659).**
   - Keep empty leading cells as NaN when blanks are data.
   - Read `None`, `NaN` and `inf` as numbers when choosing a column's type.
   - Give a repeated header a suffix (`li`, `li_2`).
   - Accept unpadded date fields, and a bare `T` in date formats.
   - Test each case against Veusz 4.2.1 first, and note where Feusz now
     differs.
3. **Expressions (#593, #606, #521).**
   - Substitute dataset names on the AST, leaving lambda arguments and
     comprehension variables alone.
   - Carry errors through `Y+1` and other simple expressions, as for X.
   - Define `BASENAME()` in documents run as programs.
4. **#283/#453.** Fill each stacked bar from the top of the bar below it.
5. **#170/#818.** Format status-bar values with the axis' own format, and
   dates as dates.

### Step 2: settings that refuse reasonable input

- #40, #731, #767: axis bounds that take dates on date axes, custom
  constants and expressions.
- #208, #91: manual ticks and break pairs as dates.
- #597: colours that take expressions.
- #362: datasets in function expressions.

These change what the property editor accepts and what is saved. Keep
Veusz-readable output: a bound that Veusz cannot read is saved as a number,
with the expression as a `#feusz:` comment.

### Step 3: GUI gaps

| Issue | Change |
|---|---|
| #401 | Show/hide check boxes in the widget tree |
| #168 | Outline a selected plotter on the page |
| #430 | Columns of the Editing and Data panes that can be resized |
| #420 | Dataset lists grouped by tag or file, with a filter |
| #654 | View > Reset layout |
| #838 | Opening an open file raises its window |
| #299, #834 | The file's path as the window's file path (macOS path menu) and as a tooltip |
| #837 | macOS: the application stays open after its last window closes |
| #491 | Icons readable on dark schemes |
| #98 | Step count in the tutorial |
| #622 | Data > Export datasets to CSV/TSV |
| #113 | Export to several formats at once |
| #119, #347 | Offer to reload a document or data file changed on disk |
| #836 | macOS: Cmd+W closes the tool windows, checked on a Mac |

### Step 4: verify the 34 unverified issues

- Run the GUI steps of #338, #423, #525, #578, #640, #669 and #787 in the
  GUI smoke tests, and write tests for those that fail.
- Run the tutorial issues (#313, #396, #399, #410, #667, #807) through the
  tutorial.
- Check #405, #435/#511, #476, #496, #497/#572 and #512 by rendering, and
  compare with Veusz.
- Keep the macOS ones (#548, #665, #666, #801, #833, #836, #839) for the
  next macOS check.
- #69, #249, #444, #477, #529 and #811 need the reporters' files or a
  Windows setup; leave them until those are at hand.

### Step 5: features (backlog, not scheduled)

The remaining open issues are feature requests. Grouped for later choice:

| Group | Issues |
|---|---|
| Axes and ticks | #73, #452/#601 (every nth label), #663, #306, #456, #803, #544, #128/#495, #181/#720, #561, #350, #686, #791 (probability axis), #352/#549 (polar angle range) |
| Broken axes | #285, #370, #416, #490, #701 |
| Keys | #29, #275, #504, #562, #348, #517, #518, #204, #582, #434 |
| Plot types | #117, #199/#325, #270, #289, #309, #376, #481, #651, #709, #784, #800, #586, #591, #650, #387, #467, #637, #359, #474, #580 |
| Drawing on the page | #45, #183, #448, #805, #337, #698, #576, #383, #355/#406/#516, #81, #84, #106, #617, #624, #718, #726, #500, #765 |
| Text | #66, #175, #222/#792, #460, #506, #716, #273 |
| Data import | #146, #303, #321, #349, #398, #403/#802, #514, #543, #557, #704, #817, #828, #200, #203, #19 |
| Data and analysis | #97, #137, #138, #139, #195, #225, #290, #296, #411, #530, #579, #584, #647, #820, #446, #717, #742/#827, #402, #265 |
| Documents and scripting | #193, #515, #668, #678, #346, #498, #776, #777, #432, #588, #85, #167, #397, #384, #778, #169 |
| Export and integration | #274, #631, #681, #287, #560, #612, #825 |
| Plugins | #34, #614, #664, #764, #489, #153, #89 |
| Rendering of SVG pictures and 3D | #65/#571 (QtSvg), #295, #317, #442 |
| Packaging | #722, #734, #831 (signing and notarising), #755 (a user's own Python) |
| Documentation | #735 |

When choosing, count how many people asked: for example #452 and #601 are
the same request, and so are #403 and #802.

## Progress (2026-12-20)

The triage CSV's status column says which issues are done: "fixed" for
those changed in Feusz (each with a test, most in
`tests/python/test_veusz_issues.py`), "resolved" for those found working
on a closer look. Now: 61 fixed, 106 resolved, 139 open, 9 open (not
verified), 91 not relevant.

- Step 1 (reproduced bugs): done, except #126 and #540 (Veusz reads
  those files the same way) and #82 (resolved: the line widget has flat
  caps; the xy line's #724 got a cap setting). #593: a plotter's data
  expression that works value by value carries its datasets' errors, which
  Veusz drops for any expression (Feusz differs here on purpose).
- Step 2 (settings refusing input): done. Axis bounds, manual ticks and
  break points take ISO dates (#40, #208, #91); float settings evaluate
  text that is not a number, as Veusz' Float.fromUIText (#731, #767);
  colours take `%{{ }}%` (#597); function widgets see datasets of one
  value (#362).
- Step 3 (GUI gaps): done (#299: the folder in the title; dark schemes:
  #839 check boxes and tabs given edges, #667 the tutorial's note, #491
  resolved as the icons have white outlines), except #837 and #836
  (macOS). The tutorial (#313, #396, #399, #410) checked by walking it
  in test_gui_smoke; #807's Fill Below tab now flashes. Fonts (#405,
  #435, #476, #511) checked on Windows against Veusz: resolved.
- Step 4 (unverified): #338, #496, #640 and #669 reproduced and fixed;
  #69, #423, #512, #525, #529, #572, #578, #787 and #811 resolved; #497 is a feature (z-order of shared
  axes).
- Step 5 (features), begun with requests made more than once: every nth
  tick label (#452, #601: TickLabels/every) and xy clipping (#355, #406,
  #516: clip = axes, points or none), thousands grouped in number
  formats (#306, #456: the printf flag '), extra and suppressed major
  ticks (#663, #73), xy points outside the colour range hidden (#383), keys
  over grid lines on top (#84), the gaps between key columns and between
  symbols and text (#275, #504),
  contours in keys (#204), keys leaving out empty xy plots (#518; #348
  was already possible), keys placed outside graphs (#29), MoveWidget in
  scripts (#432), relative paths in SETTING() (#498), None/null as missing
  values in CSV files (#126), the key title's font (#562), full-length
  colorbars (#617). #181, #720 (negative
  offsets) and #446 (nanHandling = ignore) were already there.
