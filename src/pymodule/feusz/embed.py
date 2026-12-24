# SPDX-License-Identifier: GPL-3.0-or-later
"""Veusz' embedding interface (veusz.embed, API version 2) for Feusz
(plan §5.5)::

    from feusz.embed import Embedded
    g = Embedded('plot', hidden=True)
    g.To(g.Add('page'))
    graph = g.Root.page1.Add('graph')
    graph.x.label.val = 'Time'
    g.Export('plot.pdf')

Programs written for Veusz run unchanged after
``feusz.embed.install_as_veusz()``, which lets ``import veusz.embed`` find
this module (when Veusz itself is not installed).

Unlike Veusz, documents are drawn in this Python, not in a separate
process, and no window is shown yet: ``hidden=False`` warns once and goes
on without one, and the window commands (Zoom, MoveToPage, ...) do
nothing.
"""

import sys
import types
import warnings

from . import Document, _core

# Veusz embed.py API_VERSION
API_VERSION = 2

# the window commands of Veusz' embedded windows (embed_remote.py), which
# have nothing to act on here
_WINDOW_COMMANDS = ("Close", "EnableToolbar", "ForceUpdate", "MoveToPage", "ResizeWindow", "SetAntiAliasing",
                    "SetUpdateInterval", "Zoom")

_warned_window = False


class Embedded(Document):
    """A Feusz document with Veusz' embedding interface: its commands as
    methods, and its widgets and settings as Root."""

    def __init__(self, name="Veusz", copyof=None, hidden=False, compatlevel=0, debug=False):
        global _warned_window
        if copyof is not None:
            # (Veusz: a second window onto the same document)
            self._doc = copyof._doc
        else:
            super().__init__()
        self.name = name
        if not hidden and not _warned_window:
            _warned_window = True
            warnings.warn("Feusz' embed shows no window yet; the document is kept and drawn "
                          "without one", RuntimeWarning, stacklevel=2)
        # (as Veusz: -1 is the newest level)
        if compatlevel != 0:
            self.SetCompatLevel(compatlevel)
        # Veusz embed.py WidgetNode(self, 'widget', '/')
        self.Root = _core._nodes().WidgetNode(self, "widget", "/")

    def __getattr__(self, name):
        if name in _WINDOW_COMMANDS:
            return lambda *args, **kwargs: None
        if name == "_apiVersion":
            return lambda: API_VERSION
        return super().__getattr__(name)

    def StartSecondView(self, name="Veusz"):
        """Another Embedded on the same document."""
        return Embedded(name=name, copyof=self, hidden=True)

    def Wipe(self):
        """Empty the document."""
        self._doc.wipe()

    def GetClick(self):
        raise NotImplementedError("Feusz' embed shows no window yet, so there is nowhere to "
                                  "click")

    def IsClosed(self):
        """False: there is no window that could be closed."""
        return False

    def WaitForClose(self):
        """Returns at once: there is no window to wait for."""


def install_as_veusz():
    """Let ``import veusz`` and ``import veusz.embed`` find Feusz, unless
    Veusz itself can be imported. Returns whether they now do."""
    if "veusz" in sys.modules and sys.modules["veusz"].__name__ != "feusz.veusz":
        return False
    if "veusz" not in sys.modules:
        import importlib.util
        if importlib.util.find_spec("veusz") is not None:
            return False
        package = types.ModuleType("veusz", "Feusz, imported as veusz (feusz.embed)")
        package.__path__ = []
        package.embed = sys.modules[__name__]
        package.__name__ = "feusz.veusz"
        sys.modules["veusz"] = package
    sys.modules["veusz.embed"] = sys.modules[__name__]
    return True
