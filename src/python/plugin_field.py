# SPDX-License-Identifier: GPL-3.0-or-later
"""Plugin input fields (the API of Veusz veusz/plugins/field.py).

Plugins declare their inputs with these classes. Without a dialog only the
name, description and default value matter; dialog controls for them are
made by the GUI from the class and its options.
"""


class Field:
    """A class to represent an input field on the dialog or command line."""

    def __init__(self, name, descr=None, default=None, **options):
        self.name = name
        self.descr = descr if descr else name
        self.default = default
        # options of the subclasses, e.g. items, dims, minval
        self.options = options


def _field(clsname, default, doc):
    def __init__(self, name, descr=None, default=default, **options):
        Field.__init__(self, name, descr=descr, default=default, **options)
    return type(clsname, (Field,), {'__init__': __init__, '__doc__': doc})


FieldText = _field('FieldText', None, 'Text entry.')
FieldTextEdit = _field('FieldTextEdit', None, 'Multi-line text entry.')
FieldCombo = _field('FieldCombo', None, 'Drop-down list (options: items, editable).')
FieldWidget = _field('FieldWidget', '/', 'Widget path (option: widgettypes).')
FieldBool = _field('FieldBool', False, 'True or False.')
FieldInt = _field('FieldInt', 0, 'Integer (options: minval, maxval).')
FieldFloat = _field('FieldFloat', None, 'Number (options: minval, maxval).')
FieldFloatOrAuto = _field('FieldFloatOrAuto', 'Auto', 'Number or "Auto".')
FieldColor = _field('FieldColor', 'black', 'Colour.')
FieldFillStyle = _field('FieldFillStyle', 'solid', 'Fill style.')
FieldLineStyle = _field('FieldLineStyle', 'solid', 'Line style.')
FieldMarker = _field('FieldMarker', 'circle', 'Marker.')
FieldArrow = _field('FieldArrow', 'none', 'Arrow.')
FieldErrorStyle = _field('FieldErrorStyle', 'bar', 'Error bar style.')
FieldDistance = _field('FieldDistance', '1pt', 'Distance.')
FieldFloatList = _field('FieldFloatList', (), 'List of numbers.')
FieldDataset = _field('FieldDataset', '', 'Dataset name (options: dims, datatype).')
FieldTextMulti = _field('FieldTextMulti', '', 'List of strings.')
FieldDatasetMulti = _field('FieldDatasetMulti', '', 'Dataset names (options: dims, datatype).')
FieldLineMulti = _field('FieldLineMulti', (('solid', '1pt', 'black', False),), 'Line styles.')
FieldFillMulti = _field('FieldFillMulti', (), 'Fill styles.')
FieldFontFamily = _field('FieldFontFamily', None, 'Font family.')
FieldFilename = _field('FieldFilename', '', 'File name.')
FieldColormap = _field('FieldColormap', '', 'Colour map.')
