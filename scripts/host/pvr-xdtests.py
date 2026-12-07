#!/usr/bin/env python3
"""Run tools/re/g10test.py's kernels on the A11's GPU through x-droid's GPU
driver (powervr's UAPI, Apple compute jobs: docs/GPU-DRIVER.md K4a) instead
of the lab, and compare every output buffer with the emulator's.

    scripts/host/pvr-xdtests.py [--queue] [TEST...]     (default: all kernels)
    scripts/host/pvr-xdtests.py --gallium [TEST...]     through Mesa's gallium driver
    scripts/host/pvr-xdtests.py --bundle FILE [TEST...] (only write the bundle)

Each kernel is compiled by x-droid's compiler as for the lab's xdtest job
(gpu-lab.py xdtest_case: the binary, its buffers, 64 threads, the
emulator's expected output). All of them go into one bundle
(tools/regread/pvr-compute.c describes the format), which the phone fetches
over the USB network (the Mac is 172.16.42.2) and runs with
`pvr-compute run` (one synchronous job per kernel) or, with --queue,
`pvr-compute queue` (all queued at once on a compute context). The results
come back the same way (wget --post-file), or through the console
(base64) when the phone's wget posts nothing (its busybox does).

Needs: the phone in Linux on a kernel with Apple compute jobs (phase-1
patches 0032-0033) and pvr-compute in its ramdisk, the console server, the
USB network.

--gallium runs the same kernels through x-droid's gallium driver instead:
the OpenCL module they were compiled from (g10test's tests.spv) and their
buffers go to xd-cl-run (Mesa, built for the phone by
scripts/host/build-mesa-phone.sh and sent along), which compiles each
kernel inside the driver (spirv_to_nir, create_compute_state) and runs it
with launch_grid. The same compiler gives the same binary, so the
emulator's expectations hold.

Compute jobs set up no scratch memory yet: a kernel that
spills would fail (none of the test kernels does).
"""
import base64
import http.server
import importlib.util
import os
import struct
import subprocess
import sys
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
HOST, PORT = "172.16.42.2", 8643


def load_lab():
    spec = importlib.util.spec_from_file_location("gpulab", os.path.join(HERE, "gpu-lab.py"))
    lab = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(lab)
    return lab


def pad4(b):
    return bytes(b) + b"\0" * (-len(b) % 4)


def bundle(lab, names):
    """(bundle bytes, [case]) for the kernels"""
    cases, out = [], [b"XDCB", struct.pack("<II", 1, len(names))]
    for name in names:
        os.environ["XD_TEST"] = name
        lab.XDTEST.clear()
        c = dict(lab.xdtest_case())
        cases.append(c)
        bufs = [bytes(len(c["bufs"][0]))] + [bytes(b) for b in c["bufs"][1:]]
        out.append(name.encode()[:32].ljust(32, b"\0"))
        out.append(struct.pack("<5I", c["threads"], 64, 16, len(bufs), len(c["code"])))
        out.append(pad4(c["code"]))
        for b in bufs:
            out.append(struct.pack("<I", len(b)) + pad4(b))
    return b"".join(out), cases


def bundle_gallium(lab, names):
    """(XDCS bundle bytes, [case]): the SPIR-V module and each kernel's buffers"""
    sys.path.insert(0, os.path.join(REPO, "tools", "re"))
    import g10test
    cases, out = [], []
    for name in names:
        os.environ["XD_TEST"] = name
        lab.XDTEST.clear()
        c = dict(lab.xdtest_case())
        cases.append(c)
        bufs = [bytes(len(c["bufs"][0]))] + [bytes(b) for b in c["bufs"][1:]]
        out.append(name.encode()[:32].ljust(32, b"\0"))
        out.append(g10test.kname(name).encode()[:64].ljust(64, b"\0"))
        out.append(struct.pack("<3I", c["threads"], 64, len(bufs)))
        for b in bufs:
            out.append(struct.pack("<I", len(b)) + pad4(b))
    # one module with every requested kernel (xdtest_case compiles one at a time)
    g10test.our_binaries([t for t in g10test.TESTS if t[0] in names])
    spv = open(os.path.join(REPO, ".cache", "g10test", "ours", "tests.spv"), "rb").read()
    head = b"XDCS" + struct.pack("<II", 1, len(spv)) + pad4(spv) + struct.pack("<I", len(names))
    return head + b"".join(out), cases


