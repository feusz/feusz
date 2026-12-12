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

import ast, importlib, re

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

def _substitute(names, expression, thispart):
    """Veusz substituteDatasets(): dataset names become _DS_(name, part)."""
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
            code = compile(tree, what, 'eval')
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
                else:
                    ctx[s] = val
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
            code = compile(defn, '<definition>', 'eval')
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

def _evaluate(ctx, names, trusted, expr, part, parametric=None):
    """Evaluate a dataset expression (dataset names replaced by their part)."""
    import numpy as N
    newexpr = _substitute(frozenset(names), expr, part)
    allowed = _allowed_names(ctx) | {'_DS_'}
    if parametric is not None:
        allowed.add('t')
    code = _compile(newexpr, trusted, allowed)
    env = dict(ctx)
    env['_DS_'] = _dataset
    if parametric is not None:
        p = parametric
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
