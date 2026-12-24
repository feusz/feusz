# SPDX-License-Identifier: GPL-3.0-or-later
"""`import feusz` from an ordinary Python (plan D4 ②, Phase B): a document
built with Veusz' commands, with an expression, saved, loaded and drawn."""

import os
import math
import sys
import tempfile
import unittest

import feusz


class TestModule(unittest.TestCase):
    def make(self):
        doc = feusz.Document()
        doc.Add("page")
        doc.To("page1")
        doc.Add("graph")
        doc.To("graph1")
        doc.SetData("x", [1, 2, 3])
        doc.SetData("y", [1, 4, 9])
        doc.Add("xy", xData="x", yData="y")
        # (an expression: evaluated by the Python running this)
        doc.Add("function", function="x**2")
        return doc

    def test_nodes_compared(self):
        from feusz.embed import Embedded
        g = Embedded("nodes", hidden=True)
        page = g.Root.Add("page")
        graph = page.Add("graph")
        self.assertTrue(page == g.Root.page1)
        self.assertFalse(page != g.Root.page1)
        self.assertTrue(page != graph)
        for other in (None, 3, "page1"):
            self.assertFalse(page == other)
            self.assertTrue(page != other)
        self.assertNotIn(page, [None, "a"])

    def test_commands(self):
        doc = self.make()
        self.assertEqual(doc.Get("/page1/graph1/xy1/xData"), "x")
        self.assertEqual(doc.GetData("y")[0].tolist() if hasattr(doc.GetData("y")[0], "tolist")
                         else list(doc.GetData("y")[0]), [1.0, 4.0, 9.0])
        self.assertEqual(doc.page_count, 1)
        with self.assertRaises(RuntimeError):
            doc.Set("/page1/graph1/nothing/x", 1)
        with self.assertRaises(AttributeError):
            doc.lowercase

    # (Feusz, dataset hierarchy H1) a dataset in a folder: kept by its
    # canonical name, found by any spelling, in expressions too
    def test_folder_names(self):
        doc = feusz.Document()
        doc.SetData("/grp/x", [1, 2, 3])
        self.assertEqual(doc.GetDatasets(), ["grp/x"])
        self.assertEqual(list(doc.GetData("/grp/x")[0]), [1.0, 2.0, 3.0])
        doc.SetDataExpression("y", "`/grp/x`*2 + `grp//x`")
        self.assertEqual(list(doc.GetData("y")[0]), [3.0, 6.0, 9.0])
        with self.assertRaises(RuntimeError):
            doc.SetData(" / ", [1])

    # a failed expression makes an empty dataset, as in Veusz, but says why
    def test_failed_expressions_warn(self):
        import warnings
        d = self.make()

        def warned(f, *texts):
            with warnings.catch_warnings(record=True) as caught:
                warnings.simplefilter("always")
                f()
            self.assertEqual(len(caught), len(texts), [str(w.message) for w in caught])
            for w, text in zip(caught, texts):
                self.assertIs(w.category, RuntimeWarning)
                self.assertIn(text, str(w.message))
                self.assertEqual(w.filename, __file__) # (not Feusz' own)

        warned(lambda: d.SetDataExpression("a", "x*2"))
        warned(lambda: d.SetDataExpression("a", "nosuch+1"), "nosuch")
        warned(lambda: d.SetDataExpression("a", "x+*2"), "x+*2")
        # linked: told when used, not when defined
        warned(lambda: d.SetDataExpression("l", "later*2", linked=True))
        warned(lambda: d.GetData("l"), "later")
        warned(lambda: d.CreateHistogram("x", "b", "h", binparams=(10**10, "Auto", "Auto", False)))
        warned(lambda: d.GetData("h"), "at most 10000000")
        # as an error, if the program wants it
        with warnings.catch_warnings():
            warnings.simplefilter("error")
            with self.assertRaises(RuntimeWarning):
                d.SetDataExpression("a", "nosuch+1")
        # drawn by a widget that shows nothing without data
        d.To("/page1/graph1")
        d.Add("bar", lengths=("h",))
        with warnings.catch_warnings(record=True) as caught:
            warnings.simplefilter("always")
            d.svg()
        self.assertTrue(any("at most 10000000" in str(w.message) and w.filename == __file__
                            for w in caught), [str(w) for w in caught])
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "bad.vsz")
            with open(path, "w") as f:
                f.write("SetDataExpression('a', 'nosuch+1')\n"
                        "ImportFile('missing.dat', 'x', linked=True)\n")
            warned(lambda: d.Load(path), "Line 1: Dataset 'a'", "missing.dat", "kept")

    # in a file of commands, and in one that is a program
    def test_load_not_utf8(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "latin.vsz")
            for start in (b"", b"import math\n"):
                with open(path, "wb") as f:
                    f.write(start + b"Add('page')\nSet('page1/notes', 'caf\xe9')\n")
                line = 2 + start.count(b"\n")
                with self.assertWarnsRegex(RuntimeWarning, "Line %i is not valid UTF-8" % line):
                    d = feusz.Document(path, trusted=bool(start))
                self.assertEqual(d.Get("/page1/notes"), "caf\ufffd")

    # plan D22: a document made by the program is trusted, a file it loads
    # only if asked
    def test_trust(self):
        import warnings
        from feusz.embed import Embedded
        for d in (feusz.Document(), Embedded("t", hidden=True)):
            with warnings.catch_warnings():
                warnings.simplefilter("error")
                self.assertTrue(d.trusted)
                d.SetData("b", [1, 2, 3])
                d.SetDataExpression("m", "b.mean() + b")
                d.SetDataExpression("l", "[v*2 for v in b]", linked=True)
                d.AddCustom("import", "os", "getcwd")
                d.SetDataExpression("n", "len(getcwd())*0 + b")
                self.assertEqual(list(d.GetData("m")[0]), [3., 4., 5.])
                self.assertEqual(list(d.GetData("l")[0]), [2., 4., 6.])
                self.assertEqual(list(d.GetData("n")[0]), [1., 2., 3.])
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "e.vsz")
            with open(path, "w") as f:
                f.write("SetData('b', [1, 2, 3])\n"
                        "SetDataExpression('m', 'b.mean() + b')\n"
                        "SetDataExpression('l', 'b.mean() + b', linked=True)\n")
            # loading into a trusted document does not trust the file
            with self.assertWarnsRegex(RuntimeWarning, "Line 2: Dataset 'm'.*unsafe"):
                d.Load(path)
            self.assertFalse(d.trusted)
            self.assertEqual(list(d.GetData("m")[0]), [])
            with self.assertWarnsRegex(RuntimeWarning, "unsafe"):
                self.assertEqual(list(d.GetData("l")[0]), [])
            with warnings.catch_warnings():
                warnings.simplefilter("error")
                d.Load(path, trusted=True)
                for doc in (d, feusz.Document(path, trusted=True)):
                    self.assertTrue(doc.trusted)
                    self.assertEqual(list(doc.GetData("m")[0]), [3., 4., 5.])
                    self.assertEqual(list(doc.GetData("l")[0]), [3., 4., 5.])
            # a file that cannot be loaded changes nothing
            with open(path, "w") as f:
                f.write("Set('wrong', 2)\n")
            with self.assertRaises(RuntimeError):
                d.Load(path)
            self.assertTrue(d.trusted)
            self.assertEqual(list(d.GetData("m")[0]), [3., 4., 5.])

    # plan D24: a file that is a Python program is run only if trusted
    def test_python_programs(self):
        from feusz.embed import Embedded
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "program.vsz")
            ran = os.path.join(tmp, "ran")
            with open(path, "w") as f:
                f.write("open(%r, 'w').close()\nfor i in range(2):\n    Add('page')\n" % ran)
            for d in (feusz.Document(), Embedded("t", hidden=True)):
                d.SetData("kept", [1])
                with self.assertRaisesRegex(RuntimeError, "Python program.*trusted=True"):
                    d.Load(path)
                with self.assertRaisesRegex(RuntimeError, "Python program.*trusted=True"):
                    feusz.Document(path)
                self.assertFalse(os.path.exists(ran))
                self.assertEqual(list(d.GetDatasets()), ["kept"])
                self.assertTrue(d.trusted)
                d.Load(path, trusted=True)
                self.assertTrue(os.path.exists(ran) and d.trusted)
                self.assertEqual(list(d.GetChildren("/")), ["page1", "page2"])
                os.remove(ran)
            # an error in the program is reported as before
            with open(path, "w") as f:
                f.write("import math\nAdd('nothing')\n")
            with self.assertRaisesRegex(RuntimeError, "Line 2"):
                feusz.Document(path, trusted=True)

    def test_dotted_folder_rename(self):
        d = feusz.Document()
        d.SetData("run/x", [2., 5.], symerr=[1., 2.])
        d.SetDataExpression("result", "run.x + run.x_serr", linked=True)
        d.RenameFolder("run", "archive/first")
        self.assertEqual(list(d.GetData("result")[0]), [3., 7.])
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "renamed.fsz")
            d.Save(path)
            d = feusz.Document(path)
            self.assertEqual(list(d.GetData("result")[0]), [3., 7.])
        d.SetData("archive/first/x", [5., 8.], symerr=[2., 3.])
        self.assertEqual(list(d.GetData("result")[0]), [7., 11.])

    def test_folder_commands(self):
        # (Feusz, dataset hierarchy H5)
        doc = feusz.Document()
        doc.SetData("run1/x", [1, 2])
        doc.SetData("run2/x", [3, 4])
        self.assertEqual(list(doc.GetFolders()), ["run1", "run2"])
        self.assertEqual(list(doc.GetDatasets(folder="run2")), ["run2/x"])
        doc.RenameFolder("run2", "old/run2")
        self.assertEqual(list(doc.GetDatasets("old", recursive=True)), ["old/run2/x"])
        doc.MoveDatasets(["run1/x"], "old")
        doc.DeleteFolder("old/run2")
        self.assertEqual(list(doc.GetDatasets()), ["old/x"])

    def test_drawing(self):
        doc = self.make()
        svg = doc.svg()
        self.assertIn("<svg", svg)
        self.assertGreater(svg.count("<path"), 5)
        self.assertEqual(doc._repr_svg_(), svg)
        with self.assertRaisesRegex(RuntimeError, "DPI"):
            doc.png(dpi=1e6)
        self.assertTrue(doc.png(dpi=30).startswith(b"\x89PNG"))
        self.assertEqual(doc._repr_png_(), doc.png())
        # nothing to show
        self.assertIsNone(feusz.Document()._repr_svg_())
        self.assertIsNone(feusz.Document()._repr_png_())
        with tempfile.TemporaryDirectory() as tmp:
            for ext in ("png", "pdf", "svg", "emf"):
                path = os.path.join(tmp, "plot." + ext)
                doc.Export(path, dpi=30)
                self.assertGreater(os.path.getsize(path), 100, ext)
            with self.assertRaises(IndexError):
                doc.Export(os.path.join(tmp, "x.png"), page=3)

    def test_wrong_dpi(self):
        doc = self.make()
        with tempfile.TemporaryDirectory() as tmp:
            for dpi in (0, -1, float("nan"), float("inf")):
                with self.assertRaisesRegex(ValueError, "dpi must be a positive number, not"):
                    doc.png(dpi=dpi)
                with self.assertRaisesRegex(ValueError, "dpi must be a positive number, not"):
                    doc.Export(os.path.join(tmp, "a.png"), dpi=dpi)
            self.assertEqual(os.listdir(tmp), [])

    def test_version(self):
        self.assertRegex(feusz.__version__, r"^\d+\.\d+\.\d+")
        # the wheel's own version, given separately
        project = os.path.join(os.path.dirname(__file__), "..", "..", "pyproject.toml")
        if os.path.exists(project):
            import tomllib
            with open(project, "rb") as f:
                self.assertEqual(tomllib.load(f)["project"]["version"], feusz.__version__)

    def test_colormap(self):
        import numpy
        from feusz.embed import Embedded
        for doc in (feusz.Document(), Embedded(hidden=True)):
            grey = doc.GetColormap("grey")
            self.assertIsInstance(grey, numpy.ndarray)
            self.assertEqual((grey.shape, grey.dtype), ((256, 4), numpy.uint8))
            self.assertEqual(grey[0].tolist(), [0, 0, 0, 255])
            self.assertEqual(grey[-1].tolist(), [255, 255, 255, 255])
            two = doc.GetColormap("grey", invert=True, nvals=2)
            self.assertEqual(two.tolist(), [[255, 255, 255, 255], [0, 0, 0, 255]])
            self.assertEqual(doc.GetColormap("grey", nvals=1).shape, (1, 4))
            with self.assertRaises(RuntimeError):
                doc.GetColormap("grey", nvals=0)

    def test_save_load(self):
        doc = self.make()
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "doc.vsz")
            doc.Save(path)
            back = feusz.Document(path)
            self.assertEqual(back.Get("/page1/graph1/function1/function"), "x**2")
            self.assertEqual(back.svg().count("<path"), doc.svg().count("<path"))

    def test_round_trip_values_and_atomic_load(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "values.fsz")
            d = feusz.Document()
            values = [1e7, 10000001., math.nextafter(1., 2.), 1.23456789123456]
            d.SetData("x", values, symerr=values)
            d.SetData("a/`b", values)
            d.SetData("empty", [])
            d.Save(path)
            d.Set("/width", "31cm")
            d.Load(path)
            self.assertEqual(d.Get("/width"), feusz.Document().Get("/width"))
            self.assertEqual(list(d.GetData("x")[0]), values)
            self.assertEqual(list(d.GetData("x")[1]), values)
            self.assertEqual(list(d.GetData("a/`b")[0]), values)
            self.assertEqual(list(d.GetData("empty")[0]), [])
            with open(path, "w", encoding="utf-8") as stream:
                stream.write("Add('page')\nSet('wrong', 2)\n")
            with self.assertRaises(RuntimeError):
                d.Load(path)
            self.assertEqual(list(d.GetData("x")[0]), values)
            d.Add("page")
            self.assertEqual(d.page_count, 1)

    def test_oversized_range_preserves_data(self):
        doc = feusz.Document()
        doc.SetData("x", [5., 6., 7.])
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "overflow.fsz")
            with open(path, "w", encoding="utf-8") as f:
                f.write("SetDataRange('x', 4294967298, (0, 1))\n")
            with self.assertRaisesRegex(RuntimeError, "out of range"):
                doc.Load(path)
        self.assertEqual(list(doc.GetData("x")[0]), [5., 6., 7.])

    def test_export_collision(self):
        d = feusz.Document()
        d.Add("page", name="A")
        d.Add("page", name="a")
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "%PAGENAME%.png")
            with self.assertRaisesRegex(RuntimeError, "same file"):
                d.Export(path, page=[0, 1, 0], dpi=30)
            self.assertEqual(os.listdir(tmp), [])
            if sys.platform in ("win32", "darwin"):
                with self.assertRaisesRegex(RuntimeError, "same file"):
                    d.Export(path, page=[0, 1], dpi=30)
                self.assertEqual(os.listdir(tmp), [])
            d.Export(os.path.join(tmp, "%PAGE%.png"), page=[0, 1], dpi=30)
            self.assertEqual(sorted(os.listdir(tmp)), ["1.png", "2.png"])

    def test_export_page_names(self):
        # a page's name is not a path
        d = feusz.Document()
        for name in ("..\\escaped", "a:b", "NUL"):
            d.Add("page", name=name)
        with tempfile.TemporaryDirectory() as tmp:
            sub = os.path.join(tmp, "sub")
            os.mkdir(sub)
            d.Export(os.path.join(sub, "%PAGENAME%.png"), page=[0, 1, 2], dpi=30)
            self.assertEqual(os.listdir(tmp), ["sub"])
            self.assertEqual(sorted(os.listdir(sub)), [".._escaped.png", "_NUL.png", "a_b.png"])

    def test_strict_export(self):
        d = self.make()
        d.Add("xy", xData="x", yData="missing_y")
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "series.svg")
            with self.assertRaisesRegex(RuntimeError, "xy2.*missing_y"):
                d.Export(path, strict=True)
            self.assertFalse(os.path.exists(path))
            with self.assertWarnsRegex(RuntimeWarning, "missing_y"):
                d.Export(path)
            self.assertTrue(os.path.exists(path))
            d.Set("xy2/hide", True)
            d.Export(path, strict=True)

    def test_hdf5_documents(self):
        doc = self.make()
        with tempfile.TemporaryDirectory() as tmp:
            for ext in (".fszh5", ".vszh5"):
                path = os.path.join(tmp, "doc" + ext)
                try:
                    doc.Save(path)
                except RuntimeError as exc:
                    if "without HDF5" in str(exc):
                        self.skipTest(str(exc))
                    raise
                with open(path, "rb") as stream:
                    self.assertEqual(stream.read(8), b"\x89HDF\r\n\x1a\n")
                back = feusz.Document(path)
                self.assertEqual(list(back.GetData("y")[0]), [1, 4, 9])
                self.assertEqual(back.svg().count("<path"), doc.svg().count("<path"))

    def test_export_pages(self):
        doc = self.make()
        doc.Add("page", widget="/")
        with tempfile.TemporaryDirectory() as tmp:
            # (Veusz Export: a list of pages; one file each with %PAGE%)
            doc.Export(os.path.join(tmp, "p%PAGE%.png"), page=[0, 1], dpi=20)
            self.assertEqual(sorted(os.listdir(tmp)), ["p1.png", "p2.png"])
            doc.Export(os.path.join(tmp, "both.pdf"), page=[0, 1])
            with open(os.path.join(tmp, "both.pdf"), "rb") as f:
                pdf = f.read()
            self.assertIn(b"/Count 2", pdf)
            with self.assertRaises(NotImplementedError):
                doc.Export(os.path.join(tmp, "x.svg"), color=False)

    def test_export_options(self):
        # (as `feusz --export-option`, and Veusz' Export)
        doc = feusz.Document()
        doc.Add("page")
        with tempfile.TemporaryDirectory() as tmp:
            def pixel(**options):
                path = os.path.join(tmp, "a.png")
                doc.Export(path, dpi=20, **options)
                return _first_pixel(path)
            # (Veusz' default: transparent. "#ffffff00" is yellow to Qt)
            self.assertEqual(pixel()[3], 0)
            self.assertEqual(pixel(backcolor="#ff0000ff"), (255, 0, 0, 255))
            self.assertEqual(pixel(backcolor="blue")[:3], (0, 0, 255))
            doc.AddCustom("color", "mine", "#102030")
            self.assertEqual(pixel(backcolor="mine")[:3], (0x10, 0x20, 0x30))
            with self.assertRaisesRegex((ValueError, RuntimeError), "not a colour"):
                pixel(backcolor="nothing")
            doc.Export(os.path.join(tmp, "a.pdf"), pdfdpi=300)
            doc.Export(os.path.join(tmp, "a.svg"), svgdpi=72)
            for wrong in ({"pdfdpi": 0}, {"svgdpi": -1}, {"quality": 101}, {"quality": -1},
                          {"quality": 2.5}, {"pdfdpi": float("nan")}):
                with self.assertRaises(ValueError, msg=wrong):
                    pixel(**wrong)
            for name in ("a.eps", "a.PS"):
                with self.assertRaisesRegex(RuntimeError, "PDF or SVG"):
                    doc.Export(os.path.join(tmp, name))

    def test_save_mode(self):
        doc = self.make()
        with tempfile.TemporaryDirectory() as tmp:
            for name, mode, magic in (("a.fszh5", "vsz", b"# F"), ("b.fsz", None, b"# F")):
                path = os.path.join(tmp, name)
                doc.Save(path, mode=mode)
                with open(path, "rb") as f:
                    self.assertEqual(f.read(3), magic)
                self.assertEqual(feusz.Document(path).GetChildren("/"), ["page1"])
            with self.assertRaisesRegex(ValueError, "mode"):
                doc.Save(os.path.join(tmp, "c.fsz"), mode="zip")
            self.assertFalse(os.path.exists(os.path.join(tmp, "c.fsz")))
            path = os.path.join(tmp, "d.fsz")
            try:
                doc.Save(path, mode="hdf5")
            except RuntimeError as exc:
                self.skipTest(str(exc)) # (built without HDF5)
            with open(path, "rb") as f:
                self.assertEqual(f.read(4), b"\x89HDF")
            self.assertEqual(feusz.Document(path).GetChildren("/"), ["page1"])

    def test_data_queries(self):
        doc = feusz.Document()
        doc.SetData("x", [1, 2])
        doc.SetDataText("t", ["a"])
        doc.SetData2D("g", [[1, 2, 3], [4, 5, 6]], xrange=(0, 6), yrange=(2, 4))
        doc.SetData2D("c", [[1, 2, 3], [4, 5, 6]], xcent=[1, 3, 5], ycent=[0, 1])
        doc.SetDataND("n", [[[1, 2]], [[3, 4]]])
        self.assertEqual([doc.GetDataType(n) for n in ("x", "t", "g", "no")],
                         ["1d", "text", "2d", None])
        self.assertEqual(doc.GetData("g"), ([[1, 2, 3], [4, 5, 6]], (0, 6), (2, 4)))
        self.assertEqual(doc.GetData("c")[1:], ((0, 6), (-0.5, 1.5)))
        self.assertEqual(doc.GetData("n"), [[[1, 2]], [[3, 4]]])
        for wrong in (3, [[1, 2], [3]], [[1], 2], [1, [2]], "ab"):
            with self.assertRaises(RuntimeError, msg=wrong):
                doc.SetDataND("w", wrong)
        self.assertIsNone(doc.GetDataType("w"))
        import datetime
        times = [datetime.datetime(2008, 12, 31, 12), datetime.datetime(2026, 1, 2, 3, 4, 5, 500000)]
        doc.SetDataDateTime("d", times)
        self.assertEqual(doc.GetDataType("d"), "datetime")
        self.assertEqual(doc.GetData("d"), times)
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "a.vsz")
            doc.Save(path)
            back = feusz.Document(path)
            self.assertEqual(back.GetData("d"), times)
            self.assertEqual(back.GetData("n"), doc.GetData("n"))

    def test_reload(self):
        doc = feusz.Document()
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "a.dat")
            for values in ("1\n2\n", "5\n6\n7\n"):
                with open(path, "w", encoding="utf-8") as f:
                    f.write(values)
                if values.startswith("1"):
                    doc.ImportFile(path, "x", linked=True)
            self.assertEqual(doc.ReloadData(), (["x"], {"x": 0}))
            self.assertEqual(list(doc.GetData("x")[0]), [5, 6, 7])

    def test_export_tiff_webp(self):
        doc = self.make()
        with tempfile.TemporaryDirectory() as tmp:
            for ext, magic in (("tiff", (b"II*\0", b"MM\0*")), ("webp", (b"RIFF",))):
                path = os.path.join(tmp, "a." + ext)
                try:
                    doc.Export(path, dpi=50)
                except RuntimeError as exc:
                    # (a Qt without its Image Formats module)
                    if "Unknown export format" in str(exc) and (
                            "FEUSZ_REQUIRE_IMAGE_FORMATS" not in os.environ):
                        self.skipTest(str(exc))
                    raise
                with open(path, "rb") as f:
                    self.assertIn(f.read(4), magic)

    def test_svg_text(self):
        doc = self.make()
        doc.Set("x/label", "Time")
        with tempfile.TemporaryDirectory() as tmp:
            files = []
            for text in (True, False):
                path = os.path.join(tmp, "a.svg")
                doc.Export(path, svgtextastext=text)
                with open(path, encoding="utf-8") as f:
                    files.append(f.read())
            self.assertRegex(files[0], "<text [^>]*>Time</text>")
            self.assertEqual(files[0], files[1])


