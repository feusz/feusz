# SPDX-License-Identifier: GPL-3.0-or-later
"""The Python half of Feusz' embedded runtime (src/python/runtime.cpp).

Runs documents that are Python programs (Veusz document/loader.py
executeScript() and evaluate.py update()) and evaluates dataset
expressions (Veusz datasets/expression.py), with an allow-list check for
documents the user has not trusted (docs/plan section 6).
"""
import builtins, os, sys, traceback
import _feusz

# Veusz utils.MarkerCodes
_MARKER_CODES = (
    'none', 'circle', 'diamond', 'square', 'cross', 'plus', 'star', 'barhorz', 'barvert',
    'pentagon', 'hexagon', 'octogon', 'tievert', 'tiehorz', 'triangle', 'triangledown',
    'triangleleft', 'triangleright', 'dot', 'circledot', 'bullseye', 'circlehole',
    'squarehole', 'diamondhole', 'pentagonhole', 'squarerounded', 'squashbox',
    'ellipsehorz', 'ellipsevert', 'lozengehorz', 'lozengevert', 'plusnarrow',
    'crossnarrow', 'circleplus', 'circlecross', 'squareplus', 'squarecross', 'star3',
    'star4', 'star6', 'star8', 'starinvert', 'circlepairhorz', 'circlepairvert',
    'asterisk', 'lineplus', 'linecross', 'plushair', 'crosshair', 'asteriskhair',
    'linevert', 'linehorz', 'linevertgap', 'linehorzgap', 'arrowleft', 'arrowright',
    'arrowup', 'arrowdown', 'arrowleftaway', 'arrowrightaway', 'arrowupaway',
    'arrowdownaway', 'limitupper', 'limitlower', 'limitleft', 'limitright',
    'limitupperaway', 'limitloweraway', 'limitleftaway', 'limitrightaway',
    'limitupperaway2', 'limitloweraway2', 'limitleftaway2', 'limitrightaway2',
    'arrowupperleftaway', 'arrowupperrightaway', 'arrowlowerrightaway',
    'arrowlowerleftaway', 'lineup', 'linedown', 'lineleft', 'lineright',
)

def _command(name):
    def command(*args, **kwargs):
        return _feusz.call(name, args, kwargs, sys._getframe(1).f_lineno)
    command.__name__ = command.__qualname__ = name
    return command

def _get_colormap(name, invert=False, nvals=256):
    """Veusz GetColormap(): an array of (red, green, blue, alpha) rows."""
    vals = _feusz.call('GetColormap', (name, invert, nvals), {},
                       sys._getframe(1).f_lineno)
    try:
        import numpy
    except ImportError:
        return vals
    return numpy.array(vals, dtype=numpy.uint8).reshape((-1, 4))

class _Interface:
    """The document commands as attributes (Veusz CommandInterface), with
    the document's widgets and settings as Root."""

    def __init__(self, commands):
        for name in commands:
            setattr(self, name, _command(name))
        self.GetColormap = _get_colormap
        self.Root = _nodes().WidgetNode(self, 'widget', '/')

def _nodes():
    mod = sys.modules.get('feusz_nodes')
    if mod is None:
        mod = _load_module('feusz_nodes', 'nodes.py')
    return mod

def _add_commands(env, commands):
    """The commands, and Root (Veusz CommandInterpreter globals)."""
    for name in commands:
        env[name] = _command(name)
    env['GetColormap'] = _get_colormap
    env['Root'] = _Interface(commands).Root

def run(text, filename, commands):
    env = {}
    try:
        import numpy
    except ImportError:
        pass
    else:
        for name, val in numpy.__dict__.items():
            if ((callable(val) or type(val) == float) and
                    name not in builtins.__dict__ and
                    name[:1] != '_' and name[-1:] != '_'):
                env[name] = val
    env['os_path_join'] = os.path.join
    env['os_path_dirname'] = os.path.dirname
    env['veusz_markercodes'] = _MARKER_CODES
    env['ENVIRON'] = dict(os.environ)
    # (Veusz' document scripts run in its evaluation context, which has
    # these; Feusz' lacked them: Veusz #521)
    env['FILENAME'] = lambda: _latex_escape(filename)
    env['BASENAME'] = lambda: _latex_escape(os.path.basename(filename))
    env['ESCAPE'] = _latex_escape
    _add_commands(env, commands)
    env['__file__'] = filename
    try:
        exec(compile(text, filename, 'exec'), env)
    except SyntaxError as e:
        return ('%s: %s' % (type(e).__name__, e.msg), e.lineno or 0, '')
    except BaseException as e:
        line = 0
        for frame in traceback.extract_tb(e.__traceback__):
            if frame.filename == filename:
                line = frame.lineno or 0
        msg = ''.join(traceback.format_exception_only(type(e), e)).strip()
        return (msg, line, ''.join(traceback.format_exception(e)))
    return None

# ---------------------------------------------------------------------------
# Dataset expressions: Veusz datasets/expression.py and document/evaluate.py,
# with an allow-list check for documents the user has not trusted (plan §6)

import ast, collections, copy, functools, importlib, re

_split_re = re.compile(r'(`.*?`|[\.+\-*/\(\)\[\],<>=!|%^~& ])')
_quote_re = re.compile(r'^`.*`$')
# a dataset name in backticks, or a string
_literal_re = re.compile(r"""(`.*?`|'(?:\\.|[^'\\])*'|"(?:\\.|[^"\\])*")""")
_PARTS = ('data', 'serr', 'perr', 'nerr')
_identifier_re = re.compile(r'^[A-Za-z_][A-Za-z0-9_]*$')
_identifier_split_re = re.compile(r'[A-Za-z_][A-Za-z0-9_]*')
_module_re = re.compile(r'^[A-Za-z_\.]+$')
_function_re = re.compile(r"""
^([A-Za-z_][A-Za-z0-9_]*)[ ]*  # identifier
\((                            # begin args
(?: [ ]* ,? [ ]* [A-Za-z_][A-Za-z0-9_]* )*     # named args
(?: [ ]* ,? [ ]* \*[A-Za-z_][A-Za-z0-9_]* )?   # *args
(?: [ ]* ,? [ ]* \*\*[A-Za-z_][A-Za-z0-9_]* )? # **kwargs
)\)$                           # endargs""", re.VERBOSE)

_BOUND_NODES = (ast.Lambda, ast.ListComp, ast.SetComp, ast.DictComp, ast.GeneratorExp)

def _dataset_part(bit, names, thispart):
    """(name, part) of the dataset a name refers to, or None."""
    part = thispart
    bitbits = bit.split('_')
    if len(bitbits) > 1:
        if bitbits[-1] in _PARTS:
            part = bitbits.pop(-1)
        bit = '_'.join(bitbits)
    return (bit, part) if bit in names else None

@functools.lru_cache(maxsize=8)
def _folders(names):
    """(Feusz, dataset hierarchy H3) the folders of datasets `names`
    ("a/b/x": "a" and "a/b")."""
    out = set()
    for n in names:
        parts = n.split('/')
        for i in range(1, len(parts)):
            out.add('/'.join(parts[:i]))
    return frozenset(out)

def _folder_dataset(chain, names, thispart):
    """(Feusz, dataset hierarchy H3) the attribute notation "run1.x":
    for the names of an attribute chain, (name, part, how many of them it
    takes) of the dataset it names through folders, or None. A dataset
    comes before a folder of the same name ("x.mean()")."""
    folders = _folders(frozenset(names))
    head = chain[0]
    if _dataset_part(head, names, thispart) or head not in folders:
        return None
    prefix = head
    for i in range(1, len(chain)):
        cand = prefix + '/' + chain[i]
        found = _dataset_part(cand, names, thispart)
        if found:
            return found + (i + 1,)
        if cand not in folders:
            return None
        prefix = cand
    return None

def _attribute_chain(node):
    """The names of an attribute chain "a.b.c" (["a", "b", "c"]), or None."""
    chain = []
    while isinstance(node, ast.Attribute):
        chain.append(node.attr)
        node = node.value
    if not isinstance(node, ast.Name):
        return None
    chain.append(node.id)
    return chain[::-1]

def _substitute_scoped(names, expression, thispart):
    """(Feusz) _substitute() for expressions with lambdas or
    comprehensions: their own variables are not datasets (Veusz replaces
    them by datasets of the same name: Veusz #606); (dataset hierarchy H3)
    and for the attribute notation, "run1.x" for `run1/x`. None if the
    expression does not parse."""
    quoted = []

    def unquote(m):
        if m.group(0)[0] != '`':
            return m.group(0)
        quoted.append(m.group(0)[1:-1])
        return '_FEUSZ_BQ_%i_' % (len(quoted) - 1)

    try:
        tree = ast.parse(_literal_re.sub(unquote, expression), mode='eval')
    except SyntaxError:
        return None
    def through_folder(n):
        chain = _attribute_chain(n) if isinstance(n, ast.Attribute) else None
        return chain is not None and _folder_dataset(chain, names, thispart) is not None

    if not any(isinstance(n, _BOUND_NODES) or through_folder(n) for n in ast.walk(tree)):
        return None

    def ds(name, part):
        return ast.Call(func=ast.Name(id='_DS_', ctx=ast.Load()),
                        args=[ast.Constant(name), ast.Constant(part)], keywords=[])

    class Replace(ast.NodeTransformer):
        def __init__(self):
            self.bound = []

        def scoped(self, node, bound):
            self.bound.append(set(bound))
            node = self.generic_visit(node)
            self.bound.pop()
            return node

        def visit_Lambda(self, node):
            a = node.args
            args = a.posonlyargs + a.args + a.kwonlyargs + [x for x in (a.vararg, a.kwarg) if x]
            # (defaults are outside the lambda's scope)
            a.defaults = [self.visit(d) for d in a.defaults]
            a.kw_defaults = [self.visit(d) if d else d for d in a.kw_defaults]
            self.bound.append({x.arg for x in args})
            node.body = self.visit(node.body)
            self.bound.pop()
            return node

        def visit_comp(self, node):
            targets = {n.id for g in node.generators for n in ast.walk(g.target)
                       if isinstance(n, ast.Name)}
            # (the first iterable is outside the comprehension's scope)
            node.generators[0].iter = self.visit(node.generators[0].iter)
            return self.scoped(node, targets)

        visit_ListComp = visit_SetComp = visit_DictComp = visit_GeneratorExp = visit_comp

        def visit_Attribute(self, node):
            chain = _attribute_chain(node)
            if (chain is not None and isinstance(node.ctx, ast.Load) and
                    not any(chain[0] in b for b in self.bound)):
                found = _folder_dataset(chain, names, thispart)
                if found:
                    name, part, used = found
                    out = ds(name, part)
                    # (the attributes after it: "run1.x.mean()")
                    for attr in chain[used:]:
                        out = ast.Attribute(value=out, attr=attr, ctx=ast.Load())
                    return out
            return self.generic_visit(node)

        def visit_Name(self, node):
            m = re.fullmatch(r'_FEUSZ_BQ_([0-9]+)_', node.id)
            if m:
                return ds(quoted[int(m.group(1))], thispart)
            if not isinstance(node.ctx, ast.Load) or any(node.id in b for b in self.bound):
                return node
            found = _dataset_part(node.id, names, thispart)
            return ds(*found) if found else node

    return ast.unparse(ast.fix_missing_locations(Replace().visit(tree)))

@functools.lru_cache(maxsize=512)
def _substitute(names, expression, thispart):
    """Veusz substituteDatasets(): dataset names become _DS_(name, part)."""
    scoped = _substitute_scoped(names, expression, thispart)
    if scoped is not None:
        return scoped
    # (what is within strings is left as it is; Veusz replaces it too)
    bits = []
    for i, piece in enumerate(_literal_re.split(expression)):
        if i % 2 and piece[0] != '`':
            bits.append(piece)
        else:
            bits += _split_re.split(piece)
    def keyword(i):
        # (Feusz) "a" in "f(x, a=1)": an argument's name, not a dataset
        after = [b for b in bits[i + 1:i + 12] if b.strip()][:2]
        return after[:1] == ['='] and after[1:] != ['=']

    for i, bit in enumerate(bits):
        part = thispart
        if _quote_re.match(bit):
            bit = bit[1:-1]
            bits[i] = '_DS_(%s, %s)' % (repr(bit), repr(part))
        else:
            bitbits = bit.split('_')
            if len(bitbits) > 1:
                if bitbits[-1] in _PARTS:
                    part = bitbits.pop(-1)
                bit = '_'.join(bitbits)
            if bit in names and not keyword(i):
                bits[i] = '_DS_(%s, %s)' % (repr(bit), repr(part))
    return ''.join(bits)

class UnsafeExpression(Exception):
    pass

# What an untrusted document may use: Python builtins and numpy functions
# that only compute (no files, no callbacks, no object access), numpy's
# ufuncs and float constants, and these modules for AddCustom('import').
_SAFE_BUILTINS = (
    'abs', 'all', 'any', 'bool', 'complex', 'divmod', 'enumerate', 'float',
    'int', 'len', 'list', 'max', 'min', 'range', 'reversed', 'round',
    'slice', 'sorted', 'str', 'sum', 'tuple', 'zip')
_SAFE_NUMPY = frozenset("""
    all allclose amax amin angle any append arange argmax argmin argsort
    argwhere around array array_equal asarray atleast_1d atleast_2d average
    bincount bool_ broadcast_to clip column_stack complex128 concatenate
    convolve copy corrcoef correlate count_nonzero cov cross cumprod cumsum
    diag diagonal diff digitize dot ediff1d empty_like expand_dims eye
    flatnonzero flip fliplr flipud float32 float64 full full_like geomspace
    gradient histogram histogram2d histogram_bin_edges hstack identity imag
    in1d inner int32 int64 interp isclose isin isscalar kron linspace
    logspace max mean median meshgrid min moveaxis nan_to_num nanargmax
    nanargmin nancumprod nancumsum nanmax nanmean nanmedian nanmin
    nanpercentile nanprod nanquantile nanstd nansum nanvar ndim nonzero
    ones ones_like outer percentile piecewise polyfit polyval prod ptp
    quantile ravel real repeat reshape resize roll rot90 round searchsorted
    select shape size sort squeeze stack std swapaxes take tile trace
    transpose trapezoid trapz tri tril triu trim_zeros union1d unique
    unwrap var vstack where zeros zeros_like
    """.split()) - {'piecewise'}
_SAFE_MODULES = frozenset(('numpy', 'numpy.fft', 'numpy.linalg', 'math', 'cmath'))
_SAFE_SYMBOLS = {
    'numpy.fft': frozenset("""
        fft fft2 fftfreq fftn fftshift hfft ifft ifft2 ifftn ifftshift ihfft
        irfft irfft2 irfftn rfft rfft2 rfftfreq rfftn
        """.split()),
    'numpy.linalg': frozenset("""
        cholesky cond cross det diagonal eig eigh eigvals eigvalsh inv lstsq
        matmul matrix_norm matrix_power matrix_rank matrix_transpose
        multi_dot norm outer pinv qr slogdet solve svd svdvals tensordot
        tensorinv tensorsolve trace vecdot vector_norm
        """.split())}
_MAX_LENGTH = 10000
_MAX_EXPONENT = 1000

_ALLOWED_NODES = (
    ast.Expression, ast.BinOp, ast.UnaryOp, ast.BoolOp, ast.Compare, ast.IfExp,
    ast.Call, ast.Name, ast.Constant, ast.Subscript, ast.Slice, ast.Tuple,
    ast.List, ast.keyword, ast.operator, ast.unaryop, ast.cmpop, ast.boolop,
    ast.expr_context)

def _big_number(node):
    if isinstance(node, ast.UnaryOp):
        node = node.operand
    return (isinstance(node, ast.Constant) and
            isinstance(node.value, (int, float, complex)) and
            not isinstance(node.value, bool) and abs(node.value) > _MAX_EXPONENT)

def _lang_texts(tree):
    """The ids of the dicts of texts given to LANG({'en': 'one', ...}):
    the only dicts allowed."""
    def text(n):
        return isinstance(n, ast.Constant) and isinstance(n.value, str)
    return {id(n.args[0]) for n in ast.walk(tree)
            if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and
            n.func.id == 'LANG' and len(n.args) == 1 and isinstance(n.args[0], ast.Dict) and
            all(map(text, n.args[0].keys + n.args[0].values))}

