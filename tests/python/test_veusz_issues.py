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

if __name__ == "__main__":
    unittest.main(verbosity=2, exit=True)
