# Feusz

Feusz ("a Fork of Veusz") is a scientific plotting application that is 
forked from [Veusz](https://veusz.github.io/). It keeps Veusz' philosophy 
and user interface — graphs built from widgets, publication-quality vector 
output, GUI, scripting and command line on equal footing — while being 
rewritten from scratch as a **C++20 / Qt 6** application with an 
embedded Python runtime.

> **Status: early development.** Feusz opens and saves Veusz' text and
> HDF5 documents (`.vsz`, `.vszh5`) and its own (`.fsz`, `.fszh5`), and
> draws the widget types of Veusz 4.2.1, 3D scenes included. The drawings
> are checked against those of Veusz' own self test. Data are imported,
> edited, filtered, fitted and made by plugins in the GUI, by commands or
> from Python. Pages are exported to PDF, SVG, EMF and bitmaps.
> The Python package and the OLE plots are prototypes, there is no guide
> for moving from Veusz yet, and Feusz is not ready for real work.

This Feusz project is a fork that branched off independently from Veusz and 
has no direct connection to Veusz’s development. Please do not contact the 
author of Veusz regarding this project. If we gain valuable insights through 
the Feusz project, we will feed them back into Veusz and commit the 
changes as individual contributors.

## Differences from Veusz
- **Rewritten from scratch in C++20 / Qt 6.** Veusz is a Python / PyQt
  application. Feusz has a C++ core, a Qt Widgets GUI and an embedded CPython
  that it starts and controls itself. It does not use PyQt or sip.
- **Windows Office integration.** Feusz plots can be embedded in Word and
  PowerPoint as OLE objects and edited again in Feusz. Edit > Copy puts an
  editable plot on the clipboard, together with EMF and PNG pictures.
- **Modified Dataset Editor UI.** Feusz has a spreadsheet-like dataset editor 
  UI integrated into the main window. 
- **3D-rotation by hand** 3D graphs can be grabbed and rotated by drag and drop.
- **Snapping** Auto alignment of shapes or images when they are moved by hand.

## Checking scientific output

- Batch exports warn when the renderer skips a plot. Use
  `feusz --export-option strict=True --export figure.svg document.fsz`
  to fail that export. In Python, use `doc.Export("figure.svg", strict=True)`.
  This catches unresolved XY series and other reported skips. It cannot
  detect a valid expression that selects the wrong observations.
- Problems with the data drawn are reported as warnings, but the export
  still succeeds. Examples are values that a log colour scale cannot show,
  or log colour limits that are not positive. Batch exports print them,
  the export dialog shows them, and Python raises them as `RuntimeWarning`.
  On a log colour scale, values that are not positive are transparent.
  The rest of the image keeps its colours, as in Veusz.
- Box-plot whiskers follow Tukey's rule: a value at Q3 + 1.5·IQR is inside
  the whisker. Histogram bins with automatic limits end exactly at the
  largest value, so it is counted. Infinite values are left out of
  automatic axis ranges.
- Fractional fit errors use the absolute observation magnitude with a
  minimum uncertainty of `1e-8`. Invalid uncertainties and insufficient
  observations after filtering stop the fit. A failed fit leaves previous
  results in place. Weighted R² uses inverse-variance weights and is
  undefined (NaN) for constant observations. With zero degrees of freedom,
  reduced chi-square is reported as `-1`.
- Normalized weighted histograms require nonnegative weights and positive
  finite total weight in the bins. Changing weight units leaves fractions
  and densities unchanged.
- EMF export uses a 300 dpi raster of the page when gradients or
  translucent paths require compositing. This preserves overlapping
  colors but limits detail when enlarging the result.

## Dataset folders and colour maps

Use the folder tree in Create, Filter and dataset plugins to pick values.
In an expression, refer to `run1/x` as `run1.x` or with backticks, as in
`` `run1/x` * 2 ``. A dataset named `run1` takes precedence over a folder
of that name. Use the backtick form to disambiguate. When importing a
batch, check the preview for different extensions. All files use the
same settings and each needs a unique destination folder.

To import a matplotlib colour map, save evenly spaced RGB or RGBA
samples to JSON in a Python environment with matplotlib and numpy.
Choose **Import** in the palette editor and select the JSON file.

```python
import json
from pathlib import Path
import matplotlib as mpl
import numpy as np

samples = mpl.colormaps["viridis"](np.linspace(0, 1, 256))
Path("viridis.json").write_text(json.dumps(samples.tolist()), encoding="utf-8")
```

Each row must have the same number of channels, all between 0 and 1.
Feusz uses the filename as the palette name and interpolates between
samples. Sampling does not preserve a colour map's original function.

## HDF5 documents

Use **File → Open** or drop a `.fszh5` or `.vszh5` file onto the window.
In **File → Save As**, choose Feusz HDF5 (`.fszh5`) for editing in Feusz
or Veusz HDF5 (`.vszh5`) for exchange. **Save** updates `.fszh5` files
in place. For a document opened from `.vszh5`, it suggests a `.fszh5`
copy so the original is preserved.

Both formats use the [Veusz HDF5 document layout](https://github.com/veusz/veusz/blob/master/veusz/document/doc.py).
Static datasets live under `/Veusz/Data`. The document script, including
widgets, expressions, ranges and linked imports, lives under
`/Veusz/Document` alongside the dataset tags. Linked imports still need
their source files. Feusz stores nD arrays directly in `.fszh5` and uses
`ImportStringND` in the `.vszh5` script for compatibility with the
[Veusz reader](https://github.com/veusz/veusz/blob/master/veusz/document/loader.py).

The Python API selects the output format by extension. Load only documents
you trust, since they can contain Python code.

Veusz cannot read settings and widget types that only Feusz has, such as
`fitter`, fit bounds and `implicit` plots. When you save in Veusz formats
(`.vsz`, `.vszh5`), Feusz writes those statements as `#feusz: ` comments.
Veusz skips the comments, and Feusz restores them when it opens the file.
The status bar, or a `UserWarning` in Python, lists what Veusz will ignore.
Feusz formats (`.fsz`, `.fszh5`) keep everything as ordinary statements.

```python
import feusz

doc = feusz.Document("experiment.vszh5")
doc.Save("experiment.fszh5")
doc.Load("experiment.fszh5")
doc.Save("exchange.vszh5")
```

## Building

Requirements: CMake ≥ 3.21, a C++20 compiler, Qt ≥ 6.8 (Core, Gui,
Network, PrintSupport, Svg, Widgets and, for the tests, Test; its Image
Formats module for TIFF and WebP export, and its Linguist tools for the
translations),
Python ≥ 3.12 with its development files and numpy
(nanobind is downloaded at configure time), and the HDF5 C library.
Use `-DFEUSZ_WITH_PYTHON=OFF` to build without Python; documents that are
Python programs then cannot be opened. `-DPython_EXECUTABLE=...` selects
the Python to embed. For test builds, check that `python -I -c "import numpy"`
works with that interpreter. If you use a virtual environment, the embedded
interpreter also needs numpy in the base Python installation. CMake prints
the base directory and checks imports at configure time. Use a fresh build
directory when changing Python installations.

HDF5 is installed with [vcpkg](https://vcpkg.io) from `vcpkg.json`, which
pins the vcpkg baseline: give CMake vcpkg's toolchain file and it builds
HDF5 when configuring. A system HDF5 package (e.g. `libhdf5-dev`) is used
when there is no vcpkg toolchain. Use `-DFEUSZ_WITH_HDF5=OFF` to build
without HDF5; HDF5 imports in documents are then kept but not read.

```sh
cmake -S . -B build -DCMAKE_PREFIX_PATH=/path/to/Qt/6.x/<platform> \
      -DCMAKE_TOOLCHAIN_FILE=/path/to/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build
ctest --test-dir build --output-on-failure
```

On Windows with Visual Studio and Ninja, run the following from the project
root in PowerShell. Set `QT_ROOT_DIR` to the Qt kit directory and
`VCPKG_ROOT` to the vcpkg checkout. Use a Python with its development
headers and import libraries. The helper starts the x64 developer tools
if needed and uses UTF-8 for both configuration and incremental builds.

```powershell
$python = python -I -c "import sys; print(sys.executable)"
.\tools\ci\msvc-cmake.cmd -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release `
    "-DCMAKE_PREFIX_PATH=$env:QT_ROOT_DIR" "-DPython_EXECUTABLE=$python" `
    "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
.\tools\ci\msvc-cmake.cmd --build build-release --parallel 4
.\tools\ci\msvc-cmake.cmd --build build-release --target test
```

With CTest on your PATH, use `ctest --test-dir build-release -j 4 --output-on-failure`
for parallel tests. Qt Test logs are under `Testing/Qt` in the build tree.
On Windows, CTest sets the Qt DLL path and gives each test its own profile
under `Testing/profiles`. Run through CTest to get this environment.

### Variables, functions and analysis

The bar on the left (Alt+1 to Alt+5) switches between Plot, Data, Variables,
Functions and Analysis. Change a value in one of them, and everything that
uses it follows. These are not in Veusz; a document saved as `.vsz` has the
present values, and Feusz lists what Veusz will not read.

- **Variables**: a number with an error, a text or a date, also from data
  (`mean(y)`).
- **Functions**: with parameters and a domain, for plots, expressions and fits.
- **Analysis**: fits, filters, histograms, statistics, smoothing,
  derivatives, integrals, peaks and plugins. Results of
  a manual operation, as fits are by default, stay as they are until you
  calculate again, and are marked when they are out of date.
- In labels: `%{{ fit1.a }}%` (a value with its error),
  `%{{ EQ(fit1.model) }}%` (the equation), `%{{ SUMMARY(fit1) }}%`.
- In Properties, a number, distance or colour can follow a variable:
  type `= limit*1.1`. Switches, choices and lists can too, from the menu
  of the setting: `n > 3`, `'dashed' if n > 3 else 'solid'`.

These modes show a preview of the item beside the editor, or the page
instead. "Add to:" on the toolbar only chooses a graph; the buttons beside it
(Add curve, Add equation, Add results) add to that graph. The preview of a
function has x and y to one scale, so a circle is round; "Equal scales" turns
this off.

A fit is made with Insert > Fit… and kept in Analysis. Fit widgets in
existing documents still work, and can be converted there.

### Console and shortcuts

Ctrl+J opens a Python console along the bottom of the window. An entry can
have several lines (Shift+Return), Tab completes, Esc stops what runs, and one
Undo takes back what an entry did. Its "⋯" menu saves what was entered as a
script, and can show what you do in the window as commands. Tools > "Run a
Python file…" runs a script on the document. Scripts have the access to your
files that any program has.

| Keys | |
|---|---|
| Ctrl+Shift+P | Find a command, a widget, data, a variable or a function |
| Alt+1 to Alt+5 | The modes; Ctrl+E goes between Plot and the last one |
| Alt+Left, Alt+Right | Back and forward through what you looked at |
| Ctrl+F5 | Run the last Python file again |

### Command line

`feusz` takes Veusz' options (`feusz --help` lists them):

```sh
feusz a.vsz b.vsz                     # each document in a window
feusz --export a.pdf --export b.png --export-option dpi=300 a.vsz b.vsz
```

- `--export FILE` (one for each document) exports without a window and
  exits: 0 when done, 1 when an export failed, 2 for wrong options. The
  file's extension gives the format (`pdf`, `svg`, `emf`, `png`, `jpg`,
  `bmp`, `tiff`, `webp`); several pages go to PDF only. PNG, TIFF and
  WebP files are transparent by default (see `backcolor`). WebP is
  lossless with `quality=100`, and does not keep the resolution.
- `--export-option` values are the arguments of Veusz' `Export` command
  (`page=[0, 1]`, `dpi`, `antialias`, `quality`, `backcolor`), read as
  values and never run as Python. `color=False` (grey scale) is refused;
  `pdfdpi`, `svgdpi` and `svgtextastext` are accepted but change nothing
  (Feusz writes exact coordinates, and SVG text as text).
- A document that is a Python program is run only with `--unsafe-mode`
  or from a trusted folder; Veusz runs any document exported
  from the command line as Python. `--unsafe-mode` also trusts every
  document opened in a window, as in Veusz.
- Expressions in documents you have not trusted are also limited in what
  they can compute. Each evaluation stops after 10 seconds; set
  `FEUSZ_UNTRUSTED_TIMEOUT` before starting Feusz to change this. Arrays,
  ranges and repeated sequences larger than about four million elements,
  or than the document's own data, are refused before they are made.
  Integers beyond 63 bits become floats, and string formatting with `%`
  is refused. Trust the document to lift these limits.
- Export from the export dialog runs in the background on a copy of the
  document, with a **Cancel** button. Cancelling stops the rendering and
  any Python evaluation it is waiting for.
- `--translation` loads a translation (a `.qm` file, or a language Feusz
  has, such as `ja`). `--veusz-plugin` is accepted, but plugins are not
  loaded from files yet (Feusz says so).
  Veusz' `--listen` and `--quiet` (veusz_listen) are not kept:
  use `feusz.embed` from Python.
- Documents opened from the Finder or the Dock (macOS) while Feusz runs
  go into a window that has no document yet, or else a new one.
- On Windows, messages go to the console Feusz was started from; as for
  any windowed program, `cmd` does not wait for it unless it is started
  with `start /wait` or from a script.

### Translations

Feusz carries Veusz' translations (`translations/feusz_<language>.ts`)
and builds them in when Qt's Linguist tools are installed. Choose the
language in Edit > Preferences > View (or `--translation ja`); a `.qm`
file of one's own may be given instead, as in Veusz. To bring the
translations up to date after Feusz' texts change:

```sh
python tools/spec_extract/extract_spec_texts.py   # when spec/*.json changed
cmake --build build --target update_translations
python tools/translations/import_veusz.py <veusz>/translation
cmake --build build --target update_translations
```

The settings' names and descriptions shown come from the widget specs;
`extract_spec_texts.py` lists them in `src/app/spectexts.cpp` for lupdate.
lupdate adds Feusz' new texts, `import_veusz.py` fills those without a
translation with Veusz' own translation of the same text, and lupdate
again writes the files in Qt's form. Texts Feusz added are left for
translators (Qt Linguist).

### Program packages

Feusz installs as a program that runs on its own, with the Python it
embeds and numpy (`cmake/FeuszPackaging.cmake`):

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DFEUSZ_BUNDLE_PYTHON=ON
cmake --build build-release
cmake --install build-release --component app --prefix <dir>
cmake --install build-release --component bundled_python --prefix <dir>
python -I tools/packaging/smoke_test.py <dir>/bin/feusz.exe <outdir>   # optional check
```

The Python copied is the one Feusz was built with (with numpy installed
in it); Feusz finds it beside its program (`bin/python` on Windows,
`Contents/Resources/python` in the macOS bundle, `lib/feusz/python` on
Linux), and `FEUSZ_PYTHONHOME` overrides it (a Python of the same version).
To use other Python packages in Feusz, such as iminuit, install them with
the same version of Python into the folder of your own that Help > Python
Diagnostics names:

```sh
python3.13 -m pip install --target "<folder>" iminuit
```

Feusz looks there last, when it starts. The workflow
`.github/workflows/release.yml` makes the packages on GitHub Actions: a
zip for Windows (x64), disk images for macOS (`arm64` for Apple silicon,
`x86_64` for Intel) and an AppImage for Linux (x86_64), each checked by `smoke_test.py`; a tag `v*`
makes a draft release of them. They are not signed yet, so Windows
SmartScreen and macOS Gatekeeper warn on first start (on macOS: open it
with the context menu's Open). With the zip, the OLE plots are
registered with `bin\feusz_ole.exe -regserverperuser` (and removed with
`-unregserverperuser`) before deleting the folder.

### Python package (prototype)

`import feusz` builds documents with Veusz' commands from an ordinary
Python and draws them without a screen:

```python
import feusz
doc = feusz.Document()
doc.Add('page'); doc.To('page1'); doc.Add('graph'); doc.To('graph1')
doc.SetData('x', [1, 2, 3]); doc.SetData('y', [1, 4, 9])
doc.Add('xy', xData='x', yData='y')
doc.Export('plot.pdf')      # or .svg, .emf, .png, ...
```

Documents made this way are trusted: their expressions may use all of
Python. Those read with `Load()` are not, unless you pass `trusted=True`.
A file that is a Python program (with loops or imports, for example) is
refused without `trusted=True`, and run with it. Veusz' `Load()` always
runs such files, so scripts that load them need the argument in Feusz.

To draw on other threads (a web server, a thread pool), call
`feusz.init_drawing()` on the main thread first.

`Export()` takes the options of Veusz' command; pictures are transparent
unless `backcolor` is given. Grey output (`color=False`), EPS and PostScript
are not supported. `Save(name, mode='hdf5')` or `mode='vsz'` chooses the format
whatever the name is.

Veusz' embedding interface is `feusz.embed` (`Embedded`, with `Root`
nodes); `feusz.embed.install_as_veusz()` lets programs that `import
veusz.embed` run unchanged. No window is shown yet.

A development build puts the package in `build/python` (add it to
`PYTHONPATH`). `pip wheel .` builds a wheel with scikit-build-core (pass
the Qt and vcpkg paths in `CMAKE_ARGS`); on Windows it holds the Qt,
HDF5 and C++ runtime libraries the package needs and Qt's plugins.
Build the Qt it bundles with `tools/wheel/build_qt.py`: its libraries
carry an infix (`Qt6Core_feusz.dll`), so `import feusz` works beside PyQt
or PySide in one Python; pass `-DFEUSZ_WHEEL_REQUIRE_QT_INFIX=ON` to
refuse any other Qt. Linux and macOS wheels (auditwheel, delocate) are
still to come.

### OLE plots (Windows prototype)

On Windows the build also makes `feusz_ole` (`-DFEUSZ_BUILD_OLE=OFF`
leaves it out), a small local OLE server (no ActiveQt) which lets Word,
PowerPoint and other OLE containers hold Feusz plots. Building never
registers it: run
`feusz_ole -regserverperuser` once (`-unregserverperuser` to remove it;
both also remove what the earlier ActiveQt prototype registered), then
use Insert > Object > "Feusz Plot".

- The plot's document is kept in the containing file and read as
  commands only, never as Python.
- The container shows the first page as vector EMF, drawn by the Feusz
  that edited the plot (with its expressions, function plots and fits
  evaluated there) and kept with the plot; `feusz_ole` itself evaluates
  nothing, and draws plots without such a presentation (new ones, and
  ones from before it) without expressions.
- The object's size is the page's; resizing it in the container scales
  it like a picture, and the page's own size is set in Feusz.
- Double-clicking opens the plot in the `feusz` beside `feusz_ole`,
  linked to the plot by a local socket (a named pipe, this user's only;
  `src/olelink`): each Save there puts the document and its picture into
  the plot, and says so only once the plot has taken it. If the container
  closes the document meanwhile, Feusz says that saves no longer reach it.
- Edit > Copy in Feusz also puts a plot on the clipboard that Word and
  PowerPoint paste as an object to edit: the part copied as a document of
  one page (`src/render/excerpt.h`). A page copied is that page; widgets of one
  page are their part of it, the rest hidden. Data read from files and
  pictures are put in the plot. Widgets of several pages give no plot.
  Other programs get its pictures too (EMF, PNG, a bitmap, made when
  pasted; SVG and Office's "PNG" only when there is no plot to embed, since
  Word and PowerPoint paste those rather than the plot: Copy as Image gives
  them). The status bar says when the plot is too large to embed, when
  feusz_ole is not registered or is gone, and when it is another Feusz's.
- The plot's storage carries its format's version (`src/olestorage`).
  Plots embedded by the ActiveQt prototype used another format and must
  be inserted again. Linking and in-place editing are not supported.

## Repository layout

| Path | Contents |
|---|---|
| `src/core` | Document model: widgets, settings, operations/undo, command interface |
| `src/render` | Drawing: pages to display lists, 3D scenes, and the export formats |
| `src/python` | Embedded CPython runtime (nanobind) |
| `src/pymodule` | The `feusz` Python package (`import feusz`) |
| `src/ole` | OLE plot prototype (native COM, Windows) |
| `src/olestorage` | How OLE stores plots, and the clipboard's objects (Windows) |
| `src/olelink` | The link between the OLE server and the Feusz editing a plot |
| `src/app` | Qt Widgets GUI |
| `translations/` | The translations of the GUI |
| `spec/` | Veusz compatibility specification (generated, see below) |
| `tools/spec_extract` | Extracts the spec from a Veusz source checkout |
| `tools/packaging`, `packaging/`, `cmake/` | Program packages: bundling Python, the smoke test, the Linux desktop entry and file types |
| `tools/ci`, `tools/wheel`, `tools/translations` | Fuzzing and checks for CI, the wheel's Qt, importing Veusz' translations |
| `tests/` | Unit and GUI smoke tests |
| `tests/data/golden` | Veusz example documents with Veusz' own save output and setting values |
| `tests/data/selftests` | Documents of Veusz' self test with Veusz' renderings of them |
| `dev_log/` | The project's plan, knowledge and development log |

### The compatibility spec

`spec/veusz-4.2.1.json` lists every Veusz widget type with its full settings
tree (names, types, defaults, choices, stylesheet links) and the command
signatures. It is generated from the reference implementation and drives
the Feusz document model:

```sh
QT_QPA_PLATFORM=offscreen python tools/spec_extract/extract_veusz_spec.py \
    /path/to/veusz-checkout spec/veusz-4.2.1.json
```

(Requires Python with PyQt6 and numpy; Veusz' C++ extensions need not be built.)

`tools/spec_extract/make_golden.py` likewise loads every example bundled
with Veusz in Veusz itself and records what it saves and the resolved value
of every setting; `test_golden` checks that Feusz reproduces both exactly.
`tools/spec_extract/copy_selftests.py` copies the documents of Veusz' self
test; `test_render` compares Feusz' rendering of them and of the examples
with Veusz' own. Veusz' self test leaves out its 3D examples and
`mathml.vsz`; `tools/spec_extract/make_selftests.py` renders them with a
Veusz build whose C++ helpers are built, with the self test's settings
(`--check` first confirms that build reproduces Veusz' shipped references).
It also renders documents that cannot be published, such as your own:
write their references to a folder (`make_selftests.py <veusz> <dir>
<documents>`, the documents in `<dir>` or its parent) and set
`FEUSZ_COMPARE_EXTRA=<dir>` when running `test_render`. They are compared
and reported (`FEUSZ_COMPARE_VERBOSE=1` for each one), but never fail the
test.

## License

Feusz is free software, licensed under the GNU General Public License
version 3 or later (see [LICENSE](LICENSE)).

Feusz is derived from Veusz, Copyright © 2003-2025 Jeremy Sanders and
contributors, which is licensed under the GPL version 2 or later.
Third-party components keep their own licenses; see
[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