def _validate(tree, names):
    """Raise UnsafeExpression unless the expression only computes with
    allowed names: no attribute access, lambdas, comprehensions, ..."""
    lang = _lang_texts(tree)
    for node in ast.walk(tree):
        if not isinstance(node, _ALLOWED_NODES) and id(node) not in lang:
            raise UnsafeExpression('%s is not allowed' % type(node).__name__)
        if isinstance(node, ast.Name):
            if node.id not in names:
                raise UnsafeExpression("name '%s' is not allowed" % node.id)
        elif isinstance(node, ast.Call):
            if (isinstance(node.func, ast.Call) and isinstance(node.func.func, ast.Name) and
                    node.func.func.id == '_DS_'):
                continue # (a function of the document: nothing else can be called)
            if not isinstance(node.func, ast.Name):
                raise UnsafeExpression('only functions given by name can be called')
            if node.func.id == '_DS_' and not (
                    len(node.args) == 2 and not node.keywords and
                    all(isinstance(a, ast.Constant) and isinstance(a.value, str)
                        for a in node.args)):
                raise UnsafeExpression('invalid dataset reference')
        elif isinstance(node, ast.keyword):
            if node.arg is None:
                raise UnsafeExpression('** arguments are not allowed')
        elif isinstance(node, ast.BinOp):
            # 9**9**9 or 1 << 10**9 would run (almost) for ever
            if isinstance(node.op, ast.Pow):
                r = node.right
                if (isinstance(r, ast.BinOp) and isinstance(r.op, ast.Pow)) or _big_number(r):
                    raise UnsafeExpression('exponent is too large')
            elif isinstance(node.op, (ast.LShift, ast.RShift)) and not (
                    isinstance(node.right, ast.Constant) and not _big_number(node.right)):
                raise UnsafeExpression('shifts must be by a small constant')
        elif isinstance(node, ast.Constant):
            v = node.value
            if type(v) is int and v.bit_length() > 63:
                raise UnsafeExpression('integer is too large')
            if isinstance(v, (str, bytes)) and len(v) > _MAX_LENGTH:
                raise UnsafeExpression('string is too long')

# ---------------------------------------------------------------------------
# Resource limits for untrusted documents. The allow-list above stops an
# expression from doing anything but compute; these stop it computing for
# ever or filling the memory (review 9eb892f, finding 1). An untrusted
# evaluation has a deadline, checked by a profile hook on every Python call
# and by guards that the validated expression's operators are rewritten
# into. The guards keep Python integers below 2**63 (larger results become
# floats, as numpy's would overflow), limit the length of sequences and
# strings made by repetition, refuse object arrays and string formatting,
# and check the size of an array an operator, an index or a function would
# make before it is made. What cannot be estimated is refused. Work done inside one C call (one numpy operation on
# arrays of the limited size) is not interrupted, but each is bounded.

import operator, time

def _env_float(name, default):
    try:
        return float(os.environ.get(name, default))
    except ValueError:
        return float(default)

# seconds an untrusted document's evaluation may take
def _untrusted_timeout():
    return _env_float('FEUSZ_UNTRUSTED_TIMEOUT', 10)
# elements of an array or sequence an untrusted expression may make, beyond
# the size of what it is given (the document's own data)
_MAX_ELEMENTS = 1 << 22
_MAX_INT_BITS = 63

class EvaluationTimeout(RuntimeError):
    """An untrusted evaluation ran past its deadline. (Code that catches it
    and goes on is stopped again at its next call.)"""

class EvaluationCancelled(RuntimeError):
    """The work this evaluation was for was cancelled (see CancelScope)."""

import threading

# (per thread: evaluations may run on a worker, review 9eb892f #12)
_state = threading.local()

def _deadline():
    """time.monotonic() when this thread's evaluation must stop, or None"""
    return getattr(_state, 'deadline', None)

def _timeout_message():
    return ('evaluation took longer than %g s; trust the document to allow '
            'longer computations' % _untrusted_timeout())

def _check():
    d = _deadline()
    if d is not None and time.monotonic() > d:
        raise EvaluationTimeout(_timeout_message())

def _cancel_check():
    if _feusz.cancel_requested():
        raise EvaluationCancelled('cancelled')

def _profile(frame, event, arg):
    # (each call: the deadline, if any; every 256th: cancellation, if the
    # thread's work can be cancelled)
    d = _state.deadline
    if d is not None and time.monotonic() > d:
        raise EvaluationTimeout(_timeout_message())
    if _state.cancellable:
        _state.calls += 1
        if not _state.calls & 255:
            _cancel_check()

class _limits:
    """The deadline (and profile hook) of an untrusted evaluation; nested
    evaluations keep the earliest deadline. Trusted ones have none, but
    stop when the work they are for is cancelled."""

    def __init__(self, trusted):
        self._on = not trusted

    def __enter__(self):
        self._saved = (_deadline(), getattr(_state, 'cancellable', False))
        self._profile = sys.getprofile()
        deadline = self._saved[0]
        if self._on:
            d = time.monotonic() + _untrusted_timeout()
            deadline = d if deadline is None else min(d, deadline)
        cancellable = _feusz.cancellable()
        # (before anything is changed: __exit__ is not called if it raises)
        if cancellable:
            _cancel_check()
        _state.deadline, _state.cancellable = deadline, cancellable
        _state.calls = 0
        if deadline is not None or cancellable:
            sys.setprofile(_profile)
        return self

    def __exit__(self, *exc):
        _state.deadline, _state.cancellable = self._saved
        sys.setprofile(self._profile)
        return False

class _unwatched:
    """Without the profile hook, for work of the driver itself that the
    length of an expression limits: checking and rewriting one calls so many
    small functions that the hook took most of its time (over 10 s for 2000
    names in a build with the address sanitizer). The deadline is looked at
    when it ends."""

    def __enter__(self):
        self._profile = sys.getprofile()
        sys.setprofile(None)

    def __exit__(self, *exc):
        sys.setprofile(self._profile)
        if exc[0] is None:
            _check()
        return False

def _too_large(what='the result'):
    return UnsafeExpression('%s would be too large for an untrusted document '
                            '(trust the document to allow it)' % what)

# (strings up to this many characters are taken as single items)
_SHORT_TEXT = 16
_SCALARS = frozenset((int, float, complex, bool, type(None)))

class _Measure:
    """How large values are, before anything is done with them: `items`,
    the elements their lists would have written out in full (a list may
    hold the same one many times: [[0]*n]*n), `data`, the elements of the
    different arrays in them, `width`, the bytes of the longest text, and
    `arrays`, whether a list holds arrays of several elements. Refuses
    object arrays, and lists that are too large."""

    def __init__(self, *values):
        self.items = self.data = self.width = 0
        self.arrays = False
        self._seen = {}     # (id: elements)
        for v in values:
            self._widest = 0
            n = self._walk(v, 0)
            if isinstance(v, (list, tuple)):
                self.items += n
            self.width += self._widest
        if self.items > _MAX_ELEMENTS + self.data or (
                self.items * self.width > 16 * self.limit()):
            raise _too_large('a list')

    def _walk(self, v, depth):
        import numpy as N
        if isinstance(v, N.ndarray):
            if v.dtype.hasobject:
                raise UnsafeExpression(
                    'object arrays are not allowed in an untrusted document')
            if id(v) not in self._seen:
                self._seen[id(v)] = v.size
                self.data += v.size
            if v.dtype.itemsize > 16:
                self._widest = max(self._widest, v.dtype.itemsize)
            if depth and v.size > 1:
                self.arrays = True
            return v.size
        if isinstance(v, (str, bytes)):
            if len(v) > _SHORT_TEXT:
                self._widest = max(self._widest, len(v) * 4)
            return 1
        if isinstance(v, range):
            return len(v)
        if isinstance(v, (list, tuple)):
            n = self._seen.get(id(v))
            if n is None:
                if _SCALARS.issuperset(map(type, v)):
                    n = len(v)
                else:
                    if depth > 100:
                        raise UnsafeExpression('lists are nested too deeply')
                    # (the same item many times is looked at once)
                    items = dict(zip(map(id, v), v))
                    if len(items) == len(v):
                        n = builtins.sum(self._walk(x, depth + 1) for x in v)
                    else:
                        n = builtins.sum(self._walk(items[i], depth + 1) * k for i, k in
                                         collections.Counter(map(id, v)).items())
                self._seen[id(v)] = n
            return n
        return 1

    def limit(self):
        """Elements the result may have: more for a document with more."""
        return max(_MAX_ELEMENTS, self.data)

    def check(self, n, what='the result', width=0):
        """Refuse a result of `n` elements, of `width` bytes if large."""
        limit = self.limit()
        # (not n > limit: n may be NaN)
        if not n <= limit or n * max(self.width, width) > 16 * limit:
            raise _too_large(what)

def _shape(v):
    """numpy.shape(v) without making a list into an array. (Where the items
    of a list differ in shape, numpy refuses it.)"""
    if isinstance(v, (list, tuple)):
        return (len(v),) + (_shape(v[0]) if v else ())
    return (len(v),) if isinstance(v, range) else getattr(v, 'shape', ())

def _broadcast_size(values):
    """The largest result of broadcasting any two of the values, or all."""
    import numpy as N
    shapes = [_shape(v) for v in values if isinstance(v, (N.ndarray, list, tuple, range))]
    shapes = list(dict.fromkeys(shapes))
    groups = [shapes] + [(a, b) for i, a in enumerate(shapes) for b in shapes[:i]]
    most = 1
    for g in groups:
        try:
            most = max(most, _product(N.broadcast_shapes(*g)))
        except ValueError:
            pass  # (these do not go together: numpy will say so)
    return most

def _check_broadcast(*values):
    """Refuse operands whose broadcast result is too large."""
    import numpy as N
    if any(isinstance(v, (N.ndarray, list, tuple, range, str, bytes)) for v in values):
        m = _Measure(*values)
        m.check(_broadcast_size(values))

def _no_array_items(*values):
    """Refuse lists of arrays where Python would compare their items: the
    arrays in them would be broadcast."""
    if _Measure(*values).arrays:
        raise UnsafeExpression('lists of arrays cannot be compared in an untrusted document')

def _int(v):
    return type(v) is int  # (not bool)

def _cap_int(r):
    if _int(r) and r.bit_length() > _MAX_INT_BITS:
        return float(r)
    return r

_BINOPS = {
    'Add': operator.add, 'Sub': operator.sub, 'Mult': operator.mul,
    'MatMult': operator.matmul, 'Div': operator.truediv,
    'FloorDiv': operator.floordiv, 'Mod': operator.mod, 'Pow': operator.pow,
    'LShift': operator.lshift, 'RShift': operator.rshift,
    'BitOr': operator.or_, 'BitXor': operator.xor, 'BitAnd': operator.and_}

def _binop(op, a, b):
    """An operator of an untrusted expression (see above)."""
    import numpy as N
    _check()
    f = _BINOPS[op]
    # (True and False count as 1 and 0)
    if isinstance(a, int) and isinstance(b, int):
        a, b = (int(a), int(b)) if op in ('Pow', 'Mult', 'LShift') else (a, b)
        if op == 'Pow' and b > 0 and abs(a) > 1 and a.bit_length() * b > _MAX_INT_BITS:
            return float(a) ** b
        if op == 'Mult' and a.bit_length() + b.bit_length() > _MAX_INT_BITS:
            return float(a) * float(b)
        if op == 'LShift' and b > 0 and a and a.bit_length() + b > _MAX_INT_BITS:
            return float(a) * 2.0 ** b
        return _cap_int(f(a, b))
    seqs = (str, bytes, list, tuple)
    if isinstance(a, seqs) or isinstance(b, seqs):
        if op == 'Mod' and isinstance(a, (str, bytes)):
            raise UnsafeExpression('string formatting is not allowed in an untrusted document')
        if op == 'Mult':
            seq, n = (a, b) if isinstance(a, seqs) else (b, a)
            # (numpy's integers repeat a sequence too)
            if isinstance(n, (int, N.integer, N.bool_)) and isinstance(seq, seqs):
                if len(seq) * max(int(n), 0) > _MAX_ELEMENTS:
                    raise _too_large()
                return seq * int(n)
        elif op == 'Add' and isinstance(a, seqs) and isinstance(b, seqs):
            if len(a) + len(b) > max(_MAX_ELEMENTS, len(a), len(b)):
                raise _too_large()
            return a + b
    if op == 'MatMult':
        _Measure(a, b).check(_dot_size(a, b))
    else:
        _check_broadcast(a, b)
    return f(a, b)

_CMPOPS = {
    'Eq': operator.eq, 'NotEq': operator.ne, 'Lt': operator.lt, 'LtE': operator.le,
    'Gt': operator.gt, 'GtE': operator.ge, 'Is': operator.is_, 'IsNot': operator.is_not,
    'In': lambda a, b: a in b, 'NotIn': lambda a, b: a not in b}

def _compare(ops, *values):
    """A comparison (chain) of an untrusted expression: Python's result,
    with each pair's broadcast size checked. (The operands are all
    evaluated first.)"""
    _check()
    r = True
    for i, op in enumerate(ops):
        a, b = values[i], values[i + 1]
        if op not in ('Is', 'IsNot'):
            if isinstance(a, (list, tuple)) or isinstance(b, (list, tuple)):
                _no_array_items(a, b)
            _check_broadcast(a, b)
        r = _CMPOPS[op](a, b)
        if i + 1 < len(ops) and not r:
            return r
    return r

def _index(v, i):
    """v[i] of an untrusted expression: indexing with arrays can make a
    result much larger than v or i."""
    import numpy as N
    _check()
    if isinstance(v, N.ndarray):
        items = i if isinstance(i, tuple) else (i,)
        if any(isinstance(x, (N.ndarray, list, tuple, range)) for x in items):
            m = _Measure(v, *items)
            m.check(_index_size(v, items))
    return v[i]

def _index_size(v, items):
    import numpy as N
    picked, used, n = [], 0, 1
    after = 0       # (dimensions used by the items after "...")
    arrays = [N.asarray(x) if isinstance(x, (N.ndarray, list, tuple, range)) else x
              for x in items]
    dims = [x.ndim if isinstance(x, N.ndarray) and x.dtype == bool else 0 if x is None else 1
            for x in arrays]
    for at, x in enumerate(arrays):
        if x is Ellipsis:
            after = builtins.sum(dims[at + 1:])
            n *= _product(v.shape[used:max(v.ndim - after, used)])
            used = max(v.ndim - after, used)
            continue
        if isinstance(x, N.ndarray):
            picked.append((int(N.count_nonzero(x)),) if x.dtype == bool else x.shape)
        elif isinstance(x, slice) and used < v.ndim:
            n *= len(range(*x.indices(v.shape[used])))
        used += dims[at]
    try:
        n *= _product(N.broadcast_shapes(*picked))
    except ValueError:
        return 0  # (numpy will say so)
    return n * _product(v.shape[used:])

class _Guard(ast.NodeTransformer):
    """Operators, comparisons and indexing of a validated untrusted
    expression as calls of _binop, _compare and _index (names the
    expression cannot use: they start with "_")."""

    def visit_BinOp(self, node):
        self.generic_visit(node)
        return ast.copy_location(ast.Call(
            func=ast.Name('_B_', ast.Load()),
            args=[ast.Constant(type(node.op).__name__), node.left, node.right],
            keywords=[]), node)

    def visit_Compare(self, node):
        self.generic_visit(node)
        ops = ast.Tuple([ast.Constant(type(o).__name__) for o in node.ops], ast.Load())
        return ast.copy_location(ast.Call(
            func=ast.Name('_C_', ast.Load()),
            args=[ops, node.left] + list(node.comparators), keywords=[]), node)

    def visit_Subscript(self, node):
        self.generic_visit(node)

        def index(n):
            if isinstance(n, ast.Slice):
                return ast.Call(func=ast.Name('_L_', ast.Load()), keywords=[],
                                args=[x or ast.Constant(None) for x in (n.lower, n.upper, n.step)])
            if isinstance(n, ast.Tuple):
                return ast.Tuple([index(x) for x in n.elts], ast.Load())
            return n

        return ast.copy_location(ast.Call(
            func=ast.Name('_I_', ast.Load()), args=[node.value, index(node.slice)],
            keywords=[]), node)

