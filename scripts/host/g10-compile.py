#!/usr/bin/env python3
"""Compile Metal compute kernels (or a vertex + fragment pair) to A11 (G10)
GPU machine code on the Mac.

    scripts/host/g10-compile.py kernel.metal FUNCTION [-o out.bin]
    scripts/host/g10-compile.py shaders.metal FRAGMENT --vertex VERTEX [-o out]
    scripts/host/g10-compile.py kernel.metal FUNCTION --arch applegpu_g13g

--arch picks another target of Apple's compiler (applegpu-nt
-available-archs ios 16.0): applegpu_g11p (A12), _g12p (A13), _g13g (M1),
for comparing the A11's instruction set with the documented M1 one.

Uses Xcode's Metal toolchain (a system-managed cryptex, mounted on first use
by `xcrun metal`): metal -> AIR library, then applegpu-nt with a pipeline
script (mtlp-json) for -arch applegpu_g10p, iOS 16. The result is a "Mach-O
GPU executable applegpu_g10p"; its __TEXT,__compute section holds a GPU
object of the same kind as Apple's precompiled driver kernels in
AGXMetalA11.bundle/ds.g10p (__TEXT,__text = the machine code, __GPU_* =
metadata). Prints the code bytes and writes the whole executable and the
GPU object next to -o. docs/GPU.md has the context.
"""

import argparse
import glob
import json
import os
import struct
import subprocess
import sys
import tempfile

MNT = "/private/var/run/com.apple.security.cryptexd/mnt"


def die(msg):
    sys.exit("ERROR: " + msg)


def toolchain():
    found = glob.glob(os.path.join(MNT, "com.apple.MobileAsset.MetalToolchain*",
                                   "Metal.xctoolchain", "usr", "bin"))
    if not found:
        subprocess.run(["xcrun", "metal", "--version"], capture_output=True)   # mounts it
        found = glob.glob(os.path.join(MNT, "com.apple.MobileAsset.MetalToolchain*",
                                       "Metal.xctoolchain", "usr", "bin"))
    if not found:
        die("Metal toolchain not found (install it from Xcode: Settings > Components)")
    return sorted(found)[-1]


def sections(d):
    """{(segname, sectname): (file offset, bytes)} of a Mach-O."""
    ncmds = struct.unpack_from("<I", d, 16)[0]
    off, out = 32, {}
    for _ in range(ncmds):
        cmd, size = struct.unpack_from("<II", d, off)
        if cmd == 0x19:
            nsect = struct.unpack_from("<I", d, off + 64)[0]
            for j in range(nsect):
                so = off + 72 + 80 * j
                sect = d[so:so + 16].rstrip(b"\0").decode()
                seg = d[so + 16:so + 32].rstrip(b"\0").decode()
                _, sz, fo = struct.unpack_from("<QQI", d, so + 32)
                out[(seg, sect)] = (fo, d[fo:fo + sz])
        off += size
    return out


def compile_kernel(source, function, out, arch="applegpu_g10p"):
    tc = toolchain()
    with tempfile.TemporaryDirectory() as tmp:
        air, lib, script = (os.path.join(tmp, n) for n in ("k.air", "k.metallib", "k.mtlp-json"))
        subprocess.run([os.path.join(tc, "metal"), "-w", "-target", "air64-apple-ios16.0", "-c",
                        source, "-o", air], check=True)
        subprocess.run([os.path.join(tc, "metallib"), air, "-o", lib], check=True)
        with open(script, "w") as f:
            json.dump({"libraries": {"paths": [{"path": lib, "label": "lib"}]},
                       "pipelines": {"compute_pipelines": [
                           {"compute_function": "alias:lib#%s" % function}]}}, f)
        subprocess.run([os.path.join(tc, "applegpu-nt"), "-arch", arch,
                        "-platform_version", "ios", "16.0", "16.0", "-N", script, lib,
                        "-o", out], check=True)
    exe = open(out, "rb").read()
    _, obj = sections(exe)[("__TEXT", "__compute")]
    with open(out + ".obj", "wb") as f:
        f.write(obj)
    return obj


