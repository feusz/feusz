# SPDX-License-Identifier: GPL-3.0-or-later
"""Veusz' open issues that Feusz fixes (dev_log/veusz_issues_plan.md),
checked through `import feusz`: each test names the issue."""

import os
import re
import tempfile
import unittest
import warnings

import feusz


def graph():
    doc = feusz.Document()
    doc.Add("page")
    doc.To("page1")
    doc.Add("graph")
    doc.To("graph1")
    return doc


def texts(svg):
    return re.findall(r"<text[^>]*>([^<]*)</text>", svg)


def values(doc, name):
    return [float(v) for v in doc.GetData(name)[0]]


class TestVeuszIssues(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def path(self, name):
        return os.path.join(self.tmp.name, name)

    def svg(self, doc):
        with warnings.catch_warnings():
            warnings.simplefilter("ignore")
            return doc.svg()

    def test_848_polar_radian_labels(self):
        doc = feusz.Document()
        doc.Add("page")
        doc.To("page1")
        doc.Add("polar")
        doc.Set("polar1/units", "radians")
        labels = texts(self.svg(doc))
        for label in ("0", "π/6", "π/3", "π", "11π/6", "5π/3", "7π/6"):
            self.assertIn(label, labels)

    def test_288_3d_axis_label_without_tick_labels(self):
        doc = feusz.Document()
        doc.Add("page")
        doc.To("page1")
        doc.Add("scene3d")
        doc.To("scene3d1")
        doc.Add("graph3d")
        doc.Set("graph3d1/x/label", "Xlabel")
        shown = self.svg(doc)
        doc.Set("graph3d1/x/TickLabels/hide", True)
        hidden = self.svg(doc)
        self.assertIn("Xlabel", "".join(texts(shown)) + shown)
        self.assertLess(len(texts(hidden)), len(texts(shown)))
        self.assertTrue("Xlabel" in hidden, "the axis label went with the tick labels")

    def test_804_phi(self):
        doc = graph()
        doc.Set("x/label", "\\phi \\varphi")
        self.assertIn("\u03d5 \u03c6", "".join(texts(self.svg(doc))))

    def test_283_stacked_bars_start_on_the_bar_below(self):
        doc = graph()
        doc.SetData("a", [1, 2])
        doc.SetData("b", [3, 1])
        doc.Add("bar", lengths=["a", "b"], mode="stacked")
        # (translucent: opaque stacks are drawn as Veusz draws them)
        doc.Set("bar1/BarFill/fills", [("solid", "red", False, 50, "0.5pt", "solid", "5pt",
                                        "white", 0, True),
                                       ("solid", "blue", False, 50, "0.5pt", "solid", "5pt",
                                        "white", 0, True)])
        doc.Set("y/min", 0.0)
        doc.Set("y/max", 4.0)
        svg = self.svg(doc)
        # the bars of each dataset are one path of two rectangles, the top
        # dataset's first: it starts where the first dataset's bars end,
        # not at the axis
        bars = [re.findall(r"[ML] [0-9.]+ ([0-9.]+)", d) for d in
                re.findall(r'<path d="([^"]* Z M [^"]*)"', svg)]
        self.assertEqual(len(bars), 2)
        top, bottom = ([float(y) for y in b] for b in bars)
        self.assertLess(max(top), max(bottom))
        self.assertIn(round(max(top), 2), {round(y, 2) for y in bottom})

    def csv(self, text, **options):
        path = self.path("data.csv")
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        doc = graph()
        doc.ImportFileCSV(path, **options)
        return {name: doc.GetData(name)[0] for name in doc.GetDatasets()}

    def test_331_leading_blanks_without_headers(self):
        data = self.csv("0;;10\n1;;11\n2;1;12\n3;;13\n4;2;14\n", delimiter=";",
                        headermode="none", blanksaredata=True)
        self.assertEqual(len(data["col2"]), 5)
        self.assertEqual([v for v in data["col2"] if v == v], [1.0, 2.0])
        self.assertTrue(all(v != v for v in list(data["col2"])[:2]))
        # (without blanks as data, blanks are left out, as in Veusz)
        data = self.csv("0;;10\n2;1;12\n", delimiter=";", headermode="none")
        self.assertEqual(list(data["col2"]), [1.0])

    def test_427_same_headers(self):
        data = self.csv("m,li,li\n1,2,3\n4,5,6\n")
        self.assertEqual(list(data["li"]), [2.0, 5.0])
        self.assertEqual(list(data["li_2"]), [3.0, 6.0])
        # a header repeated for a column of its own continues it
        data = self.csv("a,b\n1,2\na,b\n3,4\n")
        self.assertEqual(sorted(data), ["a", "b"])
        self.assertEqual(list(data["a"]), [1.0, 3.0])

    def test_126_missing_words(self):
        nan = lambda vals: [None if v != v else v for v in vals]
        data = self.csv("a,b,c\n1,None,null\nNone,2,\n3,3,\n4,NaN,\n")
        self.assertEqual(sorted(data), ["a", "b", "c"])
        self.assertEqual(nan(data["a"]), [1.0, None, 3.0, 4.0])
        self.assertEqual(nan(data["b"]), [None, 2.0, 3.0, None])
        self.assertEqual(nan(data["c"]), [None])
        # in text columns they stay text
        path = self.path("data.csv")
        with open(path, "w", encoding="utf-8") as f:
            f.write("t\nNone\nabc\n")
        doc = graph()
        doc.ImportFileCSV(path)
        self.assertEqual(list(doc.GetData("t")), ["None", "abc"])
        # without headers
        data = self.csv("None,1\n2,2\n", headermode="none")
        self.assertEqual(nan(data["col1"]), [None, 2.0])

    def test_659_seconds_with_fraction(self):
        doc = graph()
        path = self.path("dates.csv")
        with open(path, "w", encoding="utf-8") as f:
            f.write("t,y\n2021-08-18T15:55:40.445,1\n")
        doc.ImportFileCSV(path, dateformat="YYYY-MM-DDThh:mm:ss.sss")
        # (a date dataset gives datetime objects, as Veusz)
        t = doc.GetData("t")[0]
        self.assertEqual(t.second, 40)
        self.assertAlmostEqual(t.microsecond, 445000, delta=2)

    def test_521_basename_in_documents(self):
        path = self.path("named.vsz")
        with open(path, "w", encoding="utf-8") as f:
            f.write("SetDataText('b', [BASENAME()])\n")
        self.assertEqual(list(feusz.Document(path, trusted=True).GetData("b")),
                         ["named.vsz"])

    def test_40_date_axis_bounds(self):
        doc = graph()
        doc.Set("x/mode", "datetime")
        doc.Set("x/min", "1996-08-01")
        doc.Set("x/max", "1996-08-02T12:00:00")
        # (Veusz' dates: seconds from 2009-01-01)
        self.assertEqual(doc.Get("x/max") - doc.Get("x/min"), 36 * 3600)
        self.assertLess(doc.Get("x/min"), 0)
        with self.assertRaises(RuntimeError):
            doc.Set("x/min", "yesterday")

    def test_724_plot_line_caps(self):
        doc = graph()
        doc.SetData("x", [0.5, 0.5])
        doc.SetData("y", [0.75, 1.25])
        doc.Add("xy")
        doc.Set("xy1/marker", "none")
        doc.Set("xy1/PlotLine/width", "12pt")
        self.assertEqual(doc.Get("xy1/PlotLine/cap"), "square")  # (Veusz')
        self.assertIn('stroke-width="12" stroke-linecap="square"', self.svg(doc))
        doc.Set("xy1/PlotLine/cap", "flat")
        self.assertIn('stroke-width="12" stroke-linecap="butt"', self.svg(doc))
        doc.Set("xy1/PlotLine/cap", "round")
        self.assertIn('stroke-width="12" stroke-linecap="round"', self.svg(doc))
        with self.assertRaises(RuntimeError):
            doc.Set("xy1/PlotLine/cap", "pointed")

    def test_82_line_widget_ends(self):
        # (resolved: a line widget's line stops at its ends, as in Veusz)
        doc = feusz.Document()
        doc.Add("page")
        doc.To("page1")
        doc.Add("line")
        doc.Set("line1/Line/width", "10pt")
        self.assertIn('stroke-linecap="butt"', self.svg(doc))

    def test_208_91_dates_in_tick_and_break_lists(self):
        doc = graph()
        doc.Set("x/mode", "datetime")
        doc.Set("x/MajorTicks/manualTicks", ["2009-01-02", 0, "2009-01-01T12:00:00"])
        self.assertEqual(list(doc.Get("x/MajorTicks/manualTicks")), [86400.0, 0.0, 43200.0])
        doc.Add("axis-broken", name="b")
        doc.Set("b/breakPoints", ["2009-01-02", "2009-01-03"])
        self.assertEqual(list(doc.Get("b/breakPoints")), [86400.0, 172800.0])
        with self.assertRaises(RuntimeError):
            doc.Set("x/MajorTicks/manualTicks", ["soon"])

    def test_597_color_from_setting(self):
        doc = graph()
        doc.SetData("x", [1, 2])
        doc.Add("xy")
        doc.Set("xy1/color", "#123456")
        doc.Set("xy1/hide", True)  # (only the label in its colour)
        doc.Add("label")
        doc.Set("label1/label", "hello")
        self.assertNotIn("#123456", self.svg(doc))
        doc.Set("label1/Text/color", "%{{SETTING('/page1/graph1/xy1/color')}}%")
        self.assertIn("#123456", self.svg(doc))
        doc.Set("label1/Text/color", "%{{'red'}}%")
        self.assertIn("#ff0000", self.svg(doc))

    def test_362_datasets_in_functions(self):
        def plot(function):
            doc = graph()
            doc.SetData("ic", [0.25])
            doc.SetData("sl", [0.5])
            doc.SetData("many", [1, 2])
            doc.Set("x/min", 0.0)
            doc.Set("x/max", 1.0)
            doc.Set("y/min", 0.0)
            doc.Set("y/max", 1.0)
            doc.Add("function")
            doc.Set("function1/function", function)
            return self.svg(doc)
        self.assertEqual(plot("ic + sl*x"), plot("0.25 + 0.5*x"))
        self.assertNotEqual(plot("ic + sl*x"), plot("0.25 + 0.6*x"))
        # (a dataset of several values is no constant)
        self.assertEqual(plot("many*x"), plot("undefined_name*x"))

    def test_669_one_group_of_bars_fits(self):
        doc = feusz.Document()
        doc.Add("page")
        doc.To("page1")
        doc.Set("width", "4cm")
        doc.Set("height", "6cm")
        doc.Add("graph")
        doc.To("graph1")
        for name, v in (("a", 1), ("b", 2), ("c", 3)):
            doc.SetData(name, [v])
        doc.Add("bar")
        doc.Set("bar1/lengths", ("a", "b", "c"))
        rects = []
        for d in re.findall(r'<path d="(M [^"]+ Z)" fill="#', self.svg(doc)):
            xs = [float(v) for v in re.findall(r"[ML] ([\d.]+) [\d.]+", d)]
            rects.append((min(xs), max(xs)))
        frame, bars = rects[0], rects[1:]
        self.assertEqual(len(bars), 3)
        widths = {round(b[1] - b[0], 3) for b in bars}
        self.assertEqual(len(widths), 1)  # (none cropped)
        for b in bars:
            self.assertGreater(b[0], frame[0])
            self.assertLess(b[1], frame[1])

    def test_496_multiline_vertical_axis_label_centred(self):
        # the same two lines on both axes: centred alike, the shorter one
        # starting as far along from the longer one's start
        doc = graph()
        doc.Set("x/label", "AB\\\\ABCDEFGH")
        doc.Set("y/label", "AB\\\\ABCDEFGH")
        svg = self.svg(doc)
        found = {}
        for x, y, turned, text in re.findall(
                r'<text x="([\d.]+)" y="([\d.]+)"( transform="rotate)?[^>]*>(AB|ABCDEFGH)</text>',
                svg):
            found[(bool(turned), text)] = (float(x), float(y))
        self.assertEqual(len(found), 4, svg)
        along_x = found[(False, "AB")][0] - found[(False, "ABCDEFGH")][0]
        along_y = found[(True, "ABCDEFGH")][1] - found[(True, "AB")][1]
        self.assertGreater(along_x, 1)
        self.assertAlmostEqual(along_y, along_x, delta=0.5)

    def test_452_601_label_every_nth_tick(self):
        doc = graph()
        doc.Set("x/min", 0.0)
        doc.Set("x/max", 10.0)
        doc.Set("y/TickLabels/hide", True)
        every = texts(self.svg(doc))
        self.assertEqual(every, ["0", "2", "4", "6", "8", "10"])
        doc.Set("x/TickLabels/every", 2)
        self.assertEqual(texts(self.svg(doc)), ["0", "4", "8"])
        # counted from zero, wherever the axis starts
        doc.Set("x/min", 2.0)
        self.assertEqual(texts(self.svg(doc)), ["4", "8"])
        # a log axis by powers
        doc.Set("x/log", True)
        doc.Set("x/min", 1.0)
        doc.Set("x/max", 1e4)
        doc.Set("x/TickLabels/format", "%Vg")
        # (10^4 as 10 and a raised 4)
        self.assertEqual(texts(self.svg(doc)), ["1", "100", "10", "4"])

    def test_355_406_516_clip(self):
        # a point on the axis, one inside and one beyond, joined by a line
        # (room around the graph: 3cm of a 15cm page each side)
        doc = graph()
        doc.Set("leftMargin", "3cm")
        doc.Set("rightMargin", "3cm")
        doc.SetData("x", [0.0, 0.5, 2.0])
        doc.SetData("y", [0.5, 0.5, 0.5])
        for a in ("x", "y"):
            doc.Set(a + "/min", 0.0)
            doc.Set(a + "/max", 1.0)
        doc.Add("xy", xData="x", yData="y", markerSize="10pt")
        png = self.path("clip.png")

        def ink(mode):
            doc.Set("xy1/clip", mode)
            doc.Export(png, dpi=72, antialias=False, backcolor="white")
            from PIL import Image
            im = Image.open(png).convert("RGB")
            w, h = im.size
            # (pixels of ink left of the graph, and right of it)
            left = right = 0
            for yy in range(h):
                for xx in range(w):
                    if max(im.getpixel((xx, yy))) < 200:
                        if xx < w * 0.19:
                            left += 1
                        elif xx > w * 0.81:
                            right += 1
            return left, right

        try:
            import PIL  # noqa: F401
        except ImportError:
            self.skipTest("needs Pillow")
        axes, points, none = ink("axes"), ink("points"), ink("none")
        # the marker on the axis drawn whole: more of it outside the axes
        self.assertGreater(points[0], axes[0])
        # the point beyond the axes still not drawn, nor its line
        self.assertEqual(points[1], axes[1])
        self.assertGreater(none[1], axes[1])

    def test_663_73_extra_and_suppressed_ticks(self):
        doc = graph()
        doc.Set("x/min", 0.0)
        doc.Set("x/max", 10.0)
        doc.Set("y/TickLabels/hide", True)
        doc.Set("x/MajorTicks/extraTicks", [3.0, 4.0, 20.0])
        doc.Set("x/MajorTicks/suppressTicks", [10.0])
        self.assertEqual(texts(self.svg(doc)), ["0", "2", "3", "4", "6", "8"])
        # dates as dates
        doc.Set("x/mode", "datetime")
        doc.Set("x/min", "2009-01-01T00:00:00")
        doc.Set("x/max", "2009-01-11T00:00:00")
        doc.Set("x/MajorTicks/extraTicks", ["2009-01-04T12:00:00"])
        self.assertEqual(doc.Get("x/MajorTicks/extraTicks"), [3.5 * 86400])

    def test_383_hide_points_outside_colour_range(self):
        doc = graph()
        doc.SetData("x", [1.0, 2.0, 3.0])
        doc.SetData("y", [1.0, 2.0, 3.0])
        doc.SetData("c", [0.0, 0.5, 2.0])
        doc.Add("xy", xData="x", yData="y")
        doc.Set("xy1/Color/points", "c")
        doc.Set("xy1/PlotLine/hide", True)
        paths = self.svg(doc).count("<path")
        doc.Set("xy1/Color/hideOutside", True)
        # the marker of colour value 2 (the range is 0 to 1) left out
        self.assertEqual(self.svg(doc).count("<path"), paths - 1)
        doc.Set("xy1/Color/max", 2.0)
        self.assertEqual(self.svg(doc).count("<path"), paths)

    def test_84_grid_on_top_under_key(self):
        doc = graph()
        doc.SetData("x", [1.0, 2.0])
        doc.SetData("y", [1.0, 2.0])
        doc.Add("xy", xData="x", yData="y", key="data")
        doc.Add("key")
        doc.Set("x/GridLines/hide", False)
        doc.Set("x/GridLines/onTop", True)
        svg = self.svg(doc)
        # the key drawn after the (dotted) grid, so over it
        self.assertGreater(svg.rfind(">data<"), svg.rfind("stroke-dasharray"))

    def test_275_key_column_gap(self):
        doc = graph()
        doc.SetData("x", [1.0, 2.0])
        doc.SetData("y", [1.0, 2.0])
        doc.Add("xy", xData="x", yData="y", key="A")
        doc.Add("xy", xData="x", yData="y", key="B")
        doc.Add("key", columns=2)

        def gap():
            svg = self.svg(doc)
            xs = {t: float(x) for x, t in
                  re.findall(r'<text x="([\d.]+)"[^>]*>([AB])</text>', svg)}
            return xs["B"] - xs["A"]

        veusz = gap()
        doc.Set("key1/columnGap", 3.0)
        wider = gap()
        doc.Set("key1/columnGap", 0.0)
        none = gap()
        # (a text height each step)
        self.assertGreater(wider, veusz)
        self.assertAlmostEqual(wider - veusz, 2 * (veusz - none), delta=0.05)

    def test_204_contour_in_key(self):
        doc = graph()
        doc.SetData2D("z", [[1.0, 2.0], [3.0, 4.0]])
        doc.Add("contour", data="z")
        doc.Add("key")
        self.assertNotIn("Contours", texts(self.svg(doc)))
        doc.Set("contour1/key", "Contours")
        self.assertIn("Contours", texts(self.svg(doc)))
        # the levels instead, when asked for
        doc.Set("contour1/keyLevels", True)
        self.assertNotIn("Contours", texts(self.svg(doc)))

    def test_518_348_key_entries(self):
        doc = graph()
        doc.SetData("x", [1.0, 2.0])
        doc.SetData("y", [1.0, 2.0])
        doc.SetData("gone", [float("nan"), float("nan")])
        doc.Add("xy", xData="x", yData="y", key="shown")
        doc.Add("xy", xData="x", yData="gone", key="empty")
        doc.Add("xy", xData="x", yData="missing", key="nothing")
        doc.Add("key")
        self.assertEqual([t for t in texts(self.svg(doc)) if t in ("shown", "empty", "nothing")],
                         ["shown", "empty", "nothing"])
        doc.Set("key1/hideEmpty", True)
        self.assertEqual([t for t in texts(self.svg(doc)) if t in ("shown", "empty", "nothing")],
                         ["shown"])
        # (#348) a second key of other entries
        doc.Set("key1/hideEmpty", False)
        doc.Set("key1/exclude", "xy2,xy3")
        doc.Add("key", order="xy2")
        self.assertEqual(sorted(t for t in texts(self.svg(doc)) if t in ("shown", "empty")),
                         ["empty", "shown"])

    def test_29_key_outside_graph(self):
        doc = graph()
        doc.Set("rightMargin", "4cm")
        doc.SetData("x", [1.0, 2.0])
        doc.SetData("y", [1.0, 2.0])
        doc.Add("xy", xData="x", yData="y", key="data")
        doc.Add("key", vertPosn="top")

        def keyx():
            svg = self.svg(doc)
            return float(re.findall(r'<text x="([\d.]+)"[^>]*>data</text>', svg)[0])

        inside = keyx()
        doc.Set("key1/horzPosn", "outside-right")
        outside = keyx()
        # (the graph's right edge: 4cm in from the 15cm page)
        edge = (15 - 4) / 2.54 * 72
        self.assertLess(inside, edge)
        self.assertGreater(outside, edge)

    def test_504_key_symbol_gap(self):
        doc = graph()
        doc.SetData("x", [1.0, 2.0])
        doc.SetData("y", [1.0, 2.0])
        doc.Add("xy", xData="x", yData="y", key="data")
        doc.Add("key", horzPosn="left")

        def textx():
            svg = self.svg(doc)
            return float(re.findall(r'<text x="([\d.]+)"[^>]*>data</text>', svg)[0])

        veusz = textx()
        doc.Set("key1/symbolGap", 0.0)
        # (the key starts where it did, its text nearer the symbol)
        self.assertLess(textx(), veusz - 1)

    def test_432_move_widget(self):
        doc = graph()
        for _ in range(3):
            doc.Add("xy")
        doc.MoveWidget("xy1", ".", -1)
        self.assertEqual([c for c in doc.GetChildren() if c.startswith("xy")],
                         ["xy2", "xy3", "xy1"])
        doc.MoveWidget("/page1/graph1/xy3", "/page1/graph1", 0)
        self.assertEqual([c for c in doc.GetChildren() if c.startswith("xy")],
                         ["xy3", "xy2", "xy1"])

    def test_498_setting_relative_path(self):
        doc = graph()
        doc.Set("x/min", 2.5)
        doc.Add("label", label="min=%{{SETTING('../x/min')}}%")
        doc.Add("label", label="abs=%{{SETTING('/page1/graph1/x/min')}}%")
        found = texts(self.svg(doc))
        self.assertIn("min=2.5", found)
        self.assertIn("abs=2.5", found)

    def test_562_key_title_font(self):
        doc = graph()
        doc.SetData("y", [1, 2, 3])
        doc.Add("xy", key="entry", yData="y")
        doc.Add("key", title="Title")

        def tags(svg):
            return {t: re.search(r'<text[^>]*>%s</text>' % t, svg).group(0)
                    for t in ("Title", "entry")}
        before = tags(self.svg(doc))
        self.assertIn('font-size="16.8"', before["Title"])  # Veusz' size
        doc.Set("key1/titleSize", "30pt")
        doc.Set("key1/titleBold", True)
        doc.Set("key1/titleItalic", True)
        after = tags(self.svg(doc))
        self.assertIn('font-size="30"', after["Title"])
        self.assertIn('font-weight="bold"', after["Title"])
        self.assertIn('font-style="italic"', after["Title"])
        self.assertNotIn("bold", after["entry"])
        self.assertIn('font-size="14"', after["entry"])

    def test_617_colorbar_full_length(self):
        doc = graph()
        doc.SetData2D("z", [[1, 2], [3, 4]])
        doc.Add("image", name="img", data="z")

        def bar(**options):
            doc.Add("colorbar", name="cb", image="img", **options)
            svg = self.svg(doc)
            doc.Remove("cb")
            tag = re.findall(r"<image[^>]*>", svg)[-1]
            return [float(re.search(r'\b%s="([-0-9.]+)"' % a, tag).group(1))
                    for a in ("x", "y", "width", "height")]
        # (the gaps are a text height, which depends on the fonts)
        top, left = 0.2 / 2.54 * 72, 1.7 / 2.54 * 72  # the graph's margins
        x, y, w, h = bar(direction="vertical")
        fx, fy, fw, fh = bar(direction="vertical", fullLength=True)
        self.assertGreater(y, top + 1)  # Veusz' gap at each end
        self.assertAlmostEqual(fy, top, 3)
        self.assertAlmostEqual(fh, h + 2 * (y - top), 3)
        x, y, w, h = bar(direction="horizontal", horzPosn="left")
        fx, fy, fw, fh = bar(direction="horizontal", horzPosn="left", fullLength=True)
        self.assertGreater(x, left + 1)
        self.assertAlmostEqual(fx, left, 3)
        self.assertAlmostEqual(fw, w + 2 * (x - left), 3)

if __name__ == "__main__":
    unittest.main(verbosity=2, exit=True)
