"""Looks for mistakes in the C++ with clang-tidy, using the headers of the Zig that builds the editor:

    python scripts/tidy.py                      the files that differ from the last commit
    python scripts/tidy.py --all                every file, as the CI does; it takes some minutes
    python scripts/tidy.py src/app/app.cpp      these files

The tools come from scripts/requirements-lint.txt. In a computer of a person they stay in the folder .tools (scripts/setup.py).
"""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import subprocess
import sys

from tools import ROOT, TURN, find_zig, tool, turn

WINDOWS = ("UNICODE", "_UNICODE", "NOMINMAX", "WIN32_LEAN_AND_MEAN", "_WIN32_WINNT=0x0a00", "__MSVCRT_VERSION__=0xE00")
DEFINES = ("IMGUI_ENABLE_TEST_ENGINE", "IMGUI_USE_WCHAR32", "Py_LIMITED_API=0x030D0000",
           # What Zig says to its own copy of the library of C++.
           "_LIBCPP_ABI_VERSION=1", "_LIBCPP_ABI_NAMESPACE=__1", "_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_NONE", "_LIBCPP_HAS_THREADS=1", "_LIBCPP_HAS_MONOTONIC_CLOCK=1", "_LIBCPP_HAS_MUSL_LIBC=0",
           "_LIBCPP_HAS_VENDOR_AVAILABILITY_ANNOTATIONS=0", "_LIBCPP_HAS_FILESYSTEM=1", "_LIBCPP_HAS_RANDOM_DEVICE=1", "_LIBCPP_HAS_LOCALIZATION=1", "_LIBCPP_HAS_UNICODE=1", "_LIBCPP_HAS_WIDE_CHARACTERS=1", "_LIBCPP_PSTL_BACKEND_SERIAL")
THIRDPARTY = ("imgui", "imgui/backends", "imgui/misc/cpp", "stb", "nlohmann")
LINUX = "_linux.cpp"  # the end of the name of a file that only Linux builds, so only Linux has what it includes
PACKAGES = ("glfw3", "gl", "x11", "xcb", "libcurl")


def flags(is_linux):
    library = Path(re.search(r'lib_dir["\s=:]+"([^"]+)"', subprocess.run([find_zig(), "env"], capture_output=True, encoding="utf-8", check=True).stdout)[1].replace("\\\\", "\\"))
    of_system = ("x86-linux-gnu", "generic-glibc", "x86-linux-any", "any-linux-any") if is_linux else ("x86_64-windows-any", "any-windows-any")
    system = [library / each for each in ("libcxx/include", "libcxxabi/include", "include", *(f"libc/include/{each}" for each in of_system))]
    system += [ROOT / "thirdparty" / each for each in THIRDPARTY]
    target, defines, packages = "x86_64-w64-windows-gnu", (*WINDOWS, *DEFINES), []
    if is_linux:
        target, defines = "x86_64-linux-gnu", ("_GNU_SOURCE", "__GLIBC_MINOR__=39", *DEFINES)  # the one of Ubuntu 24.04
        # After the headers of Zig: libcurl is in the folder where Ubuntu has its own headers of C, and those do not go with the ones of Zig.
        said = subprocess.run(["pkg-config", "--cflags", *PACKAGES], capture_output=True, encoding="utf-8", check=True).stdout.split()
        packages = [part for each in said for part in (("-idirafter", each[2:]) if each.startswith("-I") else (each,))] + ["-idirafter", "/usr/include"]
    return [f"--target={target}", "-std=c++23", "-nostdinc", "-nostdinc++", "-I", str(ROOT / "src"), *(part for folder in system for part in ("-isystem", str(folder))), *(f"-D{name}" for name in defines), *packages]


def changed():
    said = subprocess.run(["git", "status", "--porcelain", "-uall", "--no-renames", "--", "src"], cwd=ROOT, capture_output=True, encoding="utf-8", check=True).stdout
    return [line[3:] for line in said.splitlines() if line.endswith(".cpp") and "D" not in line[:2]]


def main():
    names = sys.argv[1:]
    files = sorted(file.relative_to(ROOT).as_posix() for file in (ROOT / "src").rglob("*.cpp")) if names == ["--all"] else names or changed()
    if os.name == "nt":
        files = [file for file in files if not file.endswith(LINUX)]
    tidy, options = tool("clang-tidy"), {is_linux: flags(is_linux) for is_linux in {file.endswith(LINUX) for file in files}}

    def look(file):
        done = subprocess.run([tidy, "--quiet", file, "--", *options[file.endswith(LINUX)]], cwd=ROOT, capture_output=True, encoding="utf-8", errors="replace")
        return file, done.returncode, done.stdout

    wrong, said = [], set()
    with ThreadPoolExecutor(max(1, (os.cpu_count() or 2) // (8 if os.name == "nt" else 1))) as pool:
        for file, code, text in pool.map(look, files):
            if code:
                wrong.append(file)
            for part in re.split(r"(?m)^(?=\S.*?:\d+:\d+: (?:warning|error):)", text):  # a header is seen once for each file that includes it
                if part.strip() and part not in said:
                    said.add(part)
                    print(part.rstrip(), flush=True)
    print(f"clang-tidy: {len(files)} files, " + (f"{len(wrong)} with something to correct" if wrong else "nothing to correct"))
    return 1 if wrong else 0


if __name__ == "__main__":
    with turn(place=TURN.with_name("tidy.txt")):  # it only reads, so it goes beside a build, but one at a time
        code = main()
    sys.exit(code)