def compile_render(source, vertex, fragment, out, pixel_format="BGRA8Unorm",
                   arch="applegpu_g10p", color_formats=None, color_attrs=None,
                   pipeline_attrs=None):
    """A render pipeline (vertex + fragment; one BGRA8Unorm colour attachment
    unless color_formats {index: MTLPixelFormat name} says otherwise): the
    executable's __TEXT,__vertex and __TEXT,__fragment sections are GPU
    objects like __compute (code in __TEXT,__text, compiler metadata in
    __GPU_METADATA etc., the fields the Metal driver turns into program
    words). The pipeline script must be named *.mtlp-json."""
    tc = toolchain()
    with tempfile.TemporaryDirectory() as tmp:
        air, lib, script = (os.path.join(tmp, n) for n in ("r.air", "r.metallib", "r.mtlp-json"))
        # colour attachment i's pixel format (color_formats {i: name}, gaps
        # are Invalid); default one BGRA8Unorm attachment
        fmts = color_formats or {0: pixel_format}
        attachments = [{"pixel_format": fmts.get(i, "Invalid")} for i in range(max(fmts) + 1)]
        for i, k, v in color_attrs or ():         # e.g. write_mask, blending_enabled
            attachments[i][k] = v
        pipe = {"vertex_function": "alias:lib#%s" % vertex,
                "fragment_function": "alias:lib#%s" % fragment,
                "color_attachments": attachments}
        pipe.update(pipeline_attrs or {})          # e.g. raster_sample_count
        subprocess.run([os.path.join(tc, "metal"), "-w", "-target", "air64-apple-ios16.0", "-c",
                        source, "-o", air], check=True)
        subprocess.run([os.path.join(tc, "metallib"), air, "-o", lib], check=True)
        with open(script, "w") as f:
            json.dump({"libraries": {"paths": [{"path": lib, "label": "lib"}]},
                       "pipelines": {"render_pipelines": [pipe]}}, f)
        subprocess.run([os.path.join(tc, "applegpu-nt"), "-arch", arch,
                        "-platform_version", "ios", "16.0", "16.0", "-N", script, lib,
                        "-o", out], check=True)
    exe = open(out, "rb").read()
    objs = {}
    for stage in ("vertex", "fragment"):
        _, obj = sections(exe)[("__TEXT", "__" + stage)]
        with open("%s.%s.obj" % (out, stage), "wb") as f:
            f.write(obj)
        objs[stage] = obj
    return objs


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("source")
    ap.add_argument("function", help="compute kernel, or the fragment function with --vertex")
    ap.add_argument("--vertex", help="vertex function: compile a render pipeline")
    ap.add_argument("--arch", default="applegpu_g10p", help="target (default applegpu_g10p)")
    ap.add_argument("--color-format", action="append", default=[], metavar="I=NAME",
                    help="colour attachment I's pixel format (MTLPixelFormat name without "
                    "the prefix, e.g. 0=RGBA32Uint); repeatable; default 0=BGRA8Unorm")
    ap.add_argument("--color-attr", action="append", default=[], metavar="I:KEY=JSON",
                    help="another key of colour attachment I (metal-pipelines-script(5)), "
                    "e.g. '0:write_mask=\"Red Alpha\"', '0:blending_enabled=true'")
    ap.add_argument("--pipeline-attr", action="append", default=[], metavar="KEY=JSON",
                    help="another render pipeline key, e.g. raster_sample_count=4")
    ap.add_argument("-o", default=None)
    args = ap.parse_args()
    cattr = [(int(a.split(":", 1)[0]), a.split(":", 1)[1].split("=", 1)[0],
              json.loads(a.split("=", 1)[1])) for a in args.color_attr]
    pattr = {k: json.loads(v) for k, v in (a.split("=", 1) for a in args.pipeline_attr)}
    cfmt = {int(k): v for k, v in (c.split("=", 1) for c in args.color_format)} or None
    out = args.o or os.path.splitext(args.source)[0] + "." + args.arch.split("_")[-1]
    if args.vertex:
        for stage, obj in compile_render(args.source, args.vertex, args.function, out,
                                         arch=args.arch, color_formats=cfmt,
                                         color_attrs=cattr, pipeline_attrs=pattr).items():
            text = sections(obj).get(("__TEXT", "__text"), (0, b""))[1]
            print("%s.%s.obj: %d bytes of %s code" % (out, stage, len(text), args.arch))
            print(text.hex(" "))
        return
    obj = compile_kernel(args.source, args.function, out, arch=args.arch)
    text = sections(obj).get(("__TEXT", "__text"), (0, b""))[1]
    print("%s: %d bytes of %s code" % (out + ".obj", len(text), args.arch))
    print(text.hex(" "))


if __name__ == "__main__":
    main()