def _guarded(tree):
    return ast.fix_missing_locations(_Guard().visit(tree))

# The functions of an untrusted context. Before each call, its arguments
# are measured and given their names, so that it does not matter how they
# were passed, and the size of the result is estimated by the function's
# entry in _SIZES, or as that of its arguments broadcast together. A call
# whose size cannot be told is refused. (Functions that reduce or keep
# the size of their arguments need no entry.)

def _product(shape):
    n = 1
    for d in shape:
        n *= int(d)
    return n

def _count(v):
    """A number of elements given as an argument"""
    n = float(v)
    if n != n or n == float('inf'):
        raise _too_large()
    return max(n, 0)

def _shape_size(shape):
    import numpy as N
    n = 1
    for d in N.asarray(shape, dtype=float).ravel().tolist():
        n *= _count(d)
    return n

def _elements(v):
    """Elements of a value as an array"""
    m = _Measure(v)
    return m.items if isinstance(v, (list, tuple)) else _size(v)

def _size(v):
    import numpy as N
    return v.size if isinstance(v, N.ndarray) else len(v) if isinstance(v, range) else 1

def _along(a, axis):
    """Elements of `a` for each one along the axis (all as one by default)"""
    import numpy as N
    if axis is None:
        return 1
    shape = _shape(a)
    n = _elements(a)
    for ax in N.atleast_1d(axis).tolist():
        n = n // max(shape[ax], 1)
    return n

def _arange_size(p):
    import math
    start, stop, step = p.get('start'), p.get('stop'), p.get('step')
    if stop is None:
        start, stop = 0, start
    start, step = 0 if start is None else start, 1 if step is None else step
    if float(step) == 0:
        return 0  # (numpy says what is wrong)
    return max(math.ceil((float(stop) - float(start)) / float(step)), 0)

def _spaced_size(p):
    ends = [p[k] for k in ('start', 'stop', 'base') if p.get(k) is not None]
    return _count(p.get('num', 50)) * _broadcast_size(ends)

def _square_size(p):
    n = p['N']
    m = p.get('M')
    return _count(n) * _count(n if m is None else m)

def _repeat_size(p):
    import numpy as N
    a, r = p['a'], N.asarray(p['repeats'], dtype=float)
    if r.size == 1:
        return _elements(a) * _count(r.ravel()[0])
    return float(N.sum(r)) * _along(a, p.get('axis')) if p.get('axis') is not None else (
        float(N.sum(r)))

def _diag_size(p):
    import numpy as N
    v = N.asarray(p['v'])
    return (v.size + abs(int(p.get('k', 0)))) ** 2 if v.ndim == 1 else v.size

def _bins(bins, p):
    """The bins of a histogram"""
    import numpy as N
    if isinstance(bins, str):
        # (numpy chooses the number: these methods have no limit)
        if p.get('range') is not None or bins not in ('sqrt', 'sturges', 'rice', 'scott',
                                                      'doane', 'auto', 'fd'):
            raise UnsafeExpression("bins=%r is not allowed in an untrusted document" % bins)
        if bins in ('auto', 'fd'):
            a = N.asarray(p['a'], dtype=float)
            if a.size:
                q75, q25 = N.percentile(a, [75, 25])
                width = 2 * (q75 - q25) * a.size ** (-1 / 3)
                if width > 0:
                    return float(N.ptp(a)) / width
        return 1
    if N.ndim(bins) == 0:
        return _count(bins)
    return _elements(bins)

def _histogram2d_size(p):
    bins = p.get('bins', 10)
    if isinstance(bins, (list, tuple)) and len(bins) == 2:
        return _bins(bins[0], p) * _bins(bins[1], p)
    if isinstance(bins, (list, tuple)) and len(bins) == 1:
        bins = bins[0]
    return _bins(bins, p) ** 2

def _bincount_size(p):
    import numpy as N
    x = N.asarray(p['x'])
    return max(float(N.max(x)) + 1 if x.size else 0, _count(p.get('minlength') or 0))

def _cov_size(p):
    import numpy as N
    k = 0
    for v in (p.get('m', p.get('x')), p.get('y')):
        if v is not None:
            v = N.asarray(v)
            k += 1 if v.ndim < 2 else v.shape[0 if p.get('rowvar', True) else 1]
    return k * k