class TestFit(unittest.TestCase):
    """(Feusz, plan §8.4) fitting through Action('fit'), and the fit's
    statistics named as lmfit's"""

    def fit_case(self, y, errors=None, x=None, **kwargs):
        d = feusz.Document()
        d.Add("page")
        d.To("page1")
        d.Add("graph")
        d.To("graph1")
        d.SetData("x", x if x is not None else list(range(len(y))))
        d.SetData("y", y, symerr=errors)
        d.Add("fit", xData="x", yData="y", fitter="lm", **kwargs)
        return d

    def test_weighted_constant_baseline(self):
        d = self.fit_case([-10, 10, 20], defErrType="relative", defErr=0.1)
        self.assertEqual(d.FitStatistics("fit1")["weights"], [1., 1., 0.5])
        d = self.fit_case([0, 10, 10], [1, 10, 10], function="a+0*x", values={"a": 1.})
        d.Action("fit", widget="fit1")
        self.assertAlmostEqual(d.FitStatistics("fit1")["rsquared"], 0., places=8)

    def test_weighted_r_squared_units(self):
        for scale in (1., 1e150):
            d = self.fit_case([-1e10 * scale, 0., 1e10 * scale], [scale] * 3,
                              function="a+0*x", values={"a": 0.})
            st = d.FitStatistics("fit1")
            self.assertAlmostEqual(st["chisqr"] / 2e20, 1.)
            self.assertAlmostEqual(st["rsquared"], 0.)

    def test_fit_masks_and_errors(self):
        d = self.fit_case([0, 1, 2, 3, 4], x=[100, 110, 120, 130, 140],
                          variable="y", function="a+b*y", fitMin=1., fitMax=3.)
        self.assertEqual(d.FitStatistics("fit1")["ndata"], 3)
        for d in (self.fit_case([1, math.nan, math.nan]),
                  self.fit_case([1, 2, 3], [1, 0, 1])):
            before = d.Get("fit1/values")
            with self.assertRaises(RuntimeError):
                d.FitStatistics("fit1")
            with self.assertRaises(RuntimeError):
                d.Action("fit", widget="fit1")
            self.assertEqual(d.Get("fit1/values"), before)
        d = self.fit_case([1, 2])
        self.assertEqual(d.FitStatistics("fit1")["redchi"], -1.)

    def test_fit_statistics(self):
        d = feusz.Document()
        d.Add('page')
        d.To('page1')
        d.Add('graph')
        d.To('graph1')
        d.SetData('xd', [0, 1, 2, 3, 4, 5])
        d.SetData('yd', [1.1, 2.9, 5.2, 6.8, 9.1, 11.0], symerr=[0.5] * 6)
        d.Add('fit', name='fit1', xData='xd', yData='yd', fitter='lm')
        d.Action('fit', widget='fit1')
        values = d.Get('fit1/values')
        self.assertAlmostEqual(values['b'], 1.9914, places=3)
        st = d.FitStatistics('fit1')
        self.assertEqual(st['var_names'], ['a', 'b'])
        self.assertEqual((st['ndata'], st['nvarys'], st['nfree']), (6, 2, 4))
        self.assertAlmostEqual(st['chisqr'], d.Get('fit1/chi2'), places=6)
        self.assertAlmostEqual(st['redchi'], d.Get('fit1/redchi2'), places=6)
        self.assertAlmostEqual(st['rsquared'], 0.99846, places=4)
        self.assertGreater(st['params']['b']['stderr'], 0)
        self.assertAlmostEqual(st['correl']['a']['b'], -15 / (55 * 6) ** 0.5, places=4)
        self.assertEqual(len(st['residual']), 6)
        band = d.FitBand('/page1/graph1/fit1', [0, 2.5, 5])
        # (narrowest at the data's centre)
        self.assertLess(band[1], band[0])
        self.assertLess(band[1], band[2])
        pred = d.FitBand('fit1', [2.5], prediction=True)
        self.assertGreater(pred[0], band[1])
        # nothing of this in the document
        with tempfile.TemporaryDirectory() as tmp:
            name = os.path.join(tmp, 'fit.vsz')
            d.Save(name)
            with open(name, encoding='utf-8') as f:
                text = f.read()
        self.assertNotIn('stderr', text)
        self.assertNotIn('rsquared', text)


    def test_fixed_and_bounds(self):
        d = feusz.Document()
        d.Add('page')
        d.To('page1')
        d.Add('graph')
        d.To('graph1')
        d.SetData('xd', [0, 1, 2, 3, 4, 5])
        d.SetData('yd', [1.1, 2.9, 5.2, 6.8, 9.1, 11.0], symerr=[0.5] * 6)
        d.Add('fit', name='fit1', xData='xd', yData='yd', fitter='lm',
              values={'a': 0.5, 'b': 1.0}, fixed=['a'])
        d.Action('fit', widget='fit1')
        values = d.Get('fit1/values')
        self.assertEqual(values['a'], 0.5)
        # the least-squares slope through (x, y - 0.5)
        self.assertAlmostEqual(values['b'], 2.1382, places=3)
        self.assertEqual(d.Get('fit1/dof'), 5)
        st = d.FitStatistics('fit1')
        self.assertEqual(st['var_names'], ['b'])
        self.assertEqual(st['nvarys'], 1)
        self.assertIsNone(st['params']['a']['stderr'])
        self.assertFalse(st['params']['a']['vary'])
        self.assertEqual(len(st['covar']), 1)

        d.Set('fit1/fixed', [])
        d.Set('fit1/upperBounds', {'b': 1.9})
        d.Set('fit1/lowerBounds', {'a': 0.0})
        d.Action('fit', widget='fit1')
        values = d.Get('fit1/values')
        self.assertLessEqual(values['b'], 1.9)
        self.assertGreater(values['b'], 1.89)
        self.assertGreaterEqual(values['a'], 0.0)
        with self.assertRaises(Exception):
            d.Set('fit1/lowerBounds', {'c': 0.0})
            d.Action('fit', widget='fit1')


