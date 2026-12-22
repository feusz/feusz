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
    return numpy.array(vals, dtype=numpy.intc).reshape((-1, 4))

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

import ast, functools, importlib, re

_split_re = re.compile(r'(`.*?`|[\.+\-*/\(\)\[\],<>=!|%^~& ])')
_quote_re = re.compile(r'^`.*`$')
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
        quoted.append(m.group(0)[1:-1])
        return '_FEUSZ_BQ_%i_' % (len(quoted) - 1)

    try:
        tree = ast.parse(re.sub(r'`.*?`', unquote, expression), mode='eval')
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

def _substitute(names, expression, thispart):
    """Veusz substituteDatasets(): dataset names become _DS_(name, part)."""
    scoped = _substitute_scoped(names, expression, thispart)
    if scoped is not None:
        return scoped
    bits = _split_re.split(expression)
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
            if bit in names:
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

def _validate(tree, names):
    """Raise UnsafeExpression unless the expression only computes with
    allowed names: no attribute access, lambdas, comprehensions, ..."""
    for node in ast.walk(tree):
        if not isinstance(node, _ALLOWED_NODES):
            raise UnsafeExpression('%s is not allowed' % type(node).__name__)
        if isinstance(node, ast.Name):
            if node.id not in names:
                raise UnsafeExpression("name '%s' is not allowed" % node.id)
        elif isinstance(node, ast.Call):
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
# and check the size of an array an operator or a function would make
# before it is made. Work done inside one C call (one numpy operation on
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
        _state.deadline, _state.cancellable = deadline, cancellable
        _state.calls = 0
        if cancellable:
            _cancel_check()
        if deadline is not None or cancellable:
            sys.setprofile(_profile)
        return self

    def __exit__(self, *exc):
        _state.deadline, _state.cancellable = self._saved
        sys.setprofile(self._profile)
        return False

def _too_large(what='the result'):
    return UnsafeExpression('%s would be too large for an untrusted document '
                            '(trust the document to allow it)' % what)

def _size(v):
    """Elements of a value (1 for a scalar)."""
    import numpy as N
    if isinstance(v, N.ndarray):
        return v.size
    if isinstance(v, (str, bytes, list, tuple, range)):
        return len(v)
    return 1

def _limit_for(*inputs):
    return max([_MAX_ELEMENTS] + [_size(v) for v in inputs])

def _no_objects(*values):
    import numpy as N
    for v in values:
        if isinstance(v, N.ndarray) and v.dtype == object:
            raise UnsafeExpression('object arrays are not allowed in an untrusted document')