def _dot_size(a, b):
    import numpy as N
    a, b = _shape(a), _shape(b)
    if not a or not b:
        return max(_product(a), _product(b))
    k = max(a[-1], 1)
    return (_product(a) // k) * (_product(b) // k)

def _tensordot_size(p):
    import numpy as N
    a, b, axes = _shape(p[0]), _shape(p[1]), p.get('axes', 2)
    if N.ndim(axes) == 0:
        k = int(axes)
        shared = _product(a[len(a) - k:]) if k > 0 else 1
    else:
        shared = _product([a[i] for i in N.atleast_1d(axes[0]).tolist()])
    shared = max(shared, 1)
    return (_product(a) // shared) * (_product(b) // shared)

def _multi_dot_size(p):
    import numpy as N
    shapes = [_shape(v) for v in p['arrays']]
    return max([s[0] for s in shapes]) * max([s[-1] for s in shapes])

def _select_size(p):
    return _broadcast_size(list(p['condlist']) + list(p['choicelist']) + [p.get('default', 0)])

def _polyval_size(p):
    import numpy as N
    c = _shape(p['p'])
    return _elements(p['x']) * _product(c[1:])

def _polyfit_size(p):
    import numpy as N
    return _elements(p['x']) * (_count(N.max(N.asarray(p['deg'], dtype=float))) + 1)

def _isin_size(p):
    if p.get('kind') == 'table':
        raise UnsafeExpression("kind='table' is not allowed in an untrusted document")
    return max(_elements(v) for v in list(p.values())[:2])

def _svd_size(p):
    import numpy as N
    shape = _shape(p['a'])
    n = _product(shape)
    if p.get('full_matrices', True) and p.get('compute_uv', True) and len(shape) >= 2:
        return _product(shape[:-2]) * max(shape[-2:]) ** 2
    return n

def _qr_size(p):
    import numpy as N
    shape = _shape(p['a'])
    if p.get('mode', 'reduced') == 'complete' and len(shape) >= 2:
        return _product(shape[:-2]) * max(shape[-2:]) ** 2
    return _product(shape)

def _fft_size(p):
    n = p.get('n')
    return _elements(p['a']) if n is None else _count(n) * _along(p['a'], p.get('axis', -1))

def _fftn_size(p):
    # (the axes transformed get the sizes s; the others keep theirs)
    s = p.get('s')
    if s is None:
        return _elements(p['a'])
    axes = p.get('axes')
    if axes is None:
        axes = list(range(-len(s), 0))
    return _shape_size(s) * _along(p['a'], axes)

def _shaped_like(p):
    shape = p.get('shape')
    return _shape_size(shape) if shape is not None else _elements(p.get('a', p.get('prototype')))

def _joined(name):
    return lambda p: _elements(p[name])

def _pair(a, b, size=lambda x, y: x * y):
    return lambda p: size(_elements(p[a]), _elements(p[b]))

def _both(x, y):
    return x + y

_SIZES = {
    'zeros': lambda p: _shape_size(p['shape']),
    'ones': lambda p: _shape_size(p['shape']),
    'full': lambda p: _shape_size(p['shape']),
    'empty_like': _shaped_like, 'zeros_like': _shaped_like, 'ones_like': _shaped_like,
    'full_like': _shaped_like,
    'arange': _arange_size,
    'linspace': _spaced_size, 'logspace': _spaced_size, 'geomspace': _spaced_size,
    'eye': _square_size, 'tri': _square_size,
    'identity': lambda p: _count(p['n']) ** 2,
    'tile': lambda p: _elements(p['A']) * _shape_size(p['reps']),
    'repeat': _repeat_size,
    'resize': lambda p: _shape_size(p['new_shape']),
    'broadcast_to': lambda p: _shape_size(p['shape']),
    'outer': _pair(0, 1), 'kron': _pair(0, 1),
    'meshgrid': lambda p: len(p['xi']) * _product([_elements(x) for x in p['xi']]),
    'diag': _diag_size,
    'histogram': lambda p: _bins(p.get('bins', 10), p),
    'histogram_bin_edges': lambda p: _bins(p.get('bins', 10), p),
    'histogram2d': _histogram2d_size,
    'bincount': _bincount_size,
    'convolve': _pair('a', 'v', _both), 'correlate': _pair('a', 'v', _both),
    'polyfit': _polyfit_size, 'polyval': _polyval_size,
    'concatenate': _joined('arrays'), 'stack': _joined('arrays'),
    'hstack': _joined('tup'), 'vstack': _joined('tup'), 'column_stack': _joined('tup'),
    'append': _pair('arr', 'values', _both),
    'union1d': _pair('ar1', 'ar2', _both),
    'cov': _cov_size, 'corrcoef': _cov_size,
    'dot': lambda p: _dot_size(p['a'], p['b']), 'inner': lambda p: _dot_size(p['a'], p['b']),
    'matmul': lambda p: _dot_size(p[0], p[1]),
    'tensordot': _tensordot_size,
    'multi_dot': _multi_dot_size,
    'select': _select_size,
    'take': lambda p: _elements(p['indices']) * _along(p['a'], p.get('axis')),
    'isin': _isin_size, 'in1d': _isin_size,
    'svd': _svd_size, 'qr': _qr_size,
    'fftfreq': lambda p: _count(p['n']), 'rfftfreq': lambda p: _count(p['n']),
}
for _n in ('percentile', 'quantile', 'nanpercentile', 'nanquantile'):
    _SIZES[_n] = lambda p: _elements(p['q']) * _along(p['a'], p.get('axis'))
for _n in ('fft', 'ifft', 'rfft', 'irfft', 'hfft', 'ihfft'):
    _SIZES[_n] = _fft_size
for _n in ('fft2', 'ifft2', 'fftn', 'ifftn', 'rfft2', 'irfft2', 'rfftn', 'irfftn'):
    _SIZES[_n] = _fftn_size
del _n

# the parameters of numpy's functions written in C, which do not tell them
_PARAMETERS = {
    'arange': ('start', 'stop', 'step', 'dtype'),
    'array': ('object', 'dtype'), 'asarray': ('a', 'dtype', 'order'),
    'bincount': ('x', 'weights', 'minlength'),
    'concatenate': ('arrays', 'axis', 'out', 'dtype'),
    'dot': ('a', 'b', 'out'), 'inner': ('a', 'b'),
    'empty_like': ('prototype', 'dtype', 'order', 'subok', 'shape'),
    'where': ('condition', 'x', 'y'), 'zeros': ('shape', 'dtype', 'order'),
}

def _named(name, sig, args, kwargs):
    """The arguments by parameter name (and the first two by number)."""
    if sig is not None:
        p = dict(sig.bind(*args, **kwargs).arguments)
    else:
        p = dict(zip(_PARAMETERS.get(name, ()), args))
        p.update(kwargs)
    values = list(p.values()) if sig is not None or len(args) < 2 else list(args)
    for i, v in enumerate(values[:2]):
        p[i] = v
    return p

# (the wrappers of types stand for them as dtypes: zeros(3, int))
def _unwrapped(v):
    return getattr(v, '_feusz_type', v)

def _dtype_width(values):
    """The bytes of an item of the dtypes among the arguments, if more than
    a number's. Refuses those that hold objects."""
    import numpy as N
    width = 0
    for v in values:
        if isinstance(v, str) and len(v) <= 1000 or isinstance(v, (type, N.dtype)) or (
                isinstance(v, tuple) and v and isinstance(_unwrapped(v[0]), (str, type)) or
                isinstance(v, list) and v and isinstance(v[0], tuple) and v[0] and
                isinstance(v[0][0], str)):
            try:
                d = N.dtype([tuple(map(_unwrapped, x)) if isinstance(x, tuple) else x
                             for x in v] if isinstance(v, list) else
                            tuple(map(_unwrapped, v)) if isinstance(v, tuple) else v)
            except Exception:
                continue  # (not a dtype)
            if d.hasobject:
                raise UnsafeExpression(
                    'object arrays are not allowed in an untrusted document')
            if d.itemsize > 16:
                width = max(width, d.itemsize)
    return width

def _limited_function(name, f):
    """`f` checking the deadline and its arguments, and the size of its
    result before it is made."""
    import inspect
    import numpy as N
    size = _SIZES.get(name)
    sig = None
    if size is not None and not isinstance(f, N.ufunc) and name not in _PARAMETERS:
        try:
            sig = inspect.signature(f)
        except (TypeError, ValueError):
            pass

    def limited(*args, **kwargs):
        _check()
        args = [_unwrapped(v) for v in args]
        kwargs = {k: _unwrapped(v) for k, v in kwargs.items()}
        if 'signature' in kwargs or 'sig' in kwargs:
            raise UnsafeExpression('signature= is not allowed in an untrusted document')
        values = args + list(kwargs.values())
        m = _Measure(*values)
        width = _dtype_width(values)
        if size is not None:
            try:
                p = _named(name, sig, args, kwargs)
                if name == 'arange' and len(args) == 1 and 'stop' not in kwargs:
                    p = {**kwargs, 'stop': args[0]}
                n = size(p)
            except (UnsafeExpression, EvaluationTimeout, EvaluationCancelled):
                raise
            except Exception as e:
                raise UnsafeExpression('%s(): cannot tell the size of the result (%s: %s)' % (
                    name, type(e).__name__, e))
        else:
            n = _broadcast_size(values)
        m.check(n, 'the result of %s()' % name)
        # (texts and dtypes: for each item given too)
        m.check(max(n, 1), 'the result of %s()' % name, width)
        if width and m.items + m.data > 1:
            m.check(max(m.items, m.data), 'the result of %s()' % name, width)
        return f(*args, **kwargs)
    limited.__name__ = name
    if isinstance(f, type):
        limited._feusz_type = f
    return limited

# Python's builtins

def _safe_range(*args):
    r = range(*args)
    if len(r) > _MAX_ELEMENTS:
        raise _too_large('range()')
    return r

def _safe_sum(iterable, start=0):
    _check()
    if not isinstance(start, (int, float, complex)):
        raise UnsafeExpression('sum() of sequences is not allowed in an untrusted document')
    if isinstance(iterable, (list, tuple)):
        _Measure(iterable)
        if not _SCALARS.issuperset(map(type, iterable)):
            # (arrays are broadcast together)
            for v in iterable:
                start = _binop('Add', start, v)
            return start
    return _cap_int(builtins.sum(iterable, start))

def _safe_zip(*args, strict=False):
    _check()
    n = min([len(a) for a in args], default=0)
    if n * len(args) > _MAX_ELEMENTS:
        raise _too_large('zip()')
    return list(zip(*args, strict=strict))

def _safe_enumerate(iterable, start=0):
    _check()
    if len(iterable) * 2 > _MAX_ELEMENTS:
        raise _too_large('enumerate()')
    return list(enumerate(iterable, start))

def _safe_reversed(v):
    _check()
    return list(reversed(v))

def _safe_divmod(a, b):
    return (_binop('FloorDiv', a, b), _binop('Mod', a, b))

def _safe_round(number, ndigits=None):
    _check()
    # (Python computes 10**ndigits)
    if ndigits is not None and not abs(ndigits) <= 1000:
        raise UnsafeExpression('round() to so many digits is not allowed')
    return round(number, ndigits)

def _measured(f, name, compares=False):
    """The builtin `f` for lists that are not too large; if it `compares`
    their items, not those of arrays"""
    def limited(*args, **kwargs):
        _check()
        if compares:
            _no_array_items(*args)
            if len(args) > 1:
                _check_broadcast(*args)
        else:
            _Measure(*args)
        return f(*args, **kwargs)
    limited.__name__ = name
    if isinstance(f, type):
        limited._feusz_type = f
    return limited

def _int_result(f, name):
    """`f` refusing integers of more than 63 bits (int(1e300), floor(...))"""
    def limited(*args, **kwargs):
        _check()
        _Measure(*args)
        r = f(*args, **kwargs)
        if _int(r) and r.bit_length() > _MAX_INT_BITS:
            raise OverflowError('%s() gives an integer too large for an untrusted '
                                'document' % name)
        return r
    limited.__name__ = name
    if isinstance(f, type):
        limited._feusz_type = f
    return limited

def _untrusted_builtins():
    b = {n: getattr(builtins, n) for n in _SAFE_BUILTINS}
    b.update(range=_safe_range, sum=_safe_sum, zip=_safe_zip, enumerate=_safe_enumerate,
             reversed=_safe_reversed, divmod=_safe_divmod, int=_int_result(int, 'int'),
             round=_int_result(_safe_round, 'round'))
    for n in ('str', 'list', 'tuple'):
        b[n] = _measured(b[n], n)
    for n in ('max', 'min', 'sorted', 'all', 'any'):
        b[n] = _measured(b[n], n, True)
    return b

def _filled(v, shape, trusted):
    """v + zeros(shape): a value for each point"""
    import numpy as N
    zeros = N.zeros(shape)
    return v + zeros if trusted else _binop('Add', v, zeros)

def _limit_for(*values):
    return _Measure(*values).limit()

def _result(v, trusted):
    """The value of an expression: an untrusted one's is checked, since it
    is made into an array next."""
    if not trusted:
        _Measure(v)
    return v

# (these compute with unbounded integers before returning)
_UNSAFE_MATH = frozenset(('factorial', 'comb', 'perm', 'prod', 'lcm'))

def _untrusted_value(name, val, module=None):
    """What an untrusted context holds for `val`: guarded if need be, or
    None if it may not be used."""
    if module in ('math', 'cmath'):
        if name in _UNSAFE_MATH:
            return None
        return _int_result(val, name) if callable(val) else val
    return _limited_function(name, val) if callable(val) else val

def _allowed_names(ctx):
    names = {n for n in ctx if n[:1] != '_'}
    b = ctx.get('__builtins__')
    if isinstance(b, dict):  # untrusted: the allowed builtins
        names.update(b)
    return names

def _dataset(name, part):
    """_DS_(name, part): the values of a dataset, as a new numpy array."""
    import numpy as N
    v = _feusz.dataset(name, part)
    if isinstance(v, tuple):
        if type(v[0]) is str:
            return _Function(*v)
        return N.frombuffer(v[0], dtype=N.float64).reshape(v[1]).copy()
    if type(v) is float: # (a variable: numpy's division by zero, ...)
        return N.float64(v)
    return v

_calls = threading.local()  # (names: the functions being called)

class _Function:
    """(Feusz, plan 7.6) A function of the document. Called with the values
    of the variables it runs over, and those of parameters by name. Its
    expressions name datasets and parts at the top level; `ds`: what gives
    their values."""

    __slots__ = ('name', 'exprs', 'over', 'params', 'implicit', 'format', 'ds', '_code')
    __array_ufunc__ = None

    def __init__(self, name, exprs, over, params, implicit, format, ds=None):
        self.name, self.exprs, self.over, self.params = name, exprs, over, params
        self.implicit, self.format, self.ds = implicit, format, ds or _dataset
        self._code = None

    def _own(self):
        return frozenset(self.over) | frozenset(self.params)

    def substituted(self):
        """Its expressions, naming datasets and parts by _DS_()"""
        names = _feusz.context()[0]
        own = self._own()
        names = frozenset(n for n in names if n.split('/')[0] not in own)
        return [_substitute(names, e, 'data') for e in self.exprs]

    def _compiled(self):
        if self._code is None:
            _, imports, definitions, trusted = _feusz.context()
            ctx = _context(trusted, tuple(map(tuple, imports)), tuple(map(tuple, definitions)))[0]
            own = self._own()
            for e in self.exprs:
                _check_length(e, trusted)
            self._code = ([_compile(e, trusted, _allowed_names(ctx) | own | {'_DS_'},
                                    'function %s' % self.name, substituted=True)
                           for e in self.substituted()], ctx, trusted)
        return self._code

    def _top(self, name, part):
        # (in every data scope)
        return self.ds('/' + name.lstrip('/'), part)

    def param(self, name):
        """The value parameter `name` has of its own"""
        import numpy as N
        text = self.params[name]
        try:
            return N.float64(text)
        except ValueError:
            pass
        names, imports, definitions, trusted = _feusz.context()
        ctx = _context(trusted, tuple(map(tuple, imports)), tuple(map(tuple, definitions)))[0]
        try:
            out = N.asarray(_evaluate(ctx, names, trusted, text, 'data', None, self._top),
                            dtype=N.float64)
        except (UnsafeExpression, EvaluationTimeout, EvaluationCancelled):
            raise
        except Exception as e:
            raise RuntimeError("parameter '%s' of '%s': %s" % (name, self.name, e))
        if out.size != 1:
            raise RuntimeError("parameter '%s' of '%s' has %i values, not one" % (
                name, self.name, out.size))
        return N.float64(out.item())

    def bound(self, args, kwargs):
        """The values given by a call, by name"""
        if len(args) > len(self.over):
            raise TypeError("%s() runs over %s; its parameters are given by name" % (
                self.name, ', '.join(self.over)))
        values = dict(zip(self.over, args))
        for k, v in kwargs.items():
            if k in values:
                raise TypeError("%s(): '%s' is given twice" % (self.name, k))
            if k not in self.over and k not in self.params:
                raise TypeError("%s() has no parameter '%s'" % (self.name, k))
            values[k] = v
        missing = [n for n in self.over if n not in values]
        if missing:
            raise TypeError("%s() needs %s" % (self.name, ', '.join(missing)))
        return values

    def __call__(self, *args, **kwargs):
        values = self.bound(args, kwargs)
        names = _calls.__dict__.setdefault('names', [])
        if self.name in names:
            raise RuntimeError("Function '%s' depends on itself" % self.name)
        if len(names) >= 50:
            raise RuntimeError('functions call each other too deeply')
        names.append(self.name)
        try:
            _check()
            for p in self.params:
                if p not in values:
                    values[p] = self.param(p)
            codes, ctx, trusted = self._compiled()
            env = dict(ctx)
            env['_DS_'] = self._top
            env.update(values)
            out = [_result(eval(c, env), trusted) for c in codes]
        finally:
            names.pop()
        return out[0] if len(out) == 1 else tuple(out)

    def __str__(self):
        return _equation(self)

    def at(self, points, given=()):
        """It called with the (name, values) `points` of a plot, and those of
        its parameters among the (name, value) `given`: by their names if
        they are those it runs over, else in the order of the alphabet"""
        points = dict(points)
        if len(points) != len(self.over):
            raise RuntimeError("Function '%s' runs over %s" % (self.name, ', '.join(self.over)))
        if set(points) != set(self.over):
            points = dict(zip(self.over, [points[n] for n in sorted(points)]))
        return self(**points, **{n: v for n, v in given if n in self.params})

def _called(out, points, given=()):
    """The value of a plot's expression: a function alone is called"""
    return out.at(points, given) if isinstance(out, _Function) else out

def _with_parts(expr, own=()):
    """(Feusz, plan 7.6) An expression that uses no datasets, with the
    document's variables in it; `own`: the names it has a meaning of its
    own for. (As it is, if the document has none.)"""
    names = frozenset(n for n in _feusz.part_names() if n.split('/')[0] not in own)
    return _substitute(names, expr, 'data') if names else expr

_compiled = {}

def _check_length(expr, trusted):
    if not trusted and len(expr) > _MAX_LENGTH:
        raise UnsafeExpression('expression is too long')

def _compile(expr, trusted, names, what='<expression>', substituted=False):
    """The code of an expression (`substituted`: with datasets put in, its
    length checked before by _check_length())."""
    key = (expr, trusted, frozenset(names) if not trusted else None)
    code = _compiled.get(key)
    if code is None:
        if trusted:
            code = compile(expr, what, 'eval')
        else:
            if not substituted:
                _check_length(expr, trusted)
            with _unwatched():
                tree = ast.parse(expr, mode='eval')
                _validate(tree, names)
                code = compile(_guarded(tree), what, 'eval')
        if len(_compiled) > 1000:
            _compiled.clear()
        _compiled[key] = code
    return code

def _base_context(trusted):
    """Veusz Evaluate.update(), restricted for untrusted documents."""
    try:
        import numpy
    except ImportError:
        numpy = None
    ctx = {}
    if not trusted:
        ctx['__builtins__'] = _untrusted_builtins()
    if numpy is not None:
        for name, val in numpy.__dict__.items():
            if ((callable(val) or type(val) == float) and
                    name not in builtins.__dict__ and
                    name[:1] != '_' and name[-1:] != '_'):
                if (trusted or isinstance(val, numpy.ufunc) or type(val) == float or
                        name in _SAFE_NUMPY):
                    ctx[name] = val
    if trusted:
        ctx['os_path_join'] = os.path.join
        ctx['os_path_dirname'] = os.path.dirname
        ctx['ENVIRON'] = dict(os.environ)
    else:
        # (resource limits: see _binop)
        for name, val in list(ctx.items()):
            if name != '__builtins__':
                ctx[name] = _untrusted_value(name, val)
        ctx['_B_'] = _binop
        ctx['_C_'] = _compare
        ctx['_I_'] = _index
        ctx['_L_'] = slice
    ctx['veusz_markercodes'] = _MARKER_CODES
    return ctx

def _add_import(ctx, module, val, trusted, log):
    """Veusz Evaluate._updateImport()"""
    if not _module_re.match(module):
        log.append("Invalid module name '%s'" % module)
        return
    symbols = _identifier_split_re.findall(val)
    if not trusted and (module not in _SAFE_MODULES or not symbols):
        log.append("Did not import '%s' from module '%s': the document is not "
                   "trusted" % (', '.join(symbols), module))
        return
    try:
        if not symbols:
            exec('import %s' % module, ctx)
        elif trusted:
            exec('from %s import %s' % (module, ', '.join(symbols)), ctx)
        else:
            mod = importlib.import_module(module)
            for s in symbols:
                val = getattr(mod, s)
                if s[:1] == '_' or not callable(val) and type(val) != float or (
                        module == 'numpy' and s not in _SAFE_NUMPY and
                        not isinstance(val, type(mod.sin))) or (
                        module in _SAFE_SYMBOLS and s not in _SAFE_SYMBOLS[module]):
                    log.append("Did not import '%s' from module '%s': not allowed "
                               "in an untrusted document" % (s, module))
                elif _untrusted_value(s, val, module) is None:
                    log.append("Did not import '%s' from module '%s': it can compute "
                               "for too long in an untrusted document" % (s, module))
                else:
                    ctx[s] = _untrusted_value(s, val, module)
    except Exception:
        if symbols:
            log.append("Failed to import '%s' from module '%s'" % (
                ', '.join(symbols), module))
        else:
            log.append("Failed to import module '%s'" % module)

def _add_definition(ctx, name, val, trusted, log):
    """Veusz Evaluate._updateDefinition()"""
    if _identifier_re.match(name):
        target, defn, args = name, val, []
    else:
        m = _function_re.match(name)
        if not m:
            log.append("Invalid function or constant specification '%s'" % name)
            return
        target, argtext = m.group(1), m.group(2)
        defn = 'lambda %s: %s' % (argtext, val)
        args = _identifier_split_re.findall(argtext)
    # (the names of the guards, which it could replace)
    if not trusted and any(n[:1] == '_' for n in [target] + args):
        log.append("Unsafe definition '%s': names starting with '_' are not "
                   "allowed" % target)
        return
    try:
        if trusted:
            code = compile(defn, '<definition>', 'eval')
        else:
            if args or defn != val:
                # the lambda is ours: check its body
                _compile(val, False, _allowed_names(ctx) | set(args))
            else:
                _compile(val, False, _allowed_names(ctx))
            # (its operators guarded, as an expression's)
            code = compile(_guarded(ast.parse(defn, mode='eval')), '<definition>', 'eval')
        ctx[target] = eval(code, ctx)
    except UnsafeExpression as e:
        log.append("Unsafe definition '%s': %s" % (target, e))
    except EvaluationCancelled:
        raise # (not kept as if the definition were wrong: see _context())
    except Exception as e:
        log.append("Error evaluating '%s': '%s'" % (target, e))

_contexts = {}

def _context(trusted, imports, definitions):
    key = (trusted, imports, definitions)
    entry = _contexts.get(key)
    if entry is None:
        if len(_contexts) > 32:
            _contexts.clear()
        log = []
        ctx = _base_context(trusted)
        for module, val in imports:
            _add_import(ctx, module, val, trusted, log)
        for name, val in definitions:
            _add_definition(ctx, name, val, trusted, log)
        entry = _contexts[key] = (ctx, log)
    return entry

def _evaluate(ctx, names, trusted, expr, part, parametric=None, ds=None):
    """Evaluate a dataset expression (dataset names replaced by their part);
    `ds` gives the datasets' values in place of _dataset."""
    import numpy as N
    _check_length(expr, trusted)
    newexpr = _substitute(frozenset(names), expr, part)
    allowed = _allowed_names(ctx) | {'_DS_'}
    if parametric is not None:
        allowed.add('t')
    code = _compile(newexpr, trusted, allowed, substituted=True)
    env = dict(ctx)
    env['_DS_'] = ds or _dataset
    if parametric is not None:
        p = parametric
        if not trusted and p[2] > _MAX_ELEMENTS:
            raise _too_large('the parametric range')
        if p[2] >= 2:
            deltat = (p[1]-p[0]) / (p[2]-1)
            env['t'] = N.arange(p[2])*deltat + p[0]
        else:
            env['t'] = N.array([p[0]])
    return _result(eval(code, env), trusted)

def _numeric_rows(vals):
    """Veusz _returnNumericDataset() for 1D: the rows (data), (data,
    serr) or (data, perr, nerr) of an evaluated value."""
    import numpy as N
    try:
        arr = N.array(vals, dtype=N.float64)
    except (ValueError, TypeError):
        vals = list(vals)
        vals[0] = N.array(vals[0])
        minlen = len(vals[0])
        if len(vals) in (2, 3):
            for i in range(1, len(vals)):
                if N.isscalar(vals[i]):
                    vals[i] = N.zeros(minlen) + vals[i]
                else:
                    vals[i] = N.array(vals[i])
                    if vals[i].ndim != 1:
                        raise RuntimeError('Could not convert to array')
                minlen = min(minlen, len(vals[i]))
            for i in range(len(vals)):
                vals[i] = vals[i][:minlen]
        arr = N.array(vals, dtype=N.float64)
    if arr.ndim == 0:
        return arr.reshape(1, 1)
    if arr.ndim == 1:
        return arr.reshape(1, -1)
    if arr.ndim == 2 and arr.shape[0] in (2, 3):
        return arr
    raise RuntimeError('Expression has wrong dimensions')

# (Feusz, Veusz #593) functions of one value for each value, through
# which errors are carried
_ELEMENTWISE = frozenset((
    'abs', 'absolute', 'fabs', 'sqrt', 'cbrt', 'square', 'exp', 'exp2', 'expm1',
    'log', 'log10', 'log2', 'log1p', 'sin', 'cos', 'tan', 'arcsin', 'arccos',
    'arctan', 'sinh', 'cosh', 'tanh', 'arcsinh', 'arccosh', 'arctanh',
    'deg2rad', 'rad2deg', 'degrees', 'radians', 'reciprocal', 'power',
    'arctan2', 'hypot'))

def _error_carriers(expr):
    """The datasets whose errors carry through a substituted expression
    working value by value (arithmetic, functions of _ELEMENTWISE, indexing
    and filters), in order, and whether anything is indexed; None for any
    other expression. Datasets only in an index (a filter) are left out."""
    try:
        tree = ast.parse(expr, mode='eval')
    except SyntaxError:
        return None
    found, inside, indexed = [], [], []

    def ok(node, index):
        if isinstance(node, ast.Expression):
            return ok(node.body, index)
        if isinstance(node, ast.Constant):
            return True
        if isinstance(node, ast.Name):
            return True
        if isinstance(node, ast.BinOp):
            return ok(node.left, index) and ok(node.right, index)
        if isinstance(node, ast.UnaryOp):
            return ok(node.operand, index)
        if isinstance(node, ast.Subscript):
            indexed.append(True)
            return ok(node.value, index) and ok(node.slice, True)
        if isinstance(node, ast.Call):
            f = node.func
            fname = (f.id if isinstance(f, ast.Name) else
                     f.attr if isinstance(f, ast.Attribute) else None)
            if fname == '_DS_' and isinstance(f, ast.Name):
                if (len(node.args) == 2 and isinstance(node.args[0], ast.Constant)
                        and not node.keywords):
                    key = _feusz.key(('/' if inside else '') + node.args[0].value)
                    if not index and key not in found:
                        found.append(key)
                    return True
                return False
            if (isinstance(f, ast.Call) and isinstance(f.func, ast.Name) and
                    f.func.id == '_DS_'):
                # (a function of the document: what it is called with, what it
                # names itself and what the parameters it has are made of)
                try:
                    fn = _dataset(f.args[0].value, 'data')
                except Exception:
                    return False
                if not isinstance(fn, _Function) or fn.name in inside or len(fn.exprs) > 1:
                    return False
                if not all(ok(a, index) for a in node.args + [k.value for k in node.keywords]):
                    return False
                given = set(fn.over[:len(node.args)]) | {k.arg for k in node.keywords}
                inside.append(fn.name)
                try:
                    for p, text in fn.params.items():
                        # (one that has no errors to carry, as mean(y), is a number)
                        if p not in given:
                            before = list(found)
                            if not ok(ast.parse(_substitute(
                                    frozenset(_feusz.context()[0]), text, 'data'), mode='eval'),
                                      index):
                                found[:] = before
                    return ok(ast.parse(fn.substituted()[0], mode='eval'), index)
                except SyntaxError:
                    return False
                finally:
                    inside.pop()
            if fname in _ELEMENTWISE and not node.keywords:
                return all(ok(a, index) for a in node.args)
            return index and all(ok(a, index) for a in node.args)
        if index and isinstance(node, (ast.Compare, ast.BoolOp, ast.Slice, ast.Tuple)):
            return all(ok(c, index) for c in ast.iter_child_nodes(node)
                       if isinstance(c, ast.expr))
        return False

    return (found, bool(indexed)) if ok(tree, False) else None

class _PointErrors:
    """The errors of an expression that indexes: which point of a dataset
    each of its values comes from matters then, as in y[1:] - y[:-1]. It is
    worked out part by part, for what _error_carriers() lets through.
    `moves` has {name: (data, up, down)}, what moves and by how much.

    A part is its value and its terms: [name, the points of it that the
    values come from, what these change as they move up, and down]."""

    def __init__(self, ctx, trusted, moves):
        self.ctx, self.trusted, self.moves = ctx, trusted, moves
        self.allowed = _allowed_names(ctx) | {'_DS_'}
        self.filtered = False # whether an index is itself computed

    def plain(self, node, env, top):
        """The value of a part, without errors"""
        code = _compile(ast.unparse(node), self.trusted, self.allowed | set(env),
                        substituted=True)
        values = dict(self.ctx)
        values['_DS_'] = (lambda n, p: _dataset('/' + n.lstrip('/'), p)) if top else _dataset
        values.update((n, v[0]) for n, v in env.items())
        return _result(eval(code, values), self.trusted)

    def combined(self, f, parts):
        import numpy as N
        values = [p[0] for p in parts]
        out = f(*values)
        shape = N.shape(out)
        terms = []
        for i, (value, changes) in enumerate(parts):
            for name, points, up, down in changes:
                moved = [f(*values[:i], value + step, *values[i+1:]) - out for step in (up, down)]
                points = N.broadcast_to(points, shape)
                for t in terms:
                    if t[0] == name and N.array_equal(t[1], points):
                        t[2], t[3] = t[2] + moved[0], t[3] + moved[1]
                        break
                else:
                    terms.append([name, points] + moved)
        return out, terms

    def part(self, node, env, top):
        import numpy as N
        if isinstance(node, ast.Expression):
            return self.part(node.body, env, top)
        if isinstance(node, ast.Name) and node.id in env:
            return env[node.id]
        if not any(isinstance(n, ast.Name) and (n.id == '_DS_' or n.id in env)
                   for n in ast.walk(node)):
            return self.plain(node, env, top), []
        if isinstance(node, (ast.BinOp, ast.UnaryOp)):
            of = [node.left, node.right] if isinstance(node, ast.BinOp) else [node.operand]
            parts = [self.part(n, env, top) for n in of]
            names = ('a', 'b')[:len(of)]
            args = [ast.Name(id=n, ctx=ast.Load()) for n in names]
            op = (ast.BinOp(args[0], node.op, args[1]) if len(of) == 2 else
                  ast.UnaryOp(node.op, args[0]))
            return self.combined(lambda *v: self.plain(
                op, {n: (x, []) for n, x in zip(names, v)}, top), parts)
        if isinstance(node, ast.Subscript):
            value, terms = self.part(node.value, env, top)
            used = {n.id for n in ast.walk(node.slice) if isinstance(n, ast.Name)}
            self.filtered = self.filtered or bool(used)
            name = 'v'
            while name in used:
                name += 'v'
            index = ast.Subscript(ast.Name(id=name, ctx=ast.Load()), node.slice, ast.Load())
            pick = lambda v: self.plain(index, {**env, name: (v, [])}, top)
            shape = N.shape(value)
            return pick(value), [[t[0]] + [pick(N.broadcast_to(v, shape)) for v in t[1:]]
                                 for t in terms]
        if isinstance(node, ast.Call):
            f = node.func
            if isinstance(f, ast.Name) and f.id == '_DS_':
                value = self.plain(node, env, top)
                key = _feusz.key(('/' if top else '') + node.args[0].value)
                if node.args[1].value != 'data' or key not in self.moves:
                    return value, []
                data, up, down = self.moves[key]
                return value, [[key, N.arange(N.size(data)).reshape(N.shape(data)), up, down]]
            if isinstance(f, ast.Call): # (a function of the document)
                fn = self.plain(f, env, top)
                given = fn.bound([self.part(a, env, top) for a in node.args],
                                 {k.arg: self.part(k.value, env, top) for k in node.keywords})
                for p, text in fn.params.items():
                    if p in given:
                        continue
                    text = _substitute(frozenset(_feusz.context()[0]), text, 'data')
                    if _error_carriers(text) is None:
                        given[p] = (fn.param(p), [])
                    else:
                        given[p] = self.part(ast.parse(text, mode='eval'), {}, True)
                return self.part(ast.parse(fn.substituted()[0], mode='eval'), given, True)
            return self.combined(self.plain(f, {}, top),
                                 [self.part(a, env, top) for a in node.args])
        raise RuntimeError('errors are not carried through this')

    def changes(self, tree, shape):
        """{name: [(up, down)]}: what the values change by as the points of
        `name` move, those independent of each other apart; None for one
        that can as well be moved as a whole."""
        import numpy as N
        terms = self.part(tree, {}, False)[1]
        out = {}
        for name in self.moves:
            own = [[N.broadcast_to(v, shape) if N.ndim(v) == 0 else N.reshape(v, shape)
                    for v in t[1:]] for t in terms if t[0] == name]
            if len(own) == 1 and not self.filtered:
                out[name] = None
                continue
            out[name] = []
            for i, (points, _, _) in enumerate(own):
                # (the same point more than once: its changes add up)
                first = N.ones(shape, bool)
                for t in own[:i]:
                    first &= t[0] != points
                same = [first & (t[0] == points) for t in own[i:]]
                out[name].append([sum(N.where(s, t[k], 0.) for s, t in zip(same, own[i:]))
                                  for k in (1, 2)])
        return out

def _carried_errors(ctx, names, trusted, expr, values, shares=None):
    """(Feusz, Veusz #593) The rows (data, serr) or (data, perr, nerr) of
    an expression's `values` with the errors of the datasets in it carried
    through, each moved by its errors in turn (in quadrature); None when
    there are none to carry. Variables whose errors come from the same one,
    or from one fit, are not independent: what each of those they come from
    moves is added up first, and then with their correlations. `shares`, a
    dict, gets these (_feusz.part_shares())."""
    import numpy as N
    text = _substitute(frozenset(names), expr, 'data')
    carriers = _error_carriers(text)
    if not carriers or not carriers[0]:
        return None
    carriers, indexed = carriers
    moves = []
    symmetric = True
    for name in carriers:
        parts = {}
        name = '/' + name
        if _feusz.part_kind(name) == 'variable':
            found = _feusz.part_shares(name)
            if found is not None and found[0] > 0:
                data = N.asarray(_dataset(name, 'data'), N.float64)
                moves.append((name, data, found[0], -found[0], found))
            continue
        for part in ('serr', 'perr', 'nerr'):
            try:
                parts[part] = N.nan_to_num(N.asarray(_dataset(name, part), N.float64))
            except Exception:
                pass
        if not parts:
            continue
        data = N.asarray(_dataset(name, 'data'), N.float64)
        serr = parts.get('serr', 0.)
        up = N.sqrt(serr**2 + parts.get('perr', 0.)**2)
        down = -N.sqrt(serr**2 + parts.get('nerr', 0.)**2)
        if 'perr' in parts or 'nerr' in parts:
            symmetric = False
        moves.append((name, data, up, down, None))
    if not moves:
        return None
    points = {}
    if indexed:
        points = _PointErrors(ctx, trusted, {m[0][1:]: m[1:4] for m in moves}).changes(
            ast.parse(text, mode='eval'), values.shape)
    pos = N.zeros(values.shape)
    neg = N.zeros(values.shape)
    sym = N.zeros(values.shape)
    roots = {}
    for name, data, up, down, found in moves:
        apart = points.get(name[1:])
        if apart is not None and found is None:
            for a, b in apart:
                pos += N.maximum(N.maximum(a, b), 0.)**2
                neg += N.minimum(N.minimum(a, b), 0.)**2
                sym += ((a - b) / 2.)**2
            continue
        # (a variable has one point at most)
        changed = [] if apart is None else apart[0] if apart else [N.zeros(values.shape)] * 2
        for step in () if apart is not None else (up, down):
            def ds(n, p, name=name[1:], moved=data + step):
                if p == 'data' and _feusz.key(n) == name:
                    return moved.copy()
                v = _dataset(n, p)
                if isinstance(v, _Function):
                    v.ds = ds
                return v
            out = N.asarray(_evaluate(ctx, names, trusted, expr, 'data', None, ds), N.float64)
            if out.size == values.size: # (one value, as a number or a list)
                out = out.reshape(values.shape)
            if out.shape != values.shape:
                return None
            changed.append(out - values)
        if found is not None:
            for root, share in found[1].items():
                roots[root] = roots.get(root, 0.) + (
                    (changed[0] - changed[1]) / 2. * (share / found[0]))
            continue
        hi = N.maximum(N.maximum(changed[0], changed[1]), 0.)
        lo = N.minimum(N.minimum(changed[0], changed[1]), 0.)
        pos += hi**2
        neg += lo**2
        sym += ((changed[0] - changed[1]) / 2.)**2
    if roots:
        both = sum(d**2 for d in roots.values())
        order = sorted(roots)
        for i, a in enumerate(order):
            for b in order[i+1:]:
                r = _feusz.error_correlation(a, b)
                if r:
                    both = both + 2. * r * roots[a] * roots[b]
        both = N.maximum(both, 0.) # (rounding)
        pos, neg, sym = pos + both, neg + both, sym + both
        if shares is not None:
            shares.update(roots)
            shares[''] = N.sqrt(N.maximum(sym - both, 0.))
    if symmetric:
        return N.array([values, N.sqrt(sym)])
    return N.array([values, N.sqrt(pos), -N.sqrt(neg)])

def evaluate1d(expr, part, names, imports, definitions, trusted, parametric):
    """Veusz DatasetExpression._evaluatePart(), or with part "dataset"
    Veusz evalDatasetExpression() (a tuple gives error bars). Returns
    (log, scalar, values as float64 bytes, error or None, rows)."""
    import numpy as N
    ctx, log = _context(bool(trusted), tuple(map(tuple, imports)),
                        tuple(map(tuple, definitions)))
    log = list(log)
    try:
        if part == 'dataset':
            out = _numeric_rows(_evaluate(ctx, names, trusted, expr, 'data', None))
            if out.shape[0] == 1:
                # (Feusz, Veusz #593) the datasets' errors carried through
                try:
                    carried = _carried_errors(ctx, names, trusted, expr, out[0])
                except Exception:
                    carried = None
                if carried is not None:
                    out = carried
            return (log, False, N.ascontiguousarray(out).tobytes(), None, out.shape[0])
        out = N.array(_evaluate(ctx, names, trusted, expr, part, parametric), N.float64)
        if out.ndim > 1:
            raise RuntimeError('Number of dimensions is not 1')
        return (log, out.ndim == 0, N.ascontiguousarray(out.ravel()).tobytes(), None, 1)
    except UnsafeExpression as e:
        return (log, False, b'', 'unsafe expression: %s' % e, 1)
    except Exception as e:
        return (log, False, b'', str(e), 1)

def evaluate_scalar(expr, error, names, imports, definitions, trusted):
    """(Feusz, plan 7.6) A variable: (log, value, error, problem or None,
    shares of the error).
    The error is that of an expression, or if it is empty those of what
    `expr` uses carried through it; nan if there is none."""
    import numpy as N
    nan = float('nan')
    ctx, log = _context(bool(trusted), tuple(map(tuple, imports)),
                        tuple(map(tuple, definitions)))
    log = list(log)

    def one(e):
        out = _evaluate(ctx, names, trusted, e, 'data')
        if isinstance(out, _Function):
            raise RuntimeError("'%s' is a function: give it a value, as in %s(1)" % (e, e))
        out = N.asarray(out, dtype=N.float64)
        if out.size != 1:
            raise RuntimeError("'%s' gives %i values, not one" % (e, out.size))
        return out

    try:
        value = one(expr)
        if error.strip():
            return (log, float(value.item()), abs(float(one(error).item())), None, {})
        shares = {}
        try:
            carried = _carried_errors(ctx, names, trusted, expr, value, shares)
        except Exception:
            carried = None
        spread = nan
        if carried is not None:
            spread = float(N.mean(N.abs(carried[1:])))
        if carried is None or not N.isfinite(spread):
            shares = {}
        return (log, float(value.item()), spread, None,
                {k: float(N.asarray(v).item()) for k, v in shares.items()})
    except UnsafeExpression as e:
        return (log, nan, nan, 'unsafe expression: %s' % e, {})
    except (TypeError, ValueError) as e:
        if 'could not convert string' in str(e) or 'must be a string or a' in str(e):
            return (log, nan, nan, "'%s' does not give a number" % expr, {})
        return (log, nan, nan, str(e), {})
    except Exception as e:
        return (log, nan, nan, str(e), {})

def evaluate_function(expr, variable, values, imports, definitions, trusted,
                      constants=()):
    """Veusz FunctionPlotter: expr evaluated in the document's context and
    the (name, float) constants (Veusz Fit.initEnviron()) with variable set
    to the values (float64 bytes), broadcast to their shape.
    Returns (log, values as float64 bytes, error or None)."""
    import numpy as N
    ctx, log = _context(bool(trusted), tuple(map(tuple, imports)),
                        tuple(map(tuple, definitions)))
    log = list(log)
    try:
        if not _identifier_re.match(variable):
            raise RuntimeError('invalid variable')
        points = N.frombuffer(values, dtype=N.float64).copy()
        constants = [(str(n), float(v)) for n, v in constants]
        own = {variable} | {n for n, v in constants}
        _check_length(expr, trusted)
        code = _compile(_with_parts(expr, own), trusted, _allowed_names(ctx) | own | {'_DS_'},
                        substituted=True)
        env = dict(ctx)
        env['_DS_'] = _dataset
        env.update(constants)
        env[variable] = points
        out = eval(code, env)
        if isinstance(out, _Function) and len(out.exprs) > 1:
            raise RuntimeError('it gives the coordinates of points, not one value')
        out = _called(out, [(variable, points)], constants)
        out = N.asarray(_filled(out, points.shape, trusted), dtype=N.float64)
        if out.ndim != 1:
            raise RuntimeError('Number of dimensions is not 1')
        return (log, N.ascontiguousarray(out).tobytes(), None)
    except UnsafeExpression as e:
        return (log, b'', 'unsafe expression: %s' % e)
    except Exception as e:
        return (log, b'', str(e))

def minuit_fit(chi2, names, start, fixed=(), limits=()):
    """Veusz widgets/fit.py minuitFit(): minimise chi2 (a function of the
    list of parameter values) over the named parameters from start with
    iminuit, if installed: migrad, then hesse and minos.
    Returns None without iminuit, else (values, errors, covariance as a
    flat list or None, minimum chi2, valid, log lines)."""
    try:
        import iminuit
    except ImportError:
        return None
    log = []
    iters = [0, True]

    def fcn(*params):
        c = float(chi2([float(p) for p in params]))
        if iters[1]:
            iters[0] += 1
            log.append(("%5i " + "%8g " * (len(params) + 1)) %
                       tuple([iters[0], c] + list(params)))
        return c

    log.append('Fitting via Minuit:')
    m = iminuit.Minuit(fcn, *[float(v) for v in start], name=[str(n) for n in names])
    m.errordef = 1.0
    # (Feusz) fixed parameters and limits (None for no bound)
    for n, f in zip(names, fixed):
        m.fixed[str(n)] = bool(f)
    for n, lim in zip(names, limits):
        lo, hi = lim
        if lo is not None or hi is not None:
            m.limits[str(n)] = (-float('inf') if lo is None else float(lo),
                                float('inf') if hi is None else float(hi))
    m.migrad()
    have_symerr = have_err = False
    try:
        iters[1] = False
        m.hesse()
        have_symerr = True
        m.minos()
        have_err = True
    except Exception as e:
        log.append(str(e))
        if str(e).startswith('Discovered a new minimum'):
            raise
    if have_err:
        log.append('Fit results:\n' + '\n'.join(
            '    %s = %g ± %g (+%g / %g)' % (
                n, m.values[n], m.errors[n], m.merrors[n].upper, m.merrors[n].lower)
            if n in m.merrors else '    %s = %g (fixed)' % (n, m.values[n])
            for n in names))
    elif have_symerr:
        log.append('Fit results:\n' + '\n'.join(
            '    %s = %g ± %g' % (n, m.values[n], m.errors[n]) for n in names))
    cov = None
    if have_symerr and m.covariance is not None:
        cov = [float(m.covariance[i, j]) for i in range(len(names)) for j in range(len(names))]
    return ([float(v) for v in m.values], [float(e) for e in m.errors], cov,
            float(m.fval), bool(m.valid), log)

def evaluate_grid(expr, variables, rows, cols, imports, definitions, trusted):
    """Veusz Function3D: expr evaluated in the document's context with the
    (name, float64 bytes) variables as arrays of shape (rows, cols).
    Returns (log, values broadcast to that shape as float64 bytes in row
    order, error or None)."""
    import numpy as N
    ctx, log = _context(bool(trusted), tuple(map(tuple, imports)),
                        tuple(map(tuple, definitions)))
    log = list(log)
    try:
        shape = (int(rows), int(cols))
        if not trusted and shape[0] * shape[1] > _MAX_ELEMENTS:
            raise _too_large('the grid')
        names = set()
        env = dict(ctx)
        env['_DS_'] = _dataset
        for name, values in variables:
            if not _identifier_re.match(name):
                raise RuntimeError('invalid variable')
            names.add(name)
            env[name] = N.frombuffer(values, dtype=N.float64).copy().reshape(shape)
        _check_length(expr, trusted)
        code = _compile(_with_parts(expr, names), trusted, _allowed_names(ctx) | names | {'_DS_'},
                        substituted=True)
        out = _called(eval(code, env), [(n, env[n]) for n in names])
        out = N.asarray(_filled(out, shape, trusted), dtype=N.float64)
        if out.shape != shape:
            raise RuntimeError('Result has the wrong shape')
        return (log, N.ascontiguousarray(out).tobytes(), None)
    except UnsafeExpression as e:
        return (log, b'', 'unsafe expression: %s' % e)
    except Exception as e:
        return (log, b'', str(e))

def evaluate_points(expr, variables, outputs, imports, definitions, trusted):
    """(Feusz, plan 7.6) `outputs` coordinates at each point of the (name,
    float64 bytes) variables. Returns (log, [float64 bytes], error or
    None)."""
    import numpy as N
    ctx, log = _context(bool(trusted), tuple(map(tuple, imports)),
                        tuple(map(tuple, definitions)))
    log = list(log)
    try:
        points = [(str(n), N.frombuffer(v, dtype=N.float64).copy()) for n, v in variables]
        shape = points[0][1].shape
        if not trusted and shape[0] * outputs > _MAX_ELEMENTS:
            raise _too_large('the points')
        names = {n for n, v in points}
        env = dict(ctx)
        env['_DS_'] = _dataset
        env.update(points)
        _check_length(expr, trusted)
        code = _compile(_with_parts(expr, names), trusted, _allowed_names(ctx) | names | {'_DS_'},
                        substituted=True)
        out = _called(eval(code, env), points)
        if outputs == 1:
            out = [out]
        elif not isinstance(out, (tuple, list)) or len(out) != outputs:
            raise RuntimeError('it must give %i coordinates' % outputs)
        rows = []
        for v in out:
            v = N.asarray(_filled(v, shape, trusted), dtype=N.float64)
            if v.shape != shape:
                raise RuntimeError('Result has the wrong shape')
            rows.append(N.ascontiguousarray(v).tobytes())
        return (log, rows, None)
    except UnsafeExpression as e:
        return (log, [], 'unsafe expression: %s' % e)
    except Exception as e:
        return (log, [], str(e))

def knows_name(name, imports, definitions, trusted):
    ctx = _context(bool(trusted), tuple(map(tuple, imports)), tuple(map(tuple, definitions)))[0]
    return name in _allowed_names(ctx) or hasattr(builtins, name)

def is_straight_line(expr, variable):
    """(Feusz, plan 7.6) whether `expr` is a + b*variable, by its text"""
    def degree(node):
        """0 or 1, or None for anything else"""
        if isinstance(node, ast.Constant):
            return 0
        if isinstance(node, ast.Name):
            return int(node.id == variable)
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.UAdd, ast.USub)):
            return degree(node.operand)
        if isinstance(node, ast.BinOp):
            a, b = degree(node.left), degree(node.right)
            if a is None or b is None:
                return None
            if isinstance(node.op, (ast.Add, ast.Sub)):
                return max(a, b)
            if isinstance(node.op, ast.Mult):
                return a + b if a + b <= 1 else None
            if isinstance(node.op, ast.Div):
                return a if b == 0 else None
            if isinstance(node.op, ast.Pow) and a == 0 and b == 0:
                return 0
            return None
        # (anything without the variable is a number)
        used = any(isinstance(n, ast.Name) and n.id == variable for n in ast.walk(node))
        return None if used else 0
    try:
        return degree(ast.parse(re.sub(r'`[^`]*`', '1', expr.strip()), mode='eval').body) == 1
    except (SyntaxError, RecursionError, ValueError):
        return False