class TestImplicit(unittest.TestCase):
    """(Feusz, plan §8.4) the implicit widget: drawn, saved and read back"""

    def test_round_trip(self):
        d = feusz.Document()
        d.Add('page')
        d.To('page1')
        d.Add('graph')
        d.To('graph1')
        d.Add('implicit', name='c', function='x**2 - y', precision='quadtree')
        self.assertIn('<path', d.svg(0))
        with tempfile.TemporaryDirectory() as tmp:
            name = os.path.join(tmp, 'implicit.vsz')
            d.Save(name)
            e = feusz.Document(name)
        self.assertEqual(e.WidgetType('/page1/graph1/c'), 'implicit')
        self.assertEqual(e.Get('/page1/graph1/c/precision'), 'quadtree')
        self.assertEqual(e.Get('/page1/graph1/c/function'), 'x**2 - y')


class TestEmbed(unittest.TestCase):
    """Veusz' embedding interface (plan §5.5)."""

    def test_embedded(self):
        from feusz.embed import Embedded
        g = Embedded("test", hidden=True)
        g.To(g.Add("page"))
        graph = g.Root.page1.Add("graph")
        self.assertEqual(graph.path, "/page1/graph1")
        graph.x.label.val = "Time"
        self.assertEqual(g.Get("/page1/graph1/x/label"), "Time")
        self.assertEqual(graph.x.label.val, "Time")
        self.assertEqual(graph.widgettype, "graph")
        self.assertIn("x", graph.childnames_widgets)
        self.assertEqual([w.name for w in g.Root.WalkWidgets("axis")], ["x", "y"])
        with self.assertRaises(AttributeError):
            g.Root.page1.nothing
        graph.Rename("plot")
        self.assertEqual(g.Root.page1.childnames_widgets, ["plot"])
        # a second view: the same document
        second = g.StartSecondView()
        self.assertEqual(second.Get("/page1/plot/x/label"), "Time")
        g.Zoom(2)
        g.ForceUpdate()
        self.assertFalse(g.IsClosed())
        with self.assertRaisesRegex(NotImplementedError, "window"):
            g.GetClick()
        with self.assertRaisesRegex(NotImplementedError, "PDF"):
            g.Print()
        import contextlib
        import io
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            g.List("/page1")
        self.assertEqual(out.getvalue().split(), ["plot", "graph"])
        g.WaitForClose()
        self.assertEqual(g._apiVersion(), 2)
        with tempfile.TemporaryDirectory() as tmp:
            g.Export(os.path.join(tmp, "plot.svg"))
            self.assertTrue(os.path.exists(os.path.join(tmp, "plot.svg")))
        g.SetData("x", [1])
        g.Wipe()
        self.assertEqual(second.GetChildren("/"), [])
        self.assertEqual(g.GetDatasets(), [])
        g.To(g.Add("page"))
        self.assertEqual(g.CurrentPath(), "/page1")

    def test_compatlevel(self):
        from feusz.embed import Embedded
        with tempfile.TemporaryDirectory() as tmp:
            for given, level in ((None, 0), (0, 0), (1, 1), (-1, 1)):
                g = Embedded(hidden=True, **({} if given is None else {"compatlevel": given}))
                g.To(g.Add("page"))
                g.To(g.Add("graph"))
                xy = g.Root.page1.graph1.Add("xy")
                # (a default that Veusz changed at level 1)
                self.assertEqual(xy.MarkerFill.newMarkerSizes.val, level == 1, given)
                path = os.path.join(tmp, "a.vsz")
                g.Save(path)
                with open(path, encoding="utf-8") as f:
                    self.assertIn("SetCompatLevel(%d)\n" % level, f.read())
        with self.assertRaisesRegex(RuntimeError, "level 9 is not supported"):
            Embedded(hidden=True, compatlevel=9)

    def test_window_warning(self):
        import warnings
        from feusz import embed
        embed._warned_window = False
        with warnings.catch_warnings(record=True) as caught:
            warnings.simplefilter("always")
            embed.Embedded()
            embed.Embedded()
        self.assertEqual(len(caught), 1)

    def test_as_veusz(self):
        import importlib.util
        from feusz import embed
        if importlib.util.find_spec("veusz") is not None:
            self.assertFalse(embed.install_as_veusz())
            return
        try:
            self.assertTrue(embed.install_as_veusz())
            import veusz.embed
            self.assertIs(veusz.embed.Embedded, embed.Embedded)
        finally:
            sys.modules.pop("veusz", None)
            sys.modules.pop("veusz.embed", None)


