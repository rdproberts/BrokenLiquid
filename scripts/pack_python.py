"""Packs the Python library scripts need into a folder next to the programs (PLAN.md 6.11):

    python pack_python.py <tools/python3 of vcpkg> <folder>

<folder>/python3xx.zip  the standard library, compiled, without its tests, IDLE, Tk and installers
<folder>/DLLs           its binary modules and the libraries they use (on Linux and macOS the lib-dynload modules)
<folder>/LICENSE.txt    Python's licence
"""

import os
import py_compile
import shutil
import subprocess
import sys
import tempfile
import zipfile

# What an embedded Python has no use for.
LEFT_OUT = {
    "__pycache__", "curses", "ensurepip", "idlelib", "lib2to3", "site-packages",
    "test", "tkinter", "turtledemo", "venv",
}
FILES_LEFT_OUT = {"antigravity.py", "pty.py", "this.py", "tty.py", "turtle.py", "_aix_support.py",
                  "_android_support.py", "_apple_support.py", "_ios_support.py", "_osx_support.py"}
if sys.platform == "darwin":
    FILES_LEFT_OUT.remove("_osx_support.py")  # sysconfig reads it there


def main(source, target):
    version = f"{sys.version_info.major}.{sys.version_info.minor}"
    if os.path.isdir(os.path.join(source, "Lib")):  # Windows: tools/python3/Lib and DLLs
        library = os.path.join(source, "Lib")
        binaries = os.path.join(source, "DLLs")
        kinds = (".pyd", ".dll")
    else:  # Linux and macOS: <prefix>/tools/python3 next to <prefix>/lib/python3.x and its lib-dynload
        library = os.path.join(source, "..", "..", "lib", "python" + version)
        binaries = os.path.join(library, "lib-dynload")
        kinds = (".so",)
    shutil.rmtree(target, ignore_errors=True)
    os.makedirs(os.path.join(target, "DLLs"))
    name = f"python{sys.version_info.major}{sys.version_info.minor}.zip"
    with (zipfile.ZipFile(os.path.join(target, name + ".part"), "w", zipfile.ZIP_DEFLATED, compresslevel=9) as out,
          tempfile.TemporaryDirectory(dir=target) as scratch):
        compiled = os.path.join(scratch, "module.pyc")
        for folder, folders, files in os.walk(library):
            folders[:] = sorted(f for f in folders if f not in LEFT_OUT and f != "lib-dynload" and not f.startswith("config-"))
            inside = os.path.relpath(folder, library)
            for file in sorted(files):
                if not file.endswith(".py") or (inside == "." and file in FILES_LEFT_OUT):
                    continue
                shown = os.path.normpath(os.path.join(inside, file))
                py_compile.compile(os.path.join(folder, file), compiled, dfile=shown, doraise=True,
                                   invalidation_mode=py_compile.PycInvalidationMode.UNCHECKED_HASH)
                with open(compiled, "rb") as f:
                    # A fixed date: the same Python gives the same file.
                    info = zipfile.ZipInfo(shown.replace(os.sep, "/") + "c", (2026, 1, 1, 0, 0, 0))
                    info.compress_type = zipfile.ZIP_DEFLATED
                    out.writestr(info, f.read())
    for file in sorted(os.listdir(binaries)):
        if file.lower().endswith(kinds):
            shutil.copyfile(os.path.join(binaries, file), os.path.join(target, "DLLs", file))
    if sys.platform == "darwin":
        bundle_mac_libraries(os.path.join(library, "..", ".."), os.path.join(target, "DLLs"))
    elif kinds == (".so",):
        bundle_libraries(os.path.join(library, "..", ".."), os.path.join(target, "DLLs"))
    licence = os.path.join(source, "..", "..", "share", "python3", "copyright")
    if os.path.isfile(licence):
        shutil.copyfile(licence, os.path.join(target, "LICENSE.txt"))
    os.replace(os.path.join(target, name + ".part"), os.path.join(target, name))


def bundle_libraries(prefix, folder):
    """Linux: the libraries the modules need that come with Python's build (sqlite, OpenSSL, ...) go
    beside them, and every file there looks for them beside itself ($ORIGIN). The rest is the system's."""
    patchelf = shutil.which("patchelf")
    if not patchelf:
        sys.exit("patchelf is needed (scripts/linux/setup.sh installs it)")
    libraries = os.path.join(prefix, "lib")
    todo = sorted(os.listdir(folder))
    seen = set(todo)
    while todo:
        file = os.path.join(folder, todo.pop())
        needed = subprocess.run([patchelf, "--print-needed", file], check=True, capture_output=True, text=True).stdout.split()
        for name in needed:
            source = os.path.join(libraries, name)
            if name in seen or not os.path.exists(source):
                continue
            seen.add(name)
            shutil.copyfile(os.path.realpath(source), os.path.join(folder, name))
            todo.append(name)
    for name in sorted(os.listdir(folder)):
        subprocess.run([patchelf, "--set-rpath", "$ORIGIN", os.path.join(folder, name)], check=True)


def bundle_mac_libraries(prefix, folder):
    """macOS: the same with its own tools. What is found by a full path outside `prefix` is the system's.
    Changing a file breaks its signature, and Apple silicon runs nothing unsigned: each is signed again,
    for this machine only ("-"), as the linker does."""
    libraries = os.path.join(prefix, "lib")
    todo = sorted(os.listdir(folder))
    seen = set(todo)
    while todo:
        name = todo.pop()
        file = os.path.join(folder, name)
        os.chmod(file, 0o755)
        lines = subprocess.run(["otool", "-L", file], check=True, capture_output=True, text=True).stdout.splitlines()[1:]
        changes = ["-id", "@loader_path/" + name] if name.endswith(".dylib") else []
        for needed in (line.split(" (")[0].strip() for line in lines):
            base = os.path.basename(needed)
            source = os.path.join(libraries, base)
            if base == name or not os.path.exists(source):
                continue
            changes += ["-change", needed, "@loader_path/" + base]
            if base not in seen:
                seen.add(base)
                shutil.copyfile(os.path.realpath(source), os.path.join(folder, base))
                todo.append(base)
        if changes:
            subprocess.run(["install_name_tool", *changes, file], check=True, stderr=subprocess.DEVNULL)
        subprocess.run(["codesign", "--force", "--sign", "-", file], check=True, stderr=subprocess.DEVNULL)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