def expanded_for_veusz(expr, own):
    """(Feusz, plan 7.6) (`expr` without the functions of the document, and
    the variables by the names a .vsz file gives them, error or None)"""
    def expanded(tree, inside, top):
        class Expand(ast.NodeTransformer):
            def visit_Call(self, node):
                f = node.func
                if isinstance(f, ast.Name) and f.id == '_DS_':
                    return part(node, inside, top)
                if (isinstance(f, ast.Call) and isinstance(f.func, ast.Name) and
                        f.func.id == '_DS_'):
                    fn = _dataset(('/' if top else '') + f.args[0].value, 'data')
                    if not isinstance(fn, _Function):
                        raise RuntimeError("'%s' is not a function" % f.args[0].value)
                    args = [self.visit(a) for a in node.args]
                    kwargs = {k.arg: self.visit(k.value) for k in node.keywords}
                    return body(fn, fn.bound(args, kwargs), inside)
                return self.generic_visit(node)
        return Expand().visit(tree)

    def part(node, inside, top):
        name = _feusz.key(('/' if top else '') + node.args[0].value)
        if _feusz.part_kind('/' + name) != 'variable' or node.args[1].value != 'data':
            raise RuntimeError("Veusz cannot use '%s' here" % name)
        # (marked: a function's variable may have the same name)
        return ast.Name(id='_FEUSZ_P_' + name.replace('/', '_'), ctx=ast.Load())

    def body(fn, values, inside):
        if fn.name in inside or len(inside) >= 50:
            raise RuntimeError("Function '%s' depends on itself" % fn.name)
        inside = inside + [fn.name]
        for p, text in fn.params.items():
            if p not in values:
                names = frozenset(_feusz.context()[0])
                values[p] = expanded(ast.parse(_substitute(names, text, 'data'), mode='eval').body,
                                     inside, True)

        class Fill(ast.NodeTransformer):
            def visit_Name(self, node):
                return copy.deepcopy(values[node.id]) if node.id in values else node
        out = []
        for e in fn.substituted():
            tree = ast.parse(e, mode='eval').body
            if any(isinstance(n, _BOUND_NODES) for n in ast.walk(tree)):
                raise RuntimeError("'%s' has variables within it" % fn.name)
            # (what it names first: the values have been done)
            out.append(Fill().visit(expanded(tree, inside, True)))
            if len(ast.unparse(out[-1])) > _MAX_LENGTH:
                raise RuntimeError('it is too long')
        return out[0] if len(out) == 1 else ast.Tuple(elts=out, ctx=ast.Load())

    try:
        tree = ast.parse(_with_parts(expr.strip(), frozenset(own)), mode='eval').body
        if (isinstance(tree, ast.Call) and isinstance(tree.func, ast.Name) and
                tree.func.id == '_DS_'):
            fn = _dataset(tree.args[0].value, 'data')
            if isinstance(fn, _Function): # (alone: called with the plot's variables)
                over = sorted(own)[:len(fn.over)] if not set(fn.over) <= set(own) else fn.over
                args = [ast.Name(id=n, ctx=ast.Load()) for n in over]
                tree = ast.Call(func=tree, args=args, keywords=[])
        out = expanded(tree, [], False)
        return (ast.unparse(ast.fix_missing_locations(out)).replace('_FEUSZ_P_', ''), None)
    except Exception as e:
        return ('', str(e))