def _first_pixel(path):
    """The first pixel (red, green, blue, alpha) of a PNG file with 8 bits
    a channel."""
    import struct
    import zlib
    with open(path, "rb") as f:
        png = f.read()
    kind, data, at = png[25], b"", 8
    while at < len(png):
        size, = struct.unpack(">I", png[at:at + 4])
        if png[at + 4:at + 8] == b"IDAT":
            data += png[at + 8:at + 8 + size]
        at += size + 12
    row = zlib.decompress(data)
    channels = {2: 3, 6: 4}[kind]
    return tuple(row[1:1 + channels]) + ((255,) if channels == 3 else ())


def _has_infix_qt():
    folder = os.path.dirname(feusz.__file__)
    return any(name.startswith(("Qt6Core_", "libQt6Core_")) for name in os.listdir(folder))


class TestResourceFailures(unittest.TestCase):
    """33df658 #13: when the system refuses disk space or memory, saving and
    exporting fail with an error, the file saved before is kept whole and
    nothing partial is left. Each case runs in a child Python with a
    resource limit (Linux: RLIMIT_FSIZE stands for a full disk, RLIMIT_AS
    for memory that cannot be had)."""

    DISK = """
import os, resource, signal, sys
import feusz
signal.signal(signal.SIGXFSZ, signal.SIG_IGN)  # (writes then fail: EFBIG)
folder = sys.argv[1]
d = feusz.Document()
d.SetData('x', [i * 0.1 for i in range(200000)])
d.Add('page'); d.To('page1'); d.Add('graph'); d.To('graph1')
d.Add('xy', xData='x', yData='x', marker='none')
for ext in ('fsz', 'vsz', 'fszh5', 'vszh5'):
    path = os.path.join(folder, 'doc.' + ext)
    with open(path, 'wb') as f:
        f.write(b'the earlier save')
resource.setrlimit(resource.RLIMIT_FSIZE, (64 * 1024, 64 * 1024))
for ext in ('fsz', 'vsz', 'fszh5', 'vszh5'):
    path = os.path.join(folder, 'doc.' + ext)
    try:
        d.Save(path)
        print('saved', ext)
    except Exception as e:
        print('refused', ext)
    with open(path, 'rb') as f:
        print('kept' if f.read() == b'the earlier save' else 'lost', ext)
for ext in ('svg', 'pdf', 'png'):
    try:
        d.Export(os.path.join(folder, 'out.' + ext), dpi=600)
        print('exported', ext)
    except Exception as e:
        print('refused', ext)
print('files', sorted(os.listdir(folder)))
"""

    MEMORY = """
import resource, sys, os
import feusz
d = feusz.Document()
d.Add('page'); d.To('page1'); d.Add('graph')
# (about 400 MB of bitmap: under Feusz' 512 MiB limit, over what is left)
soft, hard = resource.getrlimit(resource.RLIMIT_AS)
with open('/proc/self/status') as f:
    vm = next(int(l.split()[1]) * 1024 for l in f if l.startswith('VmSize:'))
resource.setrlimit(resource.RLIMIT_AS, (vm + (200 << 20), hard))
path = os.path.join(sys.argv[1], 'big.png')
try:
    d.Export(path, dpi=1700)
    print('exported')
except Exception as e:
    print('refused', type(e).__name__)
print('file' if os.path.exists(path) else 'nofile')
"""

    def run_child(self, script):
        import subprocess
        folder = tempfile.mkdtemp()
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
        r = subprocess.run([sys.executable, "-c", script, folder], env=env,
                           capture_output=True, text=True, timeout=300)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])
        # (errors are Python's exceptions: HDF5 prints nothing of its own)
        self.assertNotIn("HDF5-DIAG", r.stderr)
        return r.stdout.split("\n")

    @unittest.skipUnless(sys.platform.startswith("linux"), "resource limits as on Linux")
    def test_disk_full(self):
        out = self.run_child(self.DISK)
        for ext in ("fsz", "vsz", "fszh5", "vszh5"):
            self.assertIn("refused " + ext, out)
            self.assertIn("kept " + ext, out)
        for ext in ("svg", "pdf", "png"):
            self.assertIn("refused " + ext, out)
        # nothing partial or temporary left: only the earlier saves
        self.assertIn("files ['doc.fsz', 'doc.fszh5', 'doc.vsz', 'doc.vszh5']", out)

    @unittest.skipUnless(sys.platform.startswith("linux"), "resource limits as on Linux")
    def test_memory_refused(self):
        out = self.run_child(self.MEMORY)
        self.assertTrue(any(line.startswith("refused") for line in out), out)
        self.assertIn("nofile", out)


