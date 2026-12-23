"""Writes the reference part of docs/PYTHON.md from the module itself:

    blcli run scripts/python_reference.py docs/PYTHON.md
"""

import re
import sys

import brokenliquid as bl

MARK = "<!-- Written by scripts/python_reference.py: do not edit from here on. -->"


def tidy(signature):
    """pybind11's signature the way people write it."""
    s = re.sub(r"\bself: [\w.]+(, )?", "", signature)
    s = s.replace("brokenliquid.", "").replace("collections.abc.Sequence", "list")
    s = re.sub(r"typing\.Supports(Int|Float|Index)( \| typing\.Supports(Int|Float|Index))*",
               lambda m: "int" if "Int" in m[0] else "float", s)
    s = re.sub(r": (object|str|bool|int|float) \| None(?= = None)", "", s)
    s = re.sub(r": (object|str|bool|int|float)(?=[,)= ])", "", s)
    s = re.sub(r" = ", "=", s)
    s = s.replace(" -> None", "").replace(" -> object", "").replace("**kwargs", "**filters")
    return re.sub(r"=''", '=""', s)


def line(name, thing):
    doc = (thing.__doc__ or "").strip()
    if isinstance(thing, property):
        writable = "" if thing.fset is None else " (can be set)"
        return f"- `{name}`{writable}" + (f": {doc}" if doc else "")
    signature, _, text = doc.partition("\n")
    text = " ".join(text.split())
    return f"- `{tidy(signature)}`" + (f": {text}" if text else "")


def members(cls):
    own = {n: v for n, v in vars(cls).items() if not n.startswith("_")}
    for name in sorted(own, key=lambda n: (not isinstance(own[n], property), n)):
        yield line(name, own[name] if isinstance(own[name], property) else getattr(cls, name))


def reference():
    yield MARK
    yield ""
    yield "### Functions of the module"
    yield ""
    for name in sorted(n for n in dir(bl) if not n.startswith("_")):
        thing = getattr(bl, name)
        if callable(thing) and not isinstance(thing, type):
            yield line(name, thing)
    order = ["Document", "Part", "Sketch", "Entity", "Dimension", "Rectangle", "Feature", "Body", "Face", "Edge",
             "Assembly", "Component", "Mate", "Reference", "Drawing", "View"]
    classes = {n: getattr(bl, n) for n in dir(bl) if isinstance(getattr(bl, n), type) and n != "Error" and not n.startswith("_")}
    for name in order + sorted(set(classes) - set(order)):
        cls = classes[name]
        base = cls.__bases__[0].__name__
        yield ""
        yield f"### {name}" + (f" (also everything of {base})" if base in classes else "")
        yield ""
        doc = (cls.__doc__ or "").strip()
        if doc:
            yield doc
            yield ""
        yield from members(cls)


if len(sys.argv) != 2:
    sys.exit(__doc__)
with open(sys.argv[1], encoding="utf-8") as f:
    text = f.read()
with open(sys.argv[1], "w", encoding="utf-8", newline="\n") as f:
    f.write(text.partition(MARK)[0] + "\n".join(reference()) + "\n")