def _latex_escape(text):
    """Veusz utils.latexEscape()"""
    text = text.replace('\\', '\ue000')
    text = re.sub(r'([_\^\[\]\{\}])', r'\\\1', text)
    return text.replace('\ue000', '{\\backslash}')

# (Feusz, plan 7.6) An expression as the text of a formula, in Veusz'
# markup: powers, fractions, roots, products without signs. How tightly
# the pieces bind:
_SUM, _PRODUCT, _SIGN, _POWER, _ATOM = range(5)

_GREEK = frozenset('''alpha beta gamma delta epsilon zeta eta theta iota kappa
    mu nu xi pi rho sigma tau upsilon phi chi psi omega Gamma Delta Theta Lambda
    Xi Pi Sigma Upsilon Phi Psi Omega'''.split())
_FUNCTION_NAMES = {'arcsin': 'sin^{\u22121}', 'arccos': 'cos^{\u22121}', 'arctan': 'tan^{\u22121}',
                   'log': 'ln', 'log10': 'log_{10}', 'log2': 'log_{2}'}
_MINUS = '\u2212'

class _Plain(Exception):
    """It has something no formula is known for"""

def _name_markup(name):
    """a, x_{0}, \\alpha, T_{max}"""
    head, _, rest = name.partition('_')
    head = '{\\%s}' % head if head in _GREEK else head
    return head + ('_{%s}' % ', '.join(rest.split('_')) if rest else '')

class _Formula:
    """An expression with _DS_() in it (_Function.substituted()) as
    pieces (text, how it binds). `values`: the texts of its parameters,
    None to name them"""

    def __init__(self, values):
        self.values = values

    def number(self, text):
        """A number written out, or the text of a value"""
        m = re.fullmatch(r'([+\-\u2212]?)([0-9.]+)[eE]([+-]?[0-9]+)', text)
        if m:
            mantissa = '' if m.group(2).rstrip('0').rstrip('.') == '1' else m.group(2) + '\u00d7'
            text = '%s%s10^{%s}' % (m.group(1), mantissa, str(int(m.group(3))))
        text = text.replace('-', _MINUS)
        if text.startswith(_MINUS):
            return text, _SIGN
        return text, _PRODUCT if '\u00d7' in text else _ATOM

    def name(self, name):
        if self.values is not None and name in self.values:
            return self.number(self.values[name])
        return _name_markup(name), _ATOM

    def inside(self, node, least):
        """The piece of `node`, in brackets if it binds less than `least`"""
        text, binds = self.piece(node)
        return text if binds >= least else '(%s)' % text

    def product(self, a, b):
        """a and b (texts) beside each other, with a sign if they would
        be read as one"""
        # (bare: without markup, as far as it matters for what meets)
        left = re.sub(r'[_^]\{[^{}]*\}$', '', a)
        word = re.search(r'([A-Za-z]+|\{\\[A-Za-z]+\})$', left)
        if re.match(r'[0-9.\u2212]', b):
            return a + '\u00d7' + b
        begins = re.match(r'([A-Za-z]+)', b)
        if word and begins and max(len(word.group(1)) if word.group(1)[0] != '{' else 1,
                                   len(begins.group(1))) > 1:
            return a + '\u00b7' + b
        if left != a and word and begins: # (x^{2}y is fine, x_{0}y too)
            return a + b
        return a + b

    def called(self, node):
        f = node.func
        if (isinstance(f, ast.Call) and isinstance(f.func, ast.Name) and f.func.id == '_DS_'):
            name = f.args[0].value.rsplit('/', 1)[-1]
            args = [self.piece(a)[0] for a in node.args]
            args += ['%s = %s' % (_name_markup(k.arg), self.piece(k.value)[0])
                     for k in node.keywords]
            return '%s(%s)' % (_name_markup(name), ', '.join(args)), _ATOM
        if isinstance(f, ast.Attribute): # (numpy.exp)
            name = f.attr
        elif isinstance(f, ast.Name):
            name = f.id
        else:
            raise _Plain()
        if name == '_DS_':
            return self.reference(node)
        if node.keywords:
            raise _Plain()
        args = node.args
        if len(args) == 1:
            if name == 'exp':
                return 'e^{%s}' % self.piece(args[0])[0], _POWER
            if name == 'exp2':
                return '2^{%s}' % self.piece(args[0])[0], _POWER
            if name == 'sqrt':
                return '\u221a\\overline{%s}' % self.piece(args[0])[0], _POWER
            if name in ('abs', 'absolute', 'fabs'):
                return '|%s|' % self.piece(args[0])[0], _ATOM
            if name == 'square':
                return self.power(args[0], '2')
            if name in ('float', 'asarray', 'array'):
                return self.piece(args[0])
        if len(args) == 2 and name == 'power':
            return self.power(args[0], self.piece(args[1])[0])
        shown = _FUNCTION_NAMES.get(name) or _name_markup(name)
        return '%s(%s)' % (shown, ', '.join(self.piece(a)[0] for a in args)), _ATOM

    def reference(self, node):
        name, part = node.args[0].value, node.args[1].value
        if part != 'data':
            raise _Plain()
        if self.values is not None and _feusz.part_kind('/' + name) == 'variable':
            return self.number(_feusz.part_text('/' + name, 'value'))
        return _name_markup(name.rsplit('/', 1)[-1]), _ATOM

    def power(self, base, exponent):
        # sin(x)**2 is sin^{2}(x)
        if isinstance(base, ast.Call) and isinstance(base.func, ast.Name) and base.func.id in (
                'sin', 'cos', 'tan', 'sinh', 'cosh', 'tanh') and len(base.args) == 1:
            return '%s^{%s}(%s)' % (base.func.id, exponent, self.piece(base.args[0])[0]), _ATOM
        text, binds = self.piece(base)
        # (x_{0}^{2} is drawn well; a second power needs brackets)
        if binds < _ATOM:
            text = '(%s)' % text
        return '%s^{%s}' % (text, exponent), _POWER

    def negated(self, text, binds):
        if text.startswith(_MINUS):
            return text[1:], max(binds, _PRODUCT)
        return _MINUS + (text if binds >= _PRODUCT else '(%s)' % text), _SIGN

    def piece(self, node):
        if isinstance(node, ast.Constant):
            v = node.value
            if isinstance(v, bool) or not isinstance(v, (int, float)):
                raise _Plain()
            text = repr(v)[:-2] if repr(v).endswith('.0') else repr(v)
            if isinstance(v, float) and 1e5 <= v < 1e300:
                mantissa, exponent = ('%.15e' % v).split('e')
                mantissa = mantissa.rstrip('0').rstrip('.')
                if len(mantissa) <= 4:
                    text = mantissa + 'e' + exponent
            return self.number(text)
        if isinstance(node, ast.Name):
            return self.name(node.id)
        if isinstance(node, ast.Attribute): # (numpy.pi)
            return _name_markup(node.attr), _ATOM
        if isinstance(node, ast.Call):
            return self.called(node)
        if isinstance(node, ast.UnaryOp):
            if isinstance(node.op, ast.UAdd):
                return self.piece(node.operand)
            if isinstance(node.op, ast.USub):
                return self.negated(*self.piece(node.operand))
            raise _Plain()
        if not isinstance(node, ast.BinOp):
            raise _Plain()
        op = node.op
        if isinstance(op, (ast.Add, ast.Sub)):
            a, _ = self.piece(node.left)
            b, binds = self.piece(node.right)
            minus = isinstance(op, ast.Sub)
            if binds == _SUM and minus:
                b = '(%s)' % b
            elif b.startswith(_MINUS):
                b, minus = b[1:], not minus
            return '%s %s %s' % (a, _MINUS if minus else '+', b), _SUM
        if isinstance(op, ast.Mult):
            a, abinds = self.piece(node.left)
            b, bbinds = self.piece(node.right)
            # (a coefficient of 1 is left out)
            if a in ('1', _MINUS + '1') and bbinds >= _PRODUCT:
                return (b, bbinds) if a == '1' else self.negated(b, bbinds)
            a = a if abinds >= _PRODUCT else '(%s)' % a
            b = b if bbinds >= _PRODUCT and bbinds != _SIGN else '(%s)' % b
            return self.product(a, b), _SIGN if a.startswith(_MINUS) else _PRODUCT
        if isinstance(op, ast.Div):
            a, b = self.piece(node.left)[0], self.piece(node.right)[0]
            # (a sign before the line)
            if a.startswith(_MINUS) and not isinstance(node.left, ast.BinOp):
                return '%s\\frac{%s}{%s}' % (_MINUS, a[1:], b), _SIGN
            return '\\frac{%s}{%s}' % (a, b), _PRODUCT
        if isinstance(op, ast.Pow):
            r = node.right
            if isinstance(r, ast.Constant) and r.value == 0.5:
                return '\u221a\\overline{%s}' % self.piece(node.left)[0], _POWER
            return self.power(node.left, self.piece(r)[0])
        raise _Plain()