class TestThreads(unittest.TestCase):
    # each in its own process, as Qt's application is made once in it (the
    # process crashed, in the drawing or at exit)
    SCRIPT = """
import threading
def draw():
    import feusz
    d = feusz.Document(); d.Add('page'); d.To('page1'); d.Add('graph')
    return len(d.svg()) > 100 and len(d.png()) > 100
def on_threads(n):
    out = []
    def run():
        try:
            out.append(draw())
        except RuntimeError as e:
            out.append('init_drawing' in str(e))
            out.append('refused')
    threads = [threading.Thread(target=run) for i in range(n)]
    for t in threads: t.start()
    for t in threads: t.join()
    return out
"""

    def run_script(self, script):
        import subprocess
        r = subprocess.run([sys.executable, "-c", self.SCRIPT + script],
                           env=dict(os.environ, QT_QPA_PLATFORM="offscreen"),
                           capture_output=True, text=True, timeout=60)
        self.assertEqual((r.returncode, r.stdout.strip()), (0, "ok"), r.stderr[-2000:])

    def test_colors_with_another_application(self):
        # (colours work before the first drawing, and so in a program that
        # has its own Qt application)
        self.run_script("import feusz, _feusz\n"
                        "assert tuple(_feusz.color('red'))[:3] == (255, 0, 0)\nprint('ok')")

    def test_no_drawing_after_exit(self):
        # refused once Python's exit has taken the application away
        self.run_script("import feusz\nfrom feusz import _core\nfeusz.init_drawing()\n"
                        "_core._shutdown()\n"
                        "try:\n    feusz.init_drawing()\n"
                        "except RuntimeError as e:\n    assert 'exit' in str(e), e\n"
                        "else:\n    raise SystemExit('drawn')\nprint('ok')")

    def test_first_drawing_on_a_thread(self):
        # refused (also when that thread imports feusz); then the main
        # thread draws, and others may
        self.run_script("assert on_threads(1) == [True, 'refused']\n"
                        "assert draw()\n"
                        "assert on_threads(4) == [True] * 4\nprint('ok')")

    def test_init_drawing(self):
        self.run_script("import feusz\nfeusz.init_drawing()\nfeusz.init_drawing()\n"
                        "assert on_threads(4) == [True] * 4\nprint('ok')")