XD_CL_RUN = os.path.join(REPO, ".cache", "mesa-lineage", "build-phone", "src", "gallium",
                         "drivers", "xdroid", "xd-cl-run")


def parse_results(data, cases):
    res, p = [], 0
    for c in cases:
        status, us, n = struct.unpack_from("<3I", data, p)
        p += 12
        res.append((status, us, data[p:p + n]))
        p += n + (-n % 4)
    return res


class Server(http.server.BaseHTTPRequestHandler):
    files, posted = {}, {}

    def do_GET(self):
        body = self.files.get(self.path)
        self.send_response(200 if body is not None else 404)
        self.send_header("Content-Length", str(len(body or b"")))
        self.end_headers()
        self.wfile.write(body or b"")

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0"))
        self.posted[self.path] = self.rfile.read(n)
        self.send_response(200)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *a):
        pass


def console(cmd, timeout=600):
    r = subprocess.run([sys.executable, os.path.join(HERE, "console.py"), "run", "--timeout",
                        str(timeout), cmd], capture_output=True, text=True)
    return r.stdout


def main():
    args = sys.argv[1:]
    queue = "--queue" in args
    gallium = "--gallium" in args
    out_file = None
    if "--bundle" in args:
        out_file = args[args.index("--bundle") + 1]
        del args[args.index("--bundle"):args.index("--bundle") + 2]
    args = [a for a in args if a not in ("--queue", "--gallium")]
    names = args or subprocess.run(
        [sys.executable, os.path.join(REPO, "tools", "re", "g10test.py"), "--names"],
        capture_output=True, text=True, check=True).stdout.split()
    lab = load_lab()
    data, cases = (bundle_gallium if gallium else bundle)(lab, names)
    print("bundle: %d kernels, %d bytes" % (len(cases), len(data)))
    if out_file:
        open(out_file, "wb").write(data)
        return

    Server.files = {"/cases.bin": data}
    mode = "gallium" if gallium else "queue" if queue else "run"
    url = "http://%s:%d" % (HOST, PORT)
    if gallium:
        stripped = os.path.join(os.environ.get("TMPDIR", "/tmp"), "xd-cl-run")
        subprocess.run(["/opt/homebrew/opt/llvm/bin/llvm-strip", "-o", stripped, XD_CL_RUN],
                       check=True)
        Server.files["/xd-cl-run"] = open(stripped, "rb").read()
        run = ("wget -q -O xd-cl-run %s/xd-cl-run && chmod 755 xd-cl-run && "
               "%s./xd-cl-run cases.bin results.bin" % (url, os.environ.get("XD_PHONE_ENV", "")))
    else:
        run = "pvr-compute %s cases.bin results.bin" % mode
    srv = http.server.ThreadingHTTPServer((HOST, PORT), Server)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    log = console("cd /tmp && rm -f cases.bin results.bin && wget -q -O cases.bin %s/cases.bin && "
                  "%s; wget -q -O /dev/null --post-file=results.bin %s/results.bin; echo posted $?"
                  % (url, run, url), timeout=1200)
    print("\n".join(l for l in log.splitlines() if l.strip() and not l.startswith("[")))
    results = Server.posted.get("/results.bin")
    if not results:     # busybox's wget posted an empty body on the phone
        print("(results not posted: fetching them through the console)")
        b64 = console("base64 /tmp/results.bin", timeout=600)
        results = base64.b64decode("".join(l.strip() for l in b64.splitlines()
                                           if l.strip() and not l.startswith(("[", "console"))))
    srv.shutdown()

    good = bad = 0
    for c, (status, us, got) in zip(cases, parse_results(results, cases)):
        g = c["g10test"]
        opts = dict(c["opts"])
        opts["ulp"] = max(opts.get("ulp", 0), opts.get("hw_ulp", 0))
        if status:
            verdict, ok = ("not compiled by the driver" if gallium else "job error -%d" % status), False
        else:
            ok, why = g.compare(c["types"], opts, c["expect"], got)
            verdict = "MATCHES THE EMULATOR" if ok else "differs: %s" % why.replace(
                "Apple", "emulator").replace("ours", "GPU")
        print("%-10s %s" % (c["name"], verdict))
        good += ok
        bad += not ok
    print("== %d match, %d do not (%s, through the driver)" % (
        good, len(cases) - good, "gallium: Mesa's driver" if gallium else mode))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