# What a function's value is called, by the variables it runs over
_VALUE_NAMES = {('x',): 'y', ('y',): 'x', ('x', 'y'): 'z', ('y', 'z'): 'x', ('x', 'z'): 'y'}

def _equation(f, how='values', definitions=()):
    """EQ(f): function f as a formula, "y = 2.31x - 0.45"; EQ(f,
    'symbols') with the names of its parameters, "y = ax + b"."""
    if how not in ('values', 'symbols'):
        raise RuntimeError("EQ(f, how): how is 'values' or 'symbols'")
    for name, args, body, value in definitions:
        if value is f and callable(f): # (an old definition)
            f = _Function(name, [body], args, {}, False, '')
    if not isinstance(f, _Function):
        raise RuntimeError('EQ() needs a function')
    values = None
    if how == 'values':
        values = {}
        names = frozenset(_feusz.context()[0])
        for p, text in f.params.items():
            # (a variable alone: to the digits its error allows)
            m = _one_part_re.match(_substitute(names, text.strip(), 'data'))
            if m and _feusz.part_kind('/' + ast.literal_eval(m.group(1))) == 'variable':
                values[p] = _feusz.part_text('/' + ast.literal_eval(m.group(1)), 'value')
            else:
                values[p] = _feusz.number_text(float(f.param(p)))
    if f.format:
        shown = _Formula(values)
        def fill(m):
            if m.group(1) not in f.params:
                return m.group(0)
            return shown.name(m.group(1))[0]
        text = re.sub(r'\{([A-Za-z_][A-Za-z0-9_]*)\}', fill, f.format)
        return re.sub(r'([+\-\u2212]) *\u2212', lambda m: '\u2212 ' if m.group(1) == '+' else '+ ',
                      text)

    def one(source, plain):
        try:
            return _Formula(values).piece(ast.parse(source, mode='eval').body)[0]
        except (_Plain, SyntaxError, RecursionError):
            return _latex_escape(plain.strip())
    texts = [one(s, e) for s, e in zip(f.substituted(), f.exprs)]
    if f.implicit:
        return texts[0] + ' = 0'
    if len(texts) > 1:
        return ', '.join('%s = %s' % (n, t) for n, t in zip('xyz', texts))
    left = _VALUE_NAMES.get(tuple(f.over))
    if left is None or left in f.params:
        left = '%s(%s)' % (_name_markup(f.name.rsplit('/', 1)[-1]),
                           ', '.join(_name_markup(n) for n in f.over))
    return '%s = %s' % (left, texts[0])

def _old_functions(ctx, definitions):
    """The functions among AddCustom()'s definitions: (name, arguments,
    expression, what it is in the context)"""
    out = []
    for name, val in definitions:
        m = _function_re.match(name)
        if m and '*' not in m.group(2) and m.group(1) in ctx:
            out.append((m.group(1), _identifier_split_re.findall(m.group(2)), val,
                        ctx[m.group(1)]))
    return out

def _text_functions(filename, lang):
    """The functions Veusz Evaluate.update() adds for text expressions."""
    import datetime

    def DATE(fmt=None):
        d = datetime.date.today()
        return d.isoformat() if fmt is None else d.strftime(fmt)

    def TIME(fmt=None):
        t = datetime.datetime.now()
        return t.isoformat() if fmt is None else t.strftime(fmt)

    def DATA(name, part='data'):
        if part not in ('data', 'perr', 'serr', 'nerr'):
            raise RuntimeError("Invalid dataset part '%s'" % part)
        if name not in {d[0] for d in _feusz.datasets()}:
            raise RuntimeError("Dataset '%s' does not exist" % name)
        try:
            return _dataset(name, part)
        except ValueError:
            return None  # a part the dataset does not have

    def FILENAME():
        return _latex_escape(filename)

    def BASENAME():
        return _latex_escape(os.path.basename(filename))

    def SETTING(path):
        return _feusz.setting(path)

    def LANG(opts):
        if lang in opts:
            return opts[lang]
        if lang.split('_')[0] in opts:
            return opts[lang.split('_')[0]]
        if 'default' in opts:
            return opts['default']
        return _latex_escape('NOLANG:%s' % lang)

    return {'DATE': DATE, 'TIME': TIME, 'DATA': DATA, 'FILENAME': FILENAME,
            'BASENAME': BASENAME, 'ESCAPE': _latex_escape, 'SETTING': SETTING,
            'LANG': LANG}

_one_part_re = re.compile(r"""^\(*_DS_\(('[^']*'), '(data|serr)'\)\)*$""")

_summary_re = re.compile(r'\bSUMMARY\(\s*(?:`([^`]+)`|([A-Za-z_][\w.]*))\s*\)')

def evaluate_text(expr, imports, definitions, trusted, filename, lang):
    """Veusz _StdRenderer._expandExpr(): the text of an expression in a
    label (an untrusted document's must pass the allow-list)."""
    ctx = dict(_context(bool(trusted), tuple(map(tuple, imports)),
                        tuple(map(tuple, definitions)))[0])
    ctx.update(_text_functions(filename, lang))
    old = _old_functions(ctx, definitions)
    ctx['EQ'] = lambda f, how='values': _equation(f, how, old)
    # (the name of an operation, which has no value)
    ctx['SUMMARY'] = lambda name: _feusz.summary(str(name))
    ctx['_DS_'] = _dataset
    try:
        _check_length(expr, trusted)
        text = _with_parts(_summary_re.sub(
            lambda m: 'SUMMARY(%r)' % (m.group(1) or m.group(2).replace('.', '/')), expr.strip()))
        code = _compile(text, trusted, _allowed_names(ctx) | {'_DS_'}, substituted=True)
    except Exception:
        return '* Evaluation error *'
    try:
        # (a variable alone: as it is to be shown, with its error)
        m = _one_part_re.match(text)
        if m and _feusz.part_kind(ast.literal_eval(m.group(1))) == 'variable':
            return _feusz.part_text(ast.literal_eval(m.group(1)), m.group(2))
        return str(_result(eval(code, ctx), trusted))
    except Exception as e:
        return '* Evaluation error: %s *' % _latex_escape(str(e))

def evaluate_texts(expr, imports, definitions, trusted, names=None):
    """(Feusz, a binding's Values, or what a setting follows) the items of
    an expression giving texts, in the document's context (an untrusted
    document's must pass the allow-list): a text is one item. `names`: of
    the datasets and parts, if it can use datasets. Returns (items, error
    or None)."""
    ctx = dict(_context(bool(trusted), tuple(map(tuple, imports)),
                        tuple(map(tuple, definitions)))[0])
    ctx['_DS_'] = _dataset
    try:
        _check_length(expr, trusted)
        text = (_with_parts(expr.strip()) if names is None else
                _substitute(frozenset(names), expr.strip(), 'data'))
        code = _compile(text, trusted, _allowed_names(ctx) | {'_DS_'}, substituted=True)
        out = _result(eval(code, ctx), trusted)
        if isinstance(out, (str, bytes)) or not hasattr(out, '__iter__'):
            out = [out]
        items = []
        for x in out:
            if hasattr(x, '__iter__') and not isinstance(x, (str, bytes)):
                raise RuntimeError('Number of dimensions is not 1')
            items.append(x.decode() if isinstance(x, bytes) else str(x))
        return (items, None)
    except UnsafeExpression as e:
        return ([], 'unsafe expression: %s' % e)
    except Exception as e:
        return ([], str(e))

def _get_spacing(data):
    """Veusz getSpacing(): (min, max, step, number of steps) of values on a
    regular grid, some of which may be missing."""
    import numpy as N
    try:
        data = N.array(data) + 0
    except ValueError:
        raise RuntimeError('Expression is not an array')
    if len(data.shape) != 1:
        raise RuntimeError('Array is not 1D')
    if len(data) < 2:
        raise RuntimeError('Two values required to convert to 2D')
    uniquesorted = N.unique(data)
    sigfactor = (uniquesorted[-1]-uniquesorted[0])*1e-13
    deltas = N.unique(N.ediff1d(uniquesorted))
    mindelta = None
    for delta in deltas:
        if delta > sigfactor:
            if mindelta is None:
                mindelta = delta
            elif N.fabs(mindelta-delta) > sigfactor:
                ratio = delta/mindelta
                if N.fabs(int(ratio)-ratio) > 1e-3:
                    raise RuntimeError('Variable spacings not yet supported '
                                       'in constructing 2D datasets')
    if mindelta is None or mindelta == 0:
        raise RuntimeError('Could not identify delta')
    return (uniquesorted[0], uniquesorted[-1], mindelta,
            int((uniquesorted[-1]-uniquesorted[0])/mindelta)+1)

def evaluate2d(kind, args, names, imports, definitions, trusted):
    """Veusz Dataset2DXYFunc, Dataset2DExpression and Dataset2DXYZExpression.
    Returns (log, (bytes, rows, cols), xrange, yrange, substituted, error)."""
    import numpy as N
    ctx, log = _context(bool(trusted), tuple(map(tuple, imports)),
                        tuple(map(tuple, definitions)))
    log = list(log)
    names = frozenset(names)
    allowed = _allowed_names(ctx) | {'_DS_'}
    xrange = yrange = None
    substituted = []
    try:
        env = dict(ctx)
        env['_DS_'] = _dataset
        if kind == 'xyfunc':
            xs, ys, expr = args
            if not trusted and _arange_size(dict(start=xs[0], stop=xs[1]+xs[2], step=xs[2])) * (
                    _arange_size(dict(start=ys[0], stop=ys[1]+ys[2], step=ys[2]))) > (
                    _MAX_ELEMENTS):
                raise _too_large('the grid')
            xarange = N.arange(xs[0], xs[1]+xs[2], xs[2])
            yarange = N.arange(ys[0], ys[1]+ys[2], ys[2])
            yi, xi = N.indices((len(yarange), len(xarange)))
            env['x'] = xarange[xi]
            env['y'] = yarange[yi]
            # as in Veusz, dataset names are not substituted here
            _check_length(expr, trusted)
            code = _compile(_with_parts(expr, ('x', 'y')), trusted, allowed | {'x', 'y'},
                            substituted=True)
            try:
                data = _result(eval(code, env), trusted)
            except Exception as e:
                raise RuntimeError('Error evaluating expression: %s\nError: %s' % (expr, e))
            data = _filled(data, env['x'].shape, trusted)
            xrange = (xs[0] - xs[2]*0.5, xs[1] + xs[2]*0.5)
            yrange = (ys[0] - ys[2]*0.5, ys[1] + ys[2]*0.5)
        elif kind == 'expression':
            expr = args[0]
            _check_length(expr, trusted)
            newexpr = _substitute(names, expr, 'data')
            substituted = [a.value for a in _ds_calls(newexpr)]
            data = _result(eval(_compile(newexpr, trusted, allowed, substituted=True), env),
                           trusted)
            data = N.array(data, dtype=N.float64)
            if data.ndim != 2:
                raise RuntimeError('Expression has wrong dimensions')
        elif kind == 'xyz':
            vals = []
            for expr in args:
                _check_length(expr, trusted)
                newexpr = _substitute(names, expr, 'data')
                try:
                    vals.append(_result(eval(_compile(newexpr, trusted, allowed,
                                                      substituted=True), env), trusted))
                except UnsafeExpression:
                    raise
                except Exception as e:
                    raise RuntimeError('Error evaluating expression: %s\nError: %s' % (newexpr, e))
            minx, maxx, stepx, stepsx = _get_spacing(vals[0])
            miny, maxy, stepy, stepsy = _get_spacing(vals[1])
            xrange = (minx-stepx*0.5, maxx+stepx*0.5)
            yrange = (miny-stepy*0.5, maxy+stepy*0.5)
            if not trusted and stepsx * stepsy > _limit_for(*vals):
                raise _too_large('the grid')
            data = N.empty((stepsy, stepsx))
            data[:, :] = N.nan
            xpts = ((1./stepx)*(vals[0]-minx)).astype('int32')
            ypts = ((1./stepy)*(vals[1]-miny)).astype('int32')
            try:
                data.flat[xpts + ypts*stepsx] = vals[2]
            except Exception as e:
                raise RuntimeError('Shape mismatch when constructing dataset\nError: %s' % e)
        else:
            raise RuntimeError('unknown 2D dataset kind %s' % kind)
        data = N.ascontiguousarray(N.array(data, dtype=N.float64))
        if data.ndim != 2:
            raise RuntimeError('Expression has wrong dimensions')
        return (log, (data.tobytes(), data.shape[0], data.shape[1]),
                None if xrange is None else (float(xrange[0]), float(xrange[1])),
                None if yrange is None else (float(yrange[0]), float(yrange[1])),
                substituted, None)
    except UnsafeExpression as e:
        return (log, None, None, None, [], 'unsafe expression: %s' % e)
    except Exception as e:
        return (log, None, None, None, [], str(e))

def _ds_calls(expr):
    """The dataset names of _DS_() calls in a substituted expression, in order."""
    try:
        tree = ast.parse(expr, mode='eval')
    except SyntaxError:
        return []
    calls = [n for n in ast.walk(tree) if isinstance(n, ast.Call) and
             isinstance(n.func, ast.Name) and n.func.id == '_DS_' and n.args and
             isinstance(n.args[0], ast.Constant)]
    calls.sort(key=lambda n: (n.lineno, n.col_offset))
    return [c.args[0] for c in calls]

