#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Extract the user-visible specification of a Veusz installation.

This runs the *reference* Veusz implementation (a source checkout) and
dumps, as JSON:

  * every registered widget type, its allowed parent types, whether the
    user may create it, and the default sub-widgets it auto-adds
  * the full settings tree of each widget type: setting name, Veusz
    setting class, default value, user text, description, formatting
    flag, choices, numeric limits and stylesheet references
  * the document-level stylesheet and custom-definition settings
  * the public command-interface signatures (Add, Set, To, ...)

The JSON is the compatibility contract Feusz is built against
(see docs/plan, principle 1). It is a declarative aid only: numeric
semantics and side effects are verified separately by tests.

Usage:
    QT_QPA_PLATFORM=offscreen python extract_veusz_spec.py \
        /path/to/veusz-checkout  spec/veusz-4.2.1.json

The Veusz C++ helper extensions do not need to be built: modules that
only matter for drawing are replaced with inert stubs.
"""

import inspect
import json
import math
import os
import sys
import types


class _StubModule(types.ModuleType):
    """Module returning inert dummy classes for any attribute."""

    def __getattr__(self, name):
        if name.startswith('__'):
            raise AttributeError(name)
        return type(name, (object,), {'__init__': lambda s, *a, **k: None})


def _install_stubs():
    for mod in ('qtloops', 'threed', 'qtmml', 'recordpaint', '_nc_cntr'):
        full = 'veusz.helpers.' + mod
        if full not in sys.modules:
            sys.modules[full] = _StubModule(full)


def jsonable(val):
    """Convert a Veusz setting value into JSON-compatible data.

    Encoding of values JSON cannot express directly:
      tuple        -> {"tuple": [...]}
      dict         -> {"dict": {...}}
      nan/inf      -> {"float": "nan"|"inf"|"-inf"}
      Reference    -> {"ref": "/path/to/setting"}
    so that Feusz can reproduce Python's repr() exactly when saving.
    """
    if val is None or isinstance(val, (bool, str)):
        return val
    if isinstance(val, int):
        return val
    if isinstance(val, float):
        if math.isnan(val):
            return {'float': 'nan'}
        if math.isinf(val):
            return {'float': 'inf' if val > 0 else '-inf'}
        if val.is_integer():
            # JSON readers turn 1.0 into the integer 1: keep the float type
            return {'float': repr(val)}
        return val
    if isinstance(val, tuple):
        return {'tuple': [jsonable(v) for v in val]}
    if isinstance(val, list):
        return [jsonable(v) for v in val]
    if isinstance(val, dict):
        return {'dict': {str(k): jsonable(v) for k, v in val.items()}}
    if hasattr(val, 'getPaths') and hasattr(val, 'value'):
        # veusz.setting.reference.Reference: link to another setting
        return {'ref': val.value}
    return {'repr': repr(val)}


def setting_spec(s):
    """Describe a single Setting object."""
    out = {
        'name': s.name,
        'class': type(s).__name__,
        'typename': getattr(s, 'typename', None),
        'default': jsonable(s.default),
        'usertext': s.usertext,
        'descr': s.descr,
        'formatting': bool(s.formatting),
        'hidden': bool(s.hidden),
        'readonly': bool(getattr(s, 'readonly', False)),
    }
    ref = getattr(s, '_ref', None)
    if ref is not None:
        out['reference'] = getattr(ref, 'value', repr(ref))
    for attr in ('vallist', 'minval', 'maxval', 'dimensions', 'datatype',
                 'direction', 'widgettypes', 'relativetoparent'):
        if hasattr(s, attr):
            v = getattr(s, attr)
            if attr == 'widgettypes':
                v = sorted(v)
            out[attr] = jsonable(v)
    if type(s).__name__ == 'FloatSlider':
        # the slider's steps (Veusz controls.FloatSlider)
        for attr in ('step', 'tick', 'scale'):
            out[attr] = jsonable(getattr(s, attr))
    if hasattr(s, 'relpath') and hasattr(s, 'translatefn'):
        # SettingBackwardCompat: forwards to another setting
        out['forward'] = s.relpath
        if s.translatefn is not None:
            table = []
            for inp in (False, True):
                try:
                    table.append([inp, jsonable(s.translatefn(inp))])
                except Exception:
                    pass
            out['translate'] = table
        return out
    if not s.isDefault():
        # constructed with a value differing from its default (e.g. by
        # a backward-compatibility setting forwarding its own default)
        ref = getattr(s, '_ref', None)
        out['initial'] = ({'ref': ref.value} if ref is not None
                          else {'value': jsonable(s._val)})
    try:
        out['uitext'] = s.toUIText()
    except Exception:  # pragma: no cover - informative only
        pass
    return out


def settings_spec(group):
    """Describe a Settings group recursively, preserving order."""
    out = {
        'name': group.name,
        'class': type(group).__name__,
        'usertext': getattr(group, 'usertext', ''),
        'pixmap': getattr(group, 'pixmap', None),
        'items': [],
    }
    for item in group.getList():
        if getattr(item, 'issettings', False):
            out['items'].append({'kind': 'settings', **settings_spec(item)})
        else:
            out['items'].append({'kind': 'setting', **setting_spec(item)})
    return out


def compat_overrides(klass, level):
    """Settings whose default changes at the given compatibility level.

    Veusz calls Widget.addSettingsCompatLevel(settings, doc.compatlevel)
    for every new widget and stylesheet entry; return {relpath: default}
    for the settings that differ from level 0.
    """
    from veusz import setting
    base = setting.Settings('temp')
    klass.addSettings(base)
    newer = setting.Settings('temp')
    klass.addSettings(newer)
    klass.addSettingsCompatLevel(newer, level)

    out = {}

    def walk(a, b, prefix):
        for name in a.setnames:
            sa, sb = a.setdict[name], b.setdict[name]
            if getattr(sa, 'issettings', False):
                walk(sa, sb, prefix + name + '/')
            else:
                ja, jb = jsonable(sa.default), jsonable(sb.default)
                if ja != jb:
                    out[prefix + name] = jb
    walk(base, newer, '')
    return out


def command_signatures(ci_class):
    cmds = {}
    for name, fn in inspect.getmembers(ci_class, inspect.isfunction):
        if name[:1].isupper():
            cmds[name] = {
                'signature': str(inspect.signature(fn)),
                'doc': inspect.getdoc(fn) or '',
            }
    return cmds


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    veuszdir, outfile = sys.argv[1], sys.argv[2]
    sys.path.insert(0, os.path.abspath(veuszdir))
    _install_stubs()

    import veusz.qtall as qt
    app = qt.QApplication.instance() or qt.QApplication([])  # noqa: F841

    import veusz.widgets  # noqa: F401  (registers widget types)
    from veusz import document
    from veusz.document import widgetfactory
    from veusz import utils as vutils

    doc = document.Document()
    factory = widgetfactory.thefactory

    widgets = {}
    for typename in sorted(factory.regwidgets):
        klass = factory.regwidgets[typename]
        # Veusz checks isinstance(), so subclasses of the declared parent
        # classes are allowed too: expand to every registered typename.
        pclasses = tuple(
            c for c in klass.allowedParentTypes() if isinstance(c, type))
        parents = [
            pname for pname, pklass in factory.regwidgets.items()
            if pclasses and issubclass(pklass, pclasses)]
        # instantiate detached widget to read its settings
        w = klass(None)
        widgets[typename] = {
            'class': klass.__name__,
            'description': getattr(klass, 'description', ''),
            'allowusercreation': bool(getattr(klass, 'allowusercreation', False)),
            'allowedparents': sorted(set(parents)),
            'isplotter': bool(getattr(klass, 'isplotter', False)),
            'settings': settings_spec(w.settings),
        }
        compat1 = compat_overrides(klass, 1)
        if compat1:
            widgets[typename]['compat_defaults'] = {'1': compat1}

    # default sub widgets: create each type in a real document tree
    autoadd = {}
    for typename in ('graph', 'graph3d', 'scene3d', 'polar', 'ternary'):
        try:
            doc2 = document.Document()
            ci = document.CommandInterface(doc2)
            if typename in ('graph3d',):
                ci.To(ci.Add('page'))
                ci.To(ci.Add('scene3d', autoadd=False))
            else:
                ci.To(ci.Add('page'))
            name = ci.Add(typename)
            ci.To(name)
            autoadd[typename] = [
                {'name': c.name, 'type': c.typename}
                for c in ci.currentwidget.children]
        except Exception as e:  # pragma: no cover
            autoadd[typename] = {'error': repr(e)}

    stylesheet = settings_spec(doc.basewidget.settings)

    spec = {
        'format': 'feusz-veusz-spec',
        'format_version': 1,
        'veusz_version': vutils.version(),
        'widgets': widgets,
        'default_subwidgets': autoadd,
        'root_settings': stylesheet,
        'commands': command_signatures(document.CommandInterface),
        'max_compat_level': document.Document.maxcompatlevel,
    }

    os.makedirs(os.path.dirname(os.path.abspath(outfile)), exist_ok=True)
    with open(outfile, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(spec, f, indent=1, ensure_ascii=False, sort_keys=False)
        f.write('\n')
    print('wrote %s: %d widget types, %d commands' % (
        outfile, len(widgets), len(spec['commands'])))


if __name__ == '__main__':
    main()
