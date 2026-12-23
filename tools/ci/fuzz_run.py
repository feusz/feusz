# SPDX-License-Identifier: GPL-3.0-or-later
"""Running Feusz on fuzzed files, for fuzz_documents.py and fuzz_data.py."""

import os, subprocess, sys, tempfile, time


def _memory(process):
    """The memory (bytes) a running process uses, or 0 if not known."""
    if sys.platform.startswith('linux'):
        try:
            with open('/proc/%d/status' % process.pid) as f:
                for line in f:
                    if line.startswith('VmRSS:'):
                        return int(line.split()[1]) * 1024
        except OSError:
            pass
    elif os.name == 'nt':
        import ctypes
        from ctypes import wintypes

        class Counters(ctypes.Structure):
            _fields_ = [('cb', wintypes.DWORD), ('PageFaultCount', wintypes.DWORD)] + [
                (n, ctypes.c_size_t) for n in (
                    'PeakWorkingSetSize', 'WorkingSetSize', 'QuotaPeakPagedPoolUsage',
                    'QuotaPagedPoolUsage', 'QuotaPeakNonPagedPoolUsage',
                    'QuotaNonPagedPoolUsage', 'PagefileUsage', 'PeakPagefileUsage')]
        c = Counters()
        c.cb = ctypes.sizeof(c)
        if ctypes.windll.kernel32.K32GetProcessMemoryInfo(
                wintypes.HANDLE(int(process._handle)), ctypes.byref(c), c.cb):
            return c.PagefileUsage
    return 0


def run_feusz(feusz, document, timeout, memory, cwd=None):
    """Export `document` with Feusz. Returns what went wrong (None if it
    ended with one of its exit codes, also for an error) and its messages.
    `memory` (MiB) is checked about 50 times a second, not on macOS."""
    out = document + '.svg'
    env = dict(os.environ, QT_QPA_PLATFORM='offscreen')
    problem = None
    with tempfile.TemporaryFile() as messages:
        p = subprocess.Popen([os.path.abspath(feusz), '--export', out, document], env=env, cwd=cwd,
                             stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=messages)
        end = time.monotonic() + timeout
        while True:
            try:
                p.wait(0.02)
                break
            except subprocess.TimeoutExpired:
                pass
            if time.monotonic() > end:
                problem = 'no result after %g s' % timeout
            elif _memory(p) > memory * 2**20:
                problem = 'used more than %d MiB of memory' % memory
            if problem:
                p.kill()
                p.wait()
                break
        messages.seek(0)
        stderr = messages.read().decode('utf-8', 'replace')
    if os.path.exists(out):
        os.remove(out)
    if 'ERROR: AddressSanitizer' in stderr or 'runtime error:' in stderr:
        problem = 'sanitizer report'
    # (0: done, 1: an export failed, 2: wrong options)
    elif not problem and p.returncode not in (0, 1, 2):
        problem = 'crash (exit %d)' % p.returncode
    return problem, stderr