# --------------------------------------------------------------------------
# Dataset plugins (Veusz plugins/datasetplugin.py, adapted in
# datasetplugin.py)

def _load_module(modname, filename):
    """Run one of Feusz' Python files (Qt resources) as a module."""
    import types
    mod = types.ModuleType(modname)
    mod.__file__ = ':/feusz/python/' + filename
    sys.modules[modname] = mod
    try:
        exec(compile(_feusz.resource(filename), mod.__file__, 'exec'), mod.__dict__)
    except BaseException:
        del sys.modules[modname]
        raise
    return mod

def _plugins():
    mod = sys.modules.get('feusz_datasetplugin')
    if mod is None:
        _load_module('feusz_plugin_field', 'plugin_field.py')
        _load_module('feusz_plugin_formatting', 'plugin_formatting.py')
        mod = _load_module('feusz_datasetplugin', 'datasetplugin.py')
    return mod

def _id(text):
    import re
    return re.match(r'^[A-Za-z_][A-Za-z0-9_]*$', text) is not None

class _PluginDocument:
    """The document as DatasetPluginHelper sees it."""

    def __init__(self, ctx, names, trusted, log):
        self._ctx, self._names, self._trusted, self._log = ctx, names, trusted, log
        self._list = None

    def datasets(self):
        """[(name, dimensions, datatype, isdatetime)] as Veusz has them."""
        if self._list is None:
            self._list = []
            for name, dims, dtype, cls in _feusz.datasets():
                isdate = dtype == 'date'
                self._list.append((name, -1 if cls == 'DatasetND' else dims,
                                   'numeric' if isdate else dtype, isdate))
        return self._list

    def part(self, name, part):
        try:
            v = _dataset(name, part)
        except ValueError:
            return None
        if part.endswith('range') and v is not None:
            v = tuple(v)
        return v

    def evaluate(self, expr, part):
        """Veusz evalDatasetExpression(doc, expr, part=part).data"""
        import numpy as N
        if not expr:
            return None
        for name, dims, dtype, isdate in self.datasets():
            if name == expr and dims == 1 and dtype == 'numeric':
                return self.part(name, 'data')
        if _id(expr):
            return None
        try:
            vals = N.array(_evaluate(self._ctx, self._names, self._trusted, expr, part),
                           dtype=N.float64)
        except UnsafeExpression as e:
            self._log.append("Error evaluating '%s': 'unsafe expression: %s'" % (expr, e))
            return None
        except Exception as e:
            self._log.append("Error evaluating '%s': '%s'" % (expr, e))
            return None
        if vals.ndim == 0:
            return N.array([vals])
        if vals.ndim == 1 or (vals.ndim == 2 and vals.shape[0] in (2, 3)):
            return vals if vals.ndim == 1 else vals[0, :]
        self._log.append("Error evaluating '%s': Expression has wrong dimensions\n" % expr)
        return None

def _array(v):
    import numpy as N
    if v is None:
        return None
    a = N.ascontiguousarray(N.array(v, dtype=N.float64))
    return (a.tobytes(), list(a.shape))

def _plugin_output(dp, ds):
    """(name, kind, values) of a plugin's output dataset."""
    if isinstance(ds, dp.Dataset1D):
        return (ds.name, '1d', tuple(_array(getattr(ds, p)) for p in
                                     ('data', 'serr', 'perr', 'nerr')))
    if isinstance(ds, dp.Dataset2D):
        rng = lambda r: None if r is None else (float(r[0]), float(r[1]))
        return (ds.name, '2d', (_array(ds.data), rng(ds.rangex), rng(ds.rangey),
                                _array(ds.xedge), _array(ds.yedge),
                                _array(ds.xcent), _array(ds.ycent)))
    if isinstance(ds, dp.DatasetND):
        return (ds.name, 'nd', _array(ds.data))
    if isinstance(ds, dp.DatasetDateTime):
        return (ds.name, 'date', _array(ds.data))
    if isinstance(ds, dp.DatasetText):
        return (ds.name, 'text', [str(x) for x in ds.data])
    if isinstance(ds, dp.Constant):
        # (Feusz) a variable of an operation: its value and error
        val, err = ds.val, getattr(ds, 'err', None)
        text = lambda v: '' if v is None else v if isinstance(v, str) else repr(float(v))
        return (ds.name, 'constant', (text(val), text(err)))
    raise RuntimeError('Plugin returned an unknown kind of dataset: %r' % (ds,))

def dataset_plugin_list():
    """The dataset plugins for menus and dialogs (Veusz
    MainWindow.definePlugins() and PluginDialog.addFields()): a list of
    (name, menu, description_short, description_full, author,
    has_parameters, fields, problem), each field (class, name, descr,
    default, options, row, column). The problem is why one cannot be used:
    then only its name is given."""
    return _plugin_list(_plugins().datasetpluginregistry)

def _plugin_list(registry):
    out = []
    for kls in registry:
        try:
            plugin = kls()
            fields = []
            for row, entry in enumerate(plugin.fields):
                row_fields = entry if isinstance(entry, (list, tuple)) else [entry]
                for col, f in enumerate(row_fields):
                    fields.append((type(f).__name__, f.name, f.descr, f.default,
                                   dict(getattr(f, 'options', {})), row, col))
            out.append((kls.name, list(kls.menu), kls.description_short,
                        kls.description_full, kls.author, bool(kls.has_parameters),
                        fields, ''))
        except Exception as e:
            # (one of the user's: the others are there)
            name = getattr(kls, 'name', '') or getattr(kls, '__name__', '?')
            out.append((str(name), [], '', '', '', False, [],
                        ''.join(traceback.format_exception_only(type(e), e)).strip()))
    return out

# Tools plugins (Veusz plugins/toolsplugin.py, adapted in toolsplugin.py)

def _tools():
    mod = sys.modules.get('feusz_toolsplugin')
    if mod is None:
        _plugins()
        mod = _load_module('feusz_toolsplugin', 'toolsplugin.py')
    return mod

def tools_plugin_list():
    """The tools plugins, as dataset_plugin_list() gives them."""
    return _plugin_list(_tools().toolspluginregistry)

def tools_plugin(name, fields, commands):
    """Veusz OperationToolsPlugin.do(): runs the plugin on the document
    through its commands. Returns None, or the problem (the text of a
    ToolsPluginException, or the error)."""
    tp = _tools()
    for kls in tp.toolspluginregistry:
        if kls.name == name:
            plugin = kls()
            break
    else:
        return "Cannot find tools plugin '%s'" % name
    fields = dict(fields)
    for entry in plugin.fields:
        for f in (entry if isinstance(entry, (list, tuple)) else [entry]):
            if f.name not in fields:
                fields[f.name] = f.default
    fields.setdefault('currentwidget', '/')
    try:
        plugin.apply(_Interface(commands), fields)
    except tp.ToolsPluginException as e:
        return str(e)
    except Exception as e:
        return ''.join(traceback.format_exception_only(type(e), e)).strip()
    return None

def has_dataset_plugin(name):
    return any(k.name == name for k in _plugins().datasetpluginregistry)

def _limited(helper):
    """helper.getDatasets() for the plugins of untrusted documents that join
    datasets: a few of them, each joining the one before with itself, would
    otherwise fill the memory. (The others' results are not larger than what
    they are given.)"""
    def get(names, dimensions=1):
        found = {n: helper.getDataset(n, dimensions=dimensions) for n in dict.fromkeys(names)}
        sizes = [len(found[n].data) for n in names]
        largest = max(sizes, default=0)
        limit = max(_MAX_ELEMENTS, largest)
        # (Interleave fills them up to the same length first)
        if sum(sizes) > limit or largest * len(sizes) > 4 * limit:
            raise RuntimeError('The joined dataset would be too large for a document that is '
                               'not trusted')
        return [found[n] for n in names]
    return get

def dataset_plugin(name, fields, compute, names, imports, definitions, trusted):
    """Veusz DatasetPluginManager: the plugin's fields (missing ones set to
    their defaults) and its output datasets, computed if `compute`.
    Returns (log, fields, [(name, kind, values)], error or None)."""
    log = []
    try:
        dp = _plugins()
        for kls in dp.datasetpluginregistry:
            if kls.name == name:
                plugin = kls()
                break
        else:
            raise RuntimeError("Cannot find dataset plugin '%s'" % name)
        fields = dict(fields)
        for entry in plugin.fields:
            for f in (entry if isinstance(entry, (list, tuple)) else [entry]):
                if f.name not in fields:
                    fields[f.name] = f.default
        outputs = plugin.getDatasets(fields)
        if not compute:
            return (log, fields, [(ds.name, _plugin_output(dp, ds)[1], None)
                                  for ds in outputs], None)
    except Exception as e:
        return (log, None, None, str(e))

    ctx, ctxlog = _context(bool(trusted), tuple(map(tuple, imports)),
                           tuple(map(tuple, definitions)))
    log.extend(ctxlog)
    helper = dp.DatasetPluginHelper(_PluginDocument(ctx, frozenset(names), trusted, log))
    if not trusted and name in ('Concatenate', 'Interleave'):
        helper.getDatasets = _limited(helper)
    try:
        plugin.updateDatasets(fields, helper)
    except Exception as e:
        # Veusz logs DatasetPluginException and empties the outputs
        log.append(str(e))
        for ds in outputs:
            ds._null()
    try:
        return (log, fields, [_plugin_output(dp, ds) for ds in outputs], None)
    except Exception as e:
        return (log, None, None, str(e))

def diagnostics():
    lines = ['Python %s' % sys.version, 'executable: %s' % sys.executable,
             'prefix: %s' % sys.prefix, 'path:']
    lines += ['  %s' % p for p in sys.path]
    try:
        import numpy
        lines.append('numpy %s (%s)' % (numpy.__version__, os.path.dirname(numpy.__file__)))
    except Exception as e:
        lines.append('numpy cannot be imported: %s' % e)
    return '\n'.join(lines)

# ---------------------------------------------------------------------------
# The console: Veusz document/commandinterpreter.py CommandInterpreter and
# windows/consolewindow.py

import codeop, string

def console_new(commands):
    """The console's variables (Veusz CommandInterpreter.__init__())."""
    env = {'__name__': '__console__'}
    try:
        exec('from numpy import *', env)
    except ImportError:
        pass
    _add_commands(env, commands)
    return env

def console_complete(text):
    """False if text is an incomplete statement (Veusz slotEnter()), or
    ends in a line of a block, which may go on."""
    text = text.rstrip(' \t')
    lines = text.split('\n')
    try:
        if len(lines) == 1:
            return codeop.compile_command(text) is not None
        if codeop.compile_command(text, symbol='exec') is None:
            return False
        return not lines[-1][:1].isspace()
    except Exception:
        # (errors are reported when the text is run)
        return True

def _pythonise(text):
    """Veusz utils.pythonise(): 'A b c d' as 'A(b,c,d)'."""
    out = ''
    insingle = indouble = lastbslash = False
    firstnonws = False
    firstpart = True
    for c in text:
        if c in string.whitespace and not firstnonws:
            out += c
            continue
        firstnonws = True
        if not lastbslash:
            if c == "'":
                insingle = not insingle
            elif c == '"':
                indouble = not indouble
            elif c == '\\':
                lastbslash = True
                continue
            if c == ' ' and not insingle and not indouble:
                if firstpart:
                    out += '('
                    firstpart = False
                else:
                    out += ','
            else:
                out += c
        else:
            out += '\\' + c
            lastbslash = False
    if firstpart:
        out += '('
    if not insingle and not indouble:
        out += ')'
    return out

def console_source(text, commands):
    """The text as Python: commands typed as 'Cmd a b' as calls. One of
    several lines is only looked at if it is no Python as it is (its lines
    may be of a text)."""
    if '\n' in text.strip():
        try:
            compile(text, '<string>', 'exec')
            return text
        except (OverflowError, ValueError, SyntaxError):
            pass
    out = []
    for line in text.split('\n'):
        parts = line.split()
        if parts and parts[0] in commands:
            line = _pythonise(line)
        out.append(line)
    return '\n'.join(out)

def console_names(env, word):
    """The names, or the attributes of a dotted name, beginning as word."""
    import builtins, keyword
    base, dot, start = word.rpartition('.')
    if dot:
        if not all(p.isidentifier() for p in base.split('.')):
            return []
        # (looked up, never called)
        parts = base.split('.')
        obj = env[parts[0]] if parts[0] in env else getattr(builtins, parts[0])
        for p in parts[1:]:
            obj = getattr(obj, p)
        found = [base + '.' + n for n in dir(obj)]
    else:
        found = list(env) + dir(builtins) + keyword.kwlist
    hidden = not start.startswith('_')
    return sorted({n for n in found if n.startswith(word) and
                   not (hidden and n[len(base) + len(dot):].startswith('_'))})

class _Writer:
    """Veusz consolewindow._Writer: an output stream for the console, while
    it runs a command and for its thread. What other threads write goes to
    the stream before it; what is written later (by something that kept the
    stream, such as a logging handler) to the one there is then."""
    def __init__(self, write, error, before):
        import threading
        self._write = write
        self._error = error
        self._before = before
        self._thread = threading.get_ident()
    def write(self, text):
        import threading
        if self._write is None:
            other = sys.stderr if self._error else sys.stdout
        elif threading.get_ident() != self._thread:
            other = self._before
        else:
            self._write(text, self._error)
            return len(text)
        if other is not None and other is not self:
            other.write(text)
        return len(text)
    def end(self):
        self._write = None
    def flush(self):
        pass

class _Reader:
    """Veusz consolewindow._Reader: no input."""
    def read(self, *args):
        raise IOError('Interactive input not supported')
    def readline(self, *args):
        raise IOError('Interactive input not supported')

def console_run(env, text, commands, write, running=lambda on: None, filename=''):
    """Veusz CommandInterpreter.run(): commands typed as 'Cmd a b' are
    called; the value of the last statement is printed. Returns whether
    there was no error."""
    import ast
    # (a script file's own name in its tracebacks, and as __file__)
    name = filename or '<string>'
    before = env.get('__name__')
    if filename:
        import os
        env['__file__'] = filename
        env['__name__'] = '__main__'
        sys.path.insert(0, os.path.dirname(filename)) # (as python FILE)
    out = console_source(text, commands) + '\n'
    if not out.strip():
        return True
    done = False
    saved = sys.stdout, sys.stderr, sys.stdin
    writers = _Writer(write, False, sys.stdout), _Writer(write, True, sys.stderr)
    sys.stdout, sys.stderr = writers
    sys.stdin = _Reader()
    try:
        try:
            tree = ast.parse(out, name)
            last = [tree.body.pop()] if tree.body and isinstance(tree.body[-1], ast.Expr) else []
            if filename: # (its values are not shown)
                tree.body, last = tree.body + last, []
            code = [compile(tree, name, 'exec'),
                    compile(ast.Interactive(last), name, 'single')]
        except (OverflowError, ValueError, SyntaxError, RecursionError, MemoryError):
            for line in traceback.format_exception(*sys.exc_info()):
                sys.stderr.write(line)
        else:
            try:
                running(True)
                for c in code:
                    exec(c, env)
                done = True
                # (Stop may still come here, not after it)
                running(False)
            except BaseException:
                running(False)
                for line in traceback.format_exception(*sys.exc_info()):
                    sys.stderr.write(line)
    finally:
        for w in writers:
            w.end()
        sys.stdout, sys.stderr, sys.stdin = saved
        if filename:
            env['__name__'] = before
            if os.path.dirname(filename) in sys.path:
                sys.path.remove(os.path.dirname(filename))
    return done


# (Feusz) Each evaluation of an untrusted document has a deadline (see
# _limits); nested ones keep the earliest.
def _with_limits(f):
    import functools, inspect
    sig = inspect.signature(f)

    @functools.wraps(f)
    def limited(*args, **kwargs):
        trusted = sig.bind(*args, **kwargs).arguments.get('trusted', True)
        with _limits(bool(trusted)):
            return f(*args, **kwargs)
    return limited

for _name in ('evaluate1d', 'evaluate_function', 'evaluate_grid', 'evaluate_text',
              'evaluate_texts', 'evaluate2d', 'dataset_plugin'):
    globals()[_name] = _with_limits(globals()[_name])
del _name
