# PlatformIO extra script for nRF52840 boards. After firmware.hex is built:
#  1. check the image size against what the board's layout and bootloader accept (custom_max_image_size). The linker does
#     not catch it (.data is placed after the code unchecked) and PlatformIO's "Flash: x%" is against the board maximum,
#     so the size is counted from the .hex itself; too big = the build fails (the SenseCAP P1 bootloader silently refuses
#     an image over its limit);
#  2. make firmware.uf2 for drag-and-drop flashing (double-tap reset, copy onto the drive), with the UF2 family the
#     board's bootloader takes (custom_uf2_family; generic nRF52840 0xADA52840, the SenseCAP P1 needs 0x28860044).
Import("env")  # noqa: F821 (PlatformIO)
import os
import subprocess


def image_size(hex_path):
    """Bytes from the lowest to the highest address in the .hex, flash only (UICR/FICR records skipped)."""
    lo, hi, base = None, 0, 0
    with open(hex_path) as f:
        for line in f:
            if not line.startswith(":"):
                continue
            n, addr, kind = int(line[1:3], 16), int(line[3:7], 16), int(line[7:9], 16)
            if kind == 2:
                base = int(line[9:13], 16) << 4
            elif kind == 4:
                base = int(line[9:13], 16) << 16
            elif kind == 0 and base + addr < 0x10000000:
                a = base + addr
                lo = a if lo is None else min(lo, a)
                hi = max(hi, a + n)
    return hi - (lo or 0)


def after_hex(source, target, env):
    hex_path = target[0].get_abspath()
    limit = int(env.GetProjectOption("custom_max_image_size"))
    size = image_size(hex_path)
    print("Image size: %d B of %d B allowed (%d B left)" % (size, limit, limit - size))
    if size > limit:
        print("*** ERROR: the image is %d B over the %d B this board accepts. Shrink the build." % (size - limit, limit))
        env.Exit(1)
    family = env.GetProjectOption("custom_uf2_family")
    uf2conv = os.path.join(env.PioPlatform().get_package_dir("framework-arduinoadafruitnrf52"), "tools", "uf2conv",
                           "uf2conv.py")
    uf2 = hex_path[:-4] + ".uf2"
    subprocess.check_call([env.subst("$PYTHONEXE"), uf2conv, "-f", family, "-c", "-o", uf2, hex_path])
    print("UF2: %s (family %s)" % (uf2, family))


env.AddPostAction("$BUILD_DIR/${PROGNAME}.hex", after_hex)  # noqa: F821
