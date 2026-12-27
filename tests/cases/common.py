"""Shared by the case files in this folder, which run with it in front of them and with bl and FOLDER defined.

Every function of a case file whose name starts with case_ is one test (test_python.cpp, PythonCases).
"""
import math
import os
import shutil
import time

NAN, INF = float("nan"), float("inf")


def refused(call, *args, **kw):
    """The call raises an ordinary error; the reason."""
    try:
        got = call(*args, **kw)
    except (bl.Error, ValueError, TypeError) as error:
        return str(error) or "refused"
    raise AssertionError(f"accepted: {got!r}")


def told(call, *args, **kw):
    """What the call warns of, one line each."""
    import warnings
    with warnings.catch_warnings(record=True) as seen:
        warnings.simplefilter("always")
        call(*args, **kw)
    return "\n".join(str(w.message) for w in seen)


def same(a, b, within=1e-6):
    if isinstance(a, (tuple, list)):
        assert len(a) == len(b), (a, b)
        for x, y in zip(a, b):
            same(x, y, within)
    else:
        assert abs(a - b) <= within, f"{a} is not {b}"


def block(x=60, y=40, z=20, **kw):
    part = bl.new_part()
    return part, part.box(x, y, z, **kw)


def plate(x=200, y=200, z=2):
    """A plate and an empty sketch on it."""
    part = bl.new_part()
    outline = part.sketch()
    outline.rectangle_center((0, 0), x, y)
    part.extrude(outline, z)
    return part, part.sketch()


def saved(part, name):
    path = FOLDER + name
    part.save(path)
    return path


def all_ok(part):
    bad = [(f.name, f.state, f.message) for f in part.features if f.state not in ("ok", "suppressed")]
    assert not bad, bad