def _check_broadcast(*values):
    """Refuse operands whose broadcast result is too large."""
    import numpy as N
    arrays = [v for v in values if isinstance(v, N.ndarray)]
    if len(arrays) < 1:
        return
    _no_objects(*arrays)
    if len(arrays) < 2 and not any(isinstance(v, (list, tuple)) for v in values):
        return
    try:
        shape = N.broadcast_shapes(*[N.shape(v) for v in values
                                     if isinstance(v, (N.ndarray, list, tuple))])
    except ValueError:
        return  # (numpy will say the shapes do not match)
    n = 1
    for d in shape:
        n *= int(d)
    if n > _limit_for(*values):
        raise _too_large()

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
    _check()
    f = _BINOPS[op]
    if _int(a) and _int(b):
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
            if _int(n) and isinstance(seq, seqs) and len(seq) * max(n, 0) > _MAX_ELEMENTS:
                raise _too_large()
        elif op == 'Add' and isinstance(a, seqs) and isinstance(b, seqs):
            if len(a) + len(b) > _limit_for(a, b):
                raise _too_large()
    if op == 'MatMult':
        import numpy as N
        x, y = N.asarray(a), N.asarray(b)
        _no_objects(x, y)
        if x.ndim and y.ndim:
            k = max(x.shape[-1], 1)
            if (x.size // k) * (y.size // k) > _limit_for(x, y):
                raise _too_large()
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
        if op not in ('Is', 'IsNot', 'In', 'NotIn'):
            _check_broadcast(a, b)
        r = _CMPOPS[op](a, b)
        if i + 1 < len(ops) and not r:
            return r
    return r

class _Guard(ast.NodeTransformer):
    """Operators and comparisons of a validated untrusted expression as
    calls of _binop and _compare (names the expression cannot use: they
    start with "_")."""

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

def _guarded(tree):
    return ast.fix_missing_locations(_Guard().visit(tree))

# Functions of an untrusted context that could make large results: each
# estimates the size of its result from its arguments (or raises), before
# the call. Those not here make results no larger than their inputs.

def _arg(args, kwargs, i, name, default=None):
    if len(args) > i:
        return args[i]
    return kwargs.get(name, default)

def _prod(shape):
    import numpy as N
    n = 1
    for d in (N.atleast_1d(N.asarray(shape, dtype=float)).tolist()
              if not isinstance(shape, int) else [shape]):
        if not (d >= 0) or d == float('inf'):
            raise _too_large()
        n *= d
    return n

def _arange_size(args, kwargs):
    import math
    vals = list(args[:3])
    if len(vals) == 1:
        start, stop, step = 0, vals[0], kwargs.get('step', 1)
    else:
        start, stop = _arg(args, kwargs, 0, 'start', 0), _arg(args, kwargs, 1, 'stop')
        step = _arg(args, kwargs, 2, 'step', 1)
    if stop is None:
        start, stop = 0, start
    try:
        n = math.ceil((float(stop) - float(start)) / float(step))
    except (TypeError, ValueError, ZeroDivisionError, OverflowError):
        return 0  # (numpy says what is wrong)
    return max(n, 0)

def _repeat_size(args, kwargs):
    import numpy as N
    a, r = _arg(args, kwargs, 0, 'a'), _arg(args, kwargs, 1, 'repeats', 1)
    if _int(r):
        return _size(a) * max(r, 0)
    return float(N.sum(N.asarray(r, dtype=float)))

def _diag_size(args, kwargs):
    import numpy as N
    v = N.asarray(_arg(args, kwargs, 0, 'v'))
    k = abs(int(_arg(args, kwargs, 1, 'k', 0)))
    return (v.size + k) ** 2 if v.ndim == 1 else v.size

def _bins_size(args, kwargs, i, square=False):
    import numpy as N
    bins = _arg(args, kwargs, i, 'bins', 10)
    if isinstance(bins, (int, float)) and not isinstance(bins, bool):
        return float(bins) ** 2 if square else float(bins)
    return _size(N.asarray(bins)) ** (2 if square else 1)

def _bincount_size(args, kwargs):
    import numpy as N
    x = N.asarray(_arg(args, kwargs, 0, 'x'))
    m = _arg(args, kwargs, 2, 'minlength', 0) or 0
    return max(float(N.max(x)) + 1 if x.size else 0, float(m))

def _cov_size(args, kwargs):
    import numpy as N
    m = N.asarray(_arg(args, kwargs, 0, 'm'))
    k = m.shape[0] if m.ndim == 2 else 1
    return k * k

def _dot_size(args, kwargs):
    import numpy as N
    a, b = N.asarray(args[0]), N.asarray(args[1])
    if not a.ndim or not b.ndim:
        return max(a.size, b.size)
    k = max(a.shape[-1], 1)
    return (a.size // k) * (b.size // k)

_SIZES = {
    'zeros': lambda a, k: _prod(_arg(a, k, 0, 'shape')),
    'ones': lambda a, k: _prod(_arg(a, k, 0, 'shape')),
    'full': lambda a, k: _prod(_arg(a, k, 0, 'shape')),
    'arange': _arange_size,
    'linspace': lambda a, k: float(_arg(a, k, 2, 'num', 50)),
    'logspace': lambda a, k: float(_arg(a, k, 2, 'num', 50)),
    'geomspace': lambda a, k: float(_arg(a, k, 2, 'num', 50)),
    'eye': lambda a, k: float(_arg(a, k, 0, 'N')) * float(
        _arg(a, k, 1, 'M') or _arg(a, k, 0, 'N')),
    'identity': lambda a, k: float(_arg(a, k, 0, 'n')) ** 2,
    'tri': lambda a, k: float(_arg(a, k, 0, 'N')) * float(
        _arg(a, k, 1, 'M') or _arg(a, k, 0, 'N')),
    'tile': lambda a, k: _size(_arg(a, k, 0, 'A')) * _prod(_arg(a, k, 1, 'reps')),
    'repeat': _repeat_size,
    'resize': lambda a, k: _prod(_arg(a, k, 1, 'new_shape')),
    'broadcast_to': lambda a, k: _prod(_arg(a, k, 1, 'shape')),
    'outer': lambda a, k: _size(a[0]) * _size(a[1]),
    'kron': lambda a, k: _size(a[0]) * _size(a[1]),
    'meshgrid': lambda a, k: len(a) * _prod([_size(x) for x in a]) if a else 0,
    'diag': _diag_size,
    'histogram': lambda a, k: _bins_size(a, k, 1),
    'histogram_bin_edges': lambda a, k: _bins_size(a, k, 1),
    'histogram2d': lambda a, k: _bins_size(a, k, 2, square=True),
    'bincount': _bincount_size,
    'convolve': lambda a, k: _size(a[0]) + _size(a[1]),
    'correlate': lambda a, k: _size(a[0]) + _size(a[1]),
    'polyfit': lambda a, k: _size(a[0]) * (float(_arg(a, k, 2, 'deg', 1)) + 1),
    'concatenate': lambda a, k: sum(_size(x) for x in a[0]) if a else 0,
    'stack': lambda a, k: sum(_size(x) for x in a[0]) if a else 0,
    'hstack': lambda a, k: sum(_size(x) for x in a[0]) if a else 0,
    'vstack': lambda a, k: sum(_size(x) for x in a[0]) if a else 0,
    'column_stack': lambda a, k: sum(_size(x) for x in a[0]) if a else 0,
    'append': lambda a, k: _size(a[0]) + _size(_arg(a, k, 1, 'values')),
    'cov': _cov_size,
    'corrcoef': _cov_size,
    'dot': _dot_size,
    'inner': _dot_size,
}
# functions of several arrays, which broadcast them
_BROADCASTS = frozenset(('where', 'clip', 'isclose', 'allclose', 'interp', 'select'))

def _limited_function(name, f):
    """`f` checking the deadline, and the size of its result if it can
    make large ones (or refusing object arrays)."""
    size = _SIZES.get(name)
    broadcasts = name in _BROADCASTS or (
        hasattr(f, 'nin') and getattr(f, 'nin', 1) >= 2)

    def limited(*args, **kwargs):
        _check()
        if kwargs.get('dtype') in (object, 'O', 'object'):
            raise UnsafeExpression('object arrays are not allowed in an untrusted document')
        if size is not None:
            try:
                n = size(args, kwargs)
            except UnsafeExpression:
                raise
            except Exception:
                n = 0  # (numpy says what is wrong with the arguments)
            if n > _limit_for(*args):
                raise _too_large('the result of %s()' % name)
        elif broadcasts:
            _check_broadcast(*args)
        return f(*args, **kwargs)
    limited.__name__ = name
    return limited

def _safe_range(*args):
    r = range(*args)
    if len(r) > _MAX_ELEMENTS:
        raise _too_large('range()')
    return r

def _safe_sum(iterable, start=0):
    _check()
    if not isinstance(start, (int, float, complex)):
        raise UnsafeExpression('sum() of sequences is not allowed in an untrusted document')
    return _cap_int(builtins.sum(iterable, start))

def _int_result(f, name):
    """`f` refusing integers of more than 63 bits (int(1e300), floor(...))"""
    def limited(*args, **kwargs):
        _check()
        r = f(*args, **kwargs)
        if _int(r) and r.bit_length() > _MAX_INT_BITS:
            raise OverflowError('%s() gives an integer too large for an untrusted '
                                'document' % name)
        return r
    limited.__name__ = name
    return limited

# (these compute with unbounded integers before returning)
_UNSAFE_MATH = frozenset(('factorial', 'comb', 'perm', 'prod', 'lcm'))

def _untrusted_value(name, val, module=None):
    """What an untrusted context holds for `val`: guarded if need be, or
    None if it may not be used."""
    if module in ('math', 'cmath'):
        if name in _UNSAFE_MATH:
            return None
        return _int_result(val, name) if callable(val) else val
    if callable(val) and not isinstance(val, type):
        return _limited_function(name, val)
    return val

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
        return N.frombuffer(v[0], dtype=N.float64).reshape(v[1]).copy()
    return v

_compiled = {}

def _compile(expr, trusted, names, what='<expression>'):
    key = (expr, trusted, frozenset(names) if not trusted else None)
    code = _compiled.get(key)
    if code is None:
        if trusted:
            code = compile(expr, what, 'eval')
        else:
            if len(expr) > _MAX_LENGTH:
                raise UnsafeExpression('expression is too long')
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
        ctx['__builtins__'] = {n: getattr(builtins, n) for n in _SAFE_BUILTINS}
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
        b = ctx['__builtins__']
        b['range'] = _safe_range
        b['sum'] = _safe_sum
        b['int'] = _int_result(int, 'int')
        b['round'] = _int_result(round, 'round')
        ctx['_B_'] = _binop
        ctx['_C_'] = _compare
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
                        not isinstance(val, type(mod.sin))):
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
    newexpr = _substitute(frozenset(names), expr, part)
    allowed = _allowed_names(ctx) | {'_DS_'}
    if parametric is not None:
        allowed.add('t')
    code = _compile(newexpr, trusted, allowed)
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
    return eval(code, env)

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
    and filters), in order; None for any other expression. Datasets only
    in an index (a filter) are left out."""
    try:
        tree = ast.parse(expr, mode='eval')
    except SyntaxError:
        return None
    found = []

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
            return ok(node.value, index) and ok(node.slice, True)
        if isinstance(node, ast.Call):
            f = node.func
            fname = (f.id if isinstance(f, ast.Name) else
                     f.attr if isinstance(f, ast.Attribute) else None)
            if fname == '_DS_' and isinstance(f, ast.Name):
                if (len(node.args) == 2 and isinstance(node.args[0], ast.Constant)
                        and not node.keywords):
                    if not index and node.args[0].value not in found:
                        found.append(node.args[0].value)
                    return True
                return False
            if fname in _ELEMENTWISE and not node.keywords:
                return all(ok(a, index) for a in node.args)
            return index and all(ok(a, index) for a in node.args)
        if index and isinstance(node, (ast.Compare, ast.BoolOp, ast.Slice, ast.Tuple)):
            return all(ok(c, index) for c in ast.iter_child_nodes(node)
                       if isinstance(c, ast.expr))
        return False

    return found if ok(tree, False) else None

def _carried_errors(ctx, names, trusted, expr, values):
    """(Feusz, Veusz #593) The rows (data, serr) or (data, perr, nerr) of
    an expression's `values` with the errors of the datasets in it carried
    through, each moved by its errors in turn (in quadrature); None when
    there are none to carry."""
    import numpy as N
    carriers = _error_carriers(_substitute(frozenset(names), expr, 'data'))
    if not carriers:
        return None
    moves = []
    symmetric = True
    for name in carriers:
        parts = {}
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
        moves.append((name, data, up, down))
    if not moves:
        return None
    pos = N.zeros(values.shape)
    neg = N.zeros(values.shape)
    sym = N.zeros(values.shape)
    for name, data, up, down in moves:
        changed = []
        for step in (up, down):
            def ds(n, p, name=name, moved=data + step):
                return moved.copy() if n == name and p == 'data' else _dataset(n, p)
            out = N.asarray(_evaluate(ctx, names, trusted, expr, 'data', None, ds), N.float64)
            if out.shape != values.shape:
                return None
            changed.append(out - values)
        hi = N.maximum(N.maximum(changed[0], changed[1]), 0.)
        lo = N.minimum(N.minimum(changed[0], changed[1]), 0.)
        pos += hi**2
        neg += lo**2
        sym += ((changed[0] - changed[1]) / 2.)**2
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
        code = _compile(expr, trusted,
                        _allowed_names(ctx) | {variable} | {n for n, v in constants})
        env = dict(ctx)
        env.update(constants)
        env[variable] = points
        out = N.asarray(eval(code, env) + N.zeros(points.shape), dtype=N.float64)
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
        names = set()
        env = dict(ctx)
        for name, values in variables:
            if not _identifier_re.match(name):
                raise RuntimeError('invalid variable')
            names.add(name)
            env[name] = N.frombuffer(values, dtype=N.float64).copy().reshape(shape)
        code = _compile(expr, trusted, _allowed_names(ctx) | names)
        out = N.asarray(eval(code, env) + N.zeros(shape), dtype=N.float64)
        if out.shape != shape:
            raise RuntimeError('Result has the wrong shape')
        return (log, N.ascontiguousarray(out).tobytes(), None)
    except UnsafeExpression as e:
        return (log, b'', 'unsafe expression: %s' % e)
    except Exception as e:
        return (log, b'', str(e))

def _latex_escape(text):
    """Veusz utils.latexEscape()"""
    text = text.replace('\\', '\ue000')
    text = re.sub(r'([_\^\[\]\{\}])', r'\\\1', text)
    return text.replace('\ue000', '{\\backslash}')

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

def evaluate_text(expr, imports, definitions, trusted, filename, lang):
    """Veusz _StdRenderer._expandExpr(): the text of an expression in a
    label (an untrusted document's must pass the allow-list)."""
    ctx = dict(_context(bool(trusted), tuple(map(tuple, imports)),
                        tuple(map(tuple, definitions)))[0])
    ctx.update(_text_functions(filename, lang))
    try:
        code = _compile(expr.strip(), trusted, _allowed_names(ctx))
    except Exception:
        return '* Evaluation error *'
    try:
        return str(eval(code, ctx))
    except Exception as e:
        return '* Evaluation error: %s *' % _latex_escape(str(e))

def evaluate_texts(expr, imports, definitions, trusted):
    """(Feusz, a binding's Values) the items of an expression giving
    texts, in the document's context (an untrusted document's must pass
    the allow-list): a text is one item. Returns (items, error or None)."""
    ctx = dict(_context(bool(trusted), tuple(map(tuple, imports)),
                        tuple(map(tuple, definitions)))[0])
    try:
        code = _compile(expr.strip(), trusted, _allowed_names(ctx))
        out = eval(code, ctx)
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
            xarange = N.arange(xs[0], xs[1]+xs[2], xs[2])
            yarange = N.arange(ys[0], ys[1]+ys[2], ys[2])
            yi, xi = N.indices((len(yarange), len(xarange)))
            env['x'] = xarange[xi]
            env['y'] = yarange[yi]
            # as in Veusz, dataset names are not substituted here
            code = _compile(expr, trusted, allowed | {'x', 'y'})
            try:
                data = eval(code, env)
            except Exception as e:
                raise RuntimeError('Error evaluating expression: %s\nError: %s' % (expr, e))
            data = data + env['x']*0
            xrange = (xs[0] - xs[2]*0.5, xs[1] + xs[2]*0.5)
            yrange = (ys[0] - ys[2]*0.5, ys[1] + ys[2]*0.5)
        elif kind == 'expression':
            expr = args[0]
            newexpr = _substitute(names, expr, 'data')
            substituted = [a.value for a in _ds_calls(newexpr)]
            data = eval(_compile(newexpr, trusted, allowed), env)
            data = N.array(data, dtype=N.float64)
            if data.ndim != 2:
                raise RuntimeError('Expression has wrong dimensions')
        elif kind == 'xyz':
            vals = []
            for expr in args:
                newexpr = _substitute(names, expr, 'data')
                try:
                    vals.append(eval(_compile(newexpr, trusted, allowed), env))
                except UnsafeExpression:
                    raise
                except Exception as e:
                    raise RuntimeError('Error evaluating expression: %s\nError: %s' % (newexpr, e))
            minx, maxx, stepx, stepsx = _get_spacing(vals[0])
            miny, maxy, stepy, stepsy = _get_spacing(vals[1])
            xrange = (minx-stepx*0.5, maxx+stepx*0.5)
            yrange = (miny-stepy*0.5, maxy+stepy*0.5)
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
    raise RuntimeError('Plugin returned an unknown kind of dataset: %r' % (ds,))

def dataset_plugin_list():
    """The dataset plugins for menus and dialogs (Veusz
    MainWindow.definePlugins() and PluginDialog.addFields()): a list of
    (name, menu, description_short, description_full, author,
    has_parameters, fields), each field (class, name, descr, default,
    options, row, column)."""
    return _plugin_list(_plugins().datasetpluginregistry)

def _plugin_list(registry):
    out = []
    for kls in registry:
        plugin = kls()
        fields = []
        for row, entry in enumerate(plugin.fields):
            row_fields = entry if isinstance(entry, (list, tuple)) else [entry]
            for col, f in enumerate(row_fields):
                fields.append((type(f).__name__, f.name, f.descr, f.default,
                               dict(getattr(f, 'options', {})), row, col))
        out.append((kls.name, list(kls.menu), kls.description_short,
                    kls.description_full, kls.author, bool(kls.has_parameters),
                    fields))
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
        for f in plugin.fields:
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
    """False if text is an incomplete statement (Veusz slotEnter())."""
    try:
        return codeop.compile_command(text) is not None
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

class _Writer:
    """Veusz consolewindow._Writer: an output stream for the console."""
    def __init__(self, write, error):
        self._write = write
        self._error = error
    def write(self, text):
        self._write(text, self._error)
        return len(text)
    def flush(self):
        pass

class _Reader:
    """Veusz consolewindow._Reader: no input."""
    def read(self, *args):
        raise IOError('Interactive input not supported')
    def readline(self, *args):
        raise IOError('Interactive input not supported')

def console_run(env, text, commands, write):
    """Veusz CommandInterpreter.run(): commands typed as 'Cmd a b' are
    called; a single statement has its value printed."""
    out = ''
    for line in text.split('\n'):
        parts = line.split()
        if parts and parts[0] in commands:
            line = _pythonise(line)
        out += line + '\n'
    if not out.strip():
        return
    saved = sys.stdout, sys.stderr, sys.stdin
    sys.stdout, sys.stderr, sys.stdin = _Writer(write, False), _Writer(write, True), _Reader()
    try:
        stattype = 'single' if out.count('\n') == 2 else 'exec'
        try:
            code = compile(out, '<string>', stattype)
        except (OverflowError, ValueError, SyntaxError):
            for line in traceback.format_exception(*sys.exc_info()):
                sys.stderr.write(line)
        else:
            try:
                exec(code, env)
            except BaseException:
                for line in traceback.format_exception(*sys.exc_info()):
                    sys.stderr.write(line)
    finally:
        sys.stdout, sys.stderr, sys.stdin = saved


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
