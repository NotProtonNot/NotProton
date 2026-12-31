"""Check game-watch's wire format and every size on the connected display."""

import ctypes
import re
import subprocess
import sys


def desktop():
    cg = ctypes.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
    cg.CGMainDisplayID.restype = ctypes.c_uint32
    screen = cg.CGMainDisplayID()
    if not screen:
        return None
    cg.CGDisplayPixelsWide.restype = cg.CGDisplayPixelsHigh.restype = ctypes.c_size_t
    width, height = cg.CGDisplayPixelsWide(screen), cg.CGDisplayPixelsHigh(screen)
    return f"{width}x{height}" if width and height else None


def dimensions(size):
    assert re.fullmatch(r"[1-9][0-9]{2,4}x[1-9][0-9]{2,4}", size), size
    pair = tuple(map(int, size.split("x")))
    assert max(pair) <= 65535, size
    return pair


def main(watch):
    def probe(request):
        return subprocess.run([watch, "--resolution", request], capture_output=True,
                              text=True, timeout=5)

    current = desktop()
    auto = probe("auto")
    if not current:
        assert auto.returncode == 1 and not auto.stdout, auto
        print("game-watch: no desktop, resolution probe declined")
        return
    auto.check_returncode()
    selected, maximum, names = auto.stdout.rstrip("\n").split(" ")
    sizes = names.split(",")
    assert selected == current and maximum == sizes[0], auto
    assert 0 < len(sizes) <= 256, sizes
    pairs = [dimensions(size) for size in sizes]
    assert pairs == sorted(set(pairs), reverse=True), sizes

    # A missing mode must fall back locally, without changing the saved value.
    missing = next(f"{n}x999" for n in range(100, 400) if f"{n}x999" not in sizes)
    cases = [("", current), ("max", maximum), (missing, current), ("1920x1080x60", current)]
    for request, want in cases + [(size, size) for size in sizes]:
        result = probe(request)
        assert result.returncode == 0 and result.stdout == f"{want} {maximum} {names}\n", result
    assert desktop() == current
    print(f"game-watch: {len(sizes)} unique display sizes, max {maximum}, auto {current}, fallback OK")


if __name__ == "__main__":
    main(sys.argv[1])
