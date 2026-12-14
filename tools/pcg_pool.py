"""A process pool for the post-codegen passes that work file by file (or function by function) with no state shared
between the items: results come back in the order of the items, so sums, lists and messages match a serial run.

  POSTCODEGEN_JOBS=n   worker count (default: os.cpu_count() - 2); 1 runs everything in this process

The worker function and its arguments must be picklable (module-level functions, functools.partial): Windows starts
every worker as a new interpreter. A SystemExit raised in a worker (the passes' sys.exit on an unexpected tree) comes
back to the caller like any exception.
"""
import concurrent.futures
import gc
import os


gc.disable()  # no reference cycles worth collecting in these short-lived processes; output is unaffected


def jobs():
    n = int(os.environ.get('POSTCODEGEN_JOBS') or 0) or (os.cpu_count() or 1) - 2
    return max(1, min(n, 61))  # 61: the most a Windows process pool can wait on


def _start(init, initargs):
    if init:
        init(*initargs)


def pmap(func, items, init=None, initargs=(), chunksize=1):
    items = list(items)
    n = min(jobs(), len(items))
    if n <= 1:
        if init:
            init(*initargs)
        return [func(item) for item in items]
    with concurrent.futures.ProcessPoolExecutor(n, initializer=_start, initargs=(init, initargs)) as pool:
        return list(pool.map(func, items, chunksize=chunksize))