class TestBesidePyQt(unittest.TestCase):
    """Plan §5.4: Feusz and PyQt in one Python. Its Qt has a library infix
    (owner's decision), so the two Qts never meet; only a wheel built with
    such a Qt can pass, hence the condition."""

    SCRIPT = """
import os, sys, tempfile
def use_feusz():
    import feusz
    d = feusz.Document(); d.Add('page'); d.To('page1'); d.Add('graph')
    p = os.path.join(tempfile.mkdtemp(), 'x.png'); d.Export(p, dpi=30)
    assert os.path.getsize(p) > 100
def use_pyqt():
    from PyQt6.QtWidgets import QApplication, QLabel
    app = QApplication.instance() or QApplication(sys.argv)
    QLabel('x').show(); app.processEvents()
steps = [use_pyqt, use_feusz] if sys.argv[1] == 'pyqt' else [use_feusz, use_pyqt]
for step in steps + [use_feusz]:
    step()
print('ok')
"""

    @unittest.skipUnless(_has_infix_qt(), "Feusz' Qt has no library infix")
    def test_both_orders(self):
        try:
            import PyQt6.QtWidgets  # noqa: F401 (only whether it is there)
        except ImportError:
            self.skipTest("PyQt6 is not installed")
        import subprocess
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
        for first in ("pyqt", "feusz"):
            r = subprocess.run([sys.executable, "-c", self.SCRIPT, first], env=env,
                               capture_output=True, text=True, timeout=120)
            self.assertEqual(r.stdout.strip(), "ok", first + " first: " + r.stderr[-2000:])


if __name__ == "__main__":
    unittest.main(verbosity=2, exit=True)
