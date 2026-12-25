"""matterefine-run's contract (docs/cli.md): exit codes, files, signals, the record. Standard library only.
usage: test_cli.py <matterefine-run> <mr_synth>"""
import glob
import json
import os
import re
import resource
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib

TOOL, SYNTH = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])

RECORD_KEYS = {
    "tool": str, "version": str, "git": str, "io": str, "status": str, "exit_code": int, "message": str,
    "inputs": dict, "outputs": dict, "first": (int, type(None)), "last": (int, type(None)), "scale": (int, float),
    "threads": int, "picture_colour": (str, type(None)), "params": dict, "analyze": (dict, type(None)),
    "frames": list, "skipped_frames": list, "empty_frames": list, "warnings": list, "total_ms": (int, float)}
FRAME_KEYS = {"frame", "width", "height", "matte_channel", "pixels_changed", "read_ms", "refine_ms", "write_ms"}


def png(path, w, h, rows, colour=0, bits=16):
    """rows: per row the raw samples; colour 0 grey, 2 RGB, 4 grey + alpha, 6 RGBA."""
    code = ">%dH" if bits == 16 else ">%dB"
    raw = b"".join(b"\0" + struct.pack(code % len(r), *r) for r in rows)
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, bits, colour, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def read_png(path):
    """(w, h, bits, colour, rows): a complete, undamaged PNG or an exception."""
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    at, idat, end = 8, b"", False
    while at < len(data):
        n, t = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + n]
        assert struct.unpack(">I", data[at + 8 + n:at + 12 + n])[0] == zlib.crc32(t + body)
        if t == b"IHDR":
            w, h, bits, colour = struct.unpack(">IIBB", body[:10])
        if t == b"IDAT":
            idat += body
        end |= t == b"IEND"
        at += 12 + n
    assert end
    raw, bpp = zlib.decompress(idat), {0: 1, 2: 3, 4: 2, 6: 4}[colour] * bits // 8
    stride, prev, rows = w * bpp, bytes(w * bpp), []
    assert len(raw) == h * (stride + 1)
    for y in range(h):
        kind, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a, b = line[i - bpp] if i >= bpp else 0, prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            p = a + b - c
            paeth = min((a, b, c), key=lambda v: abs(p - v))
            line[i] = (line[i] + (0, a, b, (a + b) // 2, paeth)[kind]) & 255
        prev = bytes(line)
        rows.append(struct.unpack(">%d%s" % (stride * 8 // bits, "H" if bits == 16 else "B"), prev))
    return w, h, bits, colour, rows


class Contract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.scenes = tempfile.mkdtemp()
        subprocess.run([SYNTH, cls.scenes, "480x270", "all"], check=True, stdout=subprocess.DEVNULL)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.scenes)

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir)
        # A square with a hole; 40 x 30, frames 9 to 12 (the frame number's width changes with %d).
        self.square = [[65535 if 5 <= x < 35 and 5 <= y < 25 and not (18 <= x < 21 and 14 <= y < 17) else 0
                        for x in range(40)] for y in range(30)]
        for f in range(9, 13):
            png("%s/m.%04d.png" % (self.dir, f), 40, 30, self.square)

    def path(self, name):
        return os.path.join(self.dir, name)

    def run_tool(self, *args, **kw):
        kw.setdefault("cwd", "/")
        p = subprocess.run([TOOL] + [str(a) for a in args], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           universal_newlines=True, **kw)
        lines = p.stdout.splitlines()
        return p.returncode, lines, p.stderr

    def refine(self, *args, first=9, last=12, out="o.%04d.png", **kw):
        code, lines, err = self.run_tool("--matte", self.path("m.%04d.png"), "--out", self.path(out), "--first", first,
                                         "--last", last, *args, **kw)
        rec = json.loads(lines[-1])
        self.check_record(rec, code)
        self.assertEqual(self.temps(), [])
        return code, rec, lines[:-1], err

    def temps(self):
        return [f for _, _, fs in os.walk(self.dir) for f in fs if f.startswith(".matterefine")]

    def check_record(self, rec, code):
        self.assertEqual(set(rec), set(RECORD_KEYS))
        for k, t in RECORD_KEYS.items():
            self.assertIsInstance(rec[k], t, k)
        self.assertEqual(rec["exit_code"], code)
        self.assertEqual(rec["status"], ["done", "failed", "usage", "input", "exists", "interrupted"][code])
        self.assertEqual(code == 0, rec["message"] == "")
        self.assertEqual(len(rec["params"]), 39)
        for f in rec["frames"]:
            self.assertEqual(set(f), FRAME_KEYS)
        if rec["first"] is not None:
            self.assertEqual(sorted([f["frame"] for f in rec["frames"]] + rec["skipped_frames"]),
                             list(range(rec["first"], rec["last"] + 1)))

    # ---- normal runs ----

    def test_default_run(self):
        code, rec, lines, _ = self.refine("--record", self.path("rec/r.json"))
        self.assertEqual(code, 0)
        self.assertEqual(lines, ["PROGRESS frame=%d done=%d total=4" % (f, f - 8) for f in range(9, 13)])
        self.assertEqual(json.load(open(self.path("rec/r.json"))), rec)
        self.assertEqual(sorted(os.path.basename(p) for p in glob.glob(self.path("o.*"))),
                         ["o.%04d.png" % f for f in range(9, 13)])
        w, h, bits, colour, rows = read_png(self.path("o.0010.png"))
        self.assertEqual((w, h, bits, colour), (40, 30, 16, 0))
        self.assertEqual(rows[15][19], 65535)  # Fill Holes is on by default
        self.assertEqual(rec["frames"][0]["pixels_changed"], 9)
        self.assertEqual(rec["warnings"], [])

    def test_png_round_trip_and_nothing_on(self):
        rows = [[(y * 256 + x) * 257 % 65536 for x in range(256)] for y in range(256)]
        png(self.path("all.0001.png"), 256, 256, rows)
        for ext in ("png", "exr"):  # through half and back: only to 11 bits, so png compares, exr runs
            code, lines, err = self.run_tool("--matte", self.path("all.%04d.png"), "--out", self.path("same.####." + ext),
                                             "--first", 1, "--last", 1, "--set", "fill.enable=false")
            self.assertEqual(code, 0, err)
            self.assertIn("no operation is on", json.loads(lines[-1])["warnings"][0]["text"])
        self.assertEqual([list(r) for r in read_png(self.path("same.0001.png"))[4]], rows)

    def test_frame_numbers(self):
        for f in range(9, 13):
            os.rename(self.path("m.%04d.png" % f), self.path("n.%d.png" % f))
        code, lines, err = self.run_tool("--matte", self.path("n.%d.png"), "--out", self.path("out/p.######.exr"),
                                         "--first", 9, "--last", 11)
        self.assertEqual(code, 0, err)
        self.assertEqual(sorted(os.listdir(self.path("out"))), ["p.%06d.exr" % f for f in (9, 10, 11)])

    def test_relative_paths_and_no_home(self):
        env = {"HOME": self.path("home"), "LD_LIBRARY_PATH": "/nonexistent"}
        os.mkdir(self.path("home"))
        os.chmod(self.path("home"), 0)
        self.addCleanup(os.chmod, self.path("home"), 0o700)
        code, lines, err = self.run_tool("--matte", "m.%04d.png", "--out", "o.%04d.png", "--first", 9, "--last", 9,
                                         cwd=self.dir, env=env)
        self.assertEqual(code, 0, err)
        self.assertTrue(os.path.exists(self.path("o.0009.png")))
        code, _, err = self.run_tool("--matte", "m.%04d.png", "--out", "q.%04d.png", "--first", 9, "--last", 9,
                                     cwd=self.dir, env={})
        self.assertEqual(code, 0, err)

    def test_matte_channel(self):
        rgba = [[v for x in range(8) for v in (1000, 2000, 6000, 40000)] for _ in range(8)]
        rgb = [[v for x in range(8) for v in (1000, 2000, 6000)] for _ in range(8)]
        png(self.path("rgba.0001.png"), 8, 8, rgba, 6)
        png(self.path("rgb.0001.png"), 8, 8, rgb, 2)

        def go(name, *args):
            code, lines, _ = self.run_tool("--matte", self.path(name + ".%04d.png"), "--out", self.path("c.%04d.png"),
                                           "--first", 1, "--last", 1, "--overwrite", "--set", "fill.enable=false", *args)
            rec = json.loads(lines[-1])
            if code:
                return code, rec["message"]
            return rec["frames"][0]["matte_channel"], read_png(self.path("c.0001.png"))[4][0][0]
        self.assertEqual(go("rgba"), ("A", 40000))
        self.assertEqual(go("rgba", "--matte-channel", "R"), ("R", 1000))  # as stored, not multiplied by A
        self.assertEqual(go("rgb", "--matte-channel", "mean"), ("mean", 3000))
        code, message = go("rgb")
        self.assertEqual(code, 3)
        self.assertIn("--matte-channel (channels: R, G, B)", message)
        self.assertEqual(go("rgb", "--matte-channel", "Z")[0], 3)

    def test_limit(self):
        half = [[65535 if x < 19 else 0 for x in range(40)] for _ in range(30)]
        png(self.path("l.0009.png"), 40, 30, half)
        png(self.path("l.0010.png"), 40, 30, [[0] * 40] * 30)
        code, rec, _, _ = self.refine("--limit", self.path("l.%04d.png"), last=10)
        self.assertEqual(code, 0)
        row = read_png(self.path("o.0009.png"))[4][15]
        self.assertEqual((row[18], row[19], row[20]), (65535, 0, 0))
        self.assertEqual([f["pixels_changed"] for f in rec["frames"]], [3, 0])
        self.assertEqual([w["frame"] for w in rec["warnings"]], [10])
        png(self.path("l.0009.png"), 20, 30, [r[:20] for r in half])
        code, rec, _, _ = self.refine("--limit", self.path("l.%04d.png"), last=10, out="x.%04d.png")
        self.assertEqual((code, rec["skipped_frames"]), (3, [9, 10]))
        self.assertIn("20x30, the matte 40x30", rec["message"])

    def test_empty_and_constant(self):
        png(self.path("m.0010.png"), 40, 30, [[0] * 40] * 30)
        code, rec, _, err = self.refine()
        self.assertEqual((code, rec["empty_frames"]), (0, [10]))
        self.assertEqual(rec["warnings"], [{"frame": 10, "text": "the input matte is constant 0"}])
        self.assertIn("frame 10", err)

    def test_params(self):
        with open(self.path("p.json"), "w") as f:
            json.dump({"fill.enable": False, "clean.enable": True, "clean.crush": 7}, f)
        code, rec, _, _ = self.refine("--params", self.path("p.json"), "--set", "clean.crush=2.5", "--record",
                                      self.path("r.json"))
        self.assertEqual(code, 0)
        self.assertEqual([rec["params"][k] for k in ("fill.enable", "clean.enable", "clean.crush")], [False, True, 2.5])
        code, again, _, _ = self.refine("--params", self.path("r.json"), out="o2.%04d.png")  # a record is a params file
        self.assertEqual((code, again["params"]), (0, rec["params"]))
        self.assertEqual(open(self.path("o.0009.png"), "rb").read(), open(self.path("o2.0009.png"), "rb").read())

    def test_scale(self):
        big, small = self.path("a.%04d.png"), self.path("b.%04d.png")
        for out, args in ((big, ["--set", "grow.amount=4", "--scale", 0.5]), (small, ["--set", "grow.amount=2"])):
            self.assertEqual(self.run_tool("--matte", self.path("m.%04d.png"), "--out", out, "--first", 9, "--last", 9,
                                           "--set", "grow.enable=true", "--set", "fill.enable=false", *args)[0], 0)
        self.assertEqual(open(big % 9, "rb").read(), open(small % 9, "rb").read())
        self.assertNotEqual([list(r) for r in read_png(big % 9)[4]], self.square)

    def test_analyze(self):
        matte = self.scenes + "/all_matte.exr"
        shutil.copy(matte, self.path("s.0005.exr"))
        base = ["--matte", self.path("s.%04d.exr"), "--matte-channel", "R"]
        code, lines, err = self.run_tool(*base, "--analyze", 5, "--record", self.path("a.json"))
        self.assertEqual((code, len(lines)), (0, 1), err)
        a = json.loads(lines[0])
        self.assertEqual(set(a), {"frame", "confident", "params", "notes"})
        self.assertTrue(a["confident"] and a["notes"])
        self.assertEqual(len(a["params"]), 17)
        self.assertEqual(json.load(open(self.path("a.json"))), a)
        run = base + ["--first", 5, "--last", 5]
        code, lines, _ = self.run_tool(*run, "--out", self.path("x.%04d.exr"), "--analyze", 5, "--analyze-apply")
        rec = json.loads(lines[-1])
        self.assertEqual((code, rec["analyze"]), (0, a))
        self.assertEqual({k: rec["params"][k] for k in a["params"]}, a["params"])
        self.assertEqual(self.run_tool(*run, "--out", self.path("y.%04d.exr"), "--params", self.path("a.json"))[0], 0)
        self.assertEqual(open(self.path("x.0005.exr"), "rb").read(), open(self.path("y.0005.exr"), "rb").read())
        code, lines, _ = self.run_tool(*run, "--out", self.path("z.%04d.exr"), "--analyze", 5, "--analyze-apply",
                                       "--set", "fill.solidAbove=0.5")
        self.assertEqual(json.loads(lines[-1])["params"]["fill.solidAbove"], 0.5)
        png(self.path("m.0009.png"), 40, 30, [[0] * 40] * 30)  # nothing to analyse: the settings stay
        code, rec, _, _ = self.refine("--analyze", 9, "--analyze-apply")
        self.assertEqual((code, rec["analyze"]["confident"], rec["params"]["fill.solidAbove"]), (0, False, 0.95))
        self.assertIn("no suggestion", rec["warnings"][0]["text"])

    # ---- refusals ----

    def test_usage(self):
        m, o = ["--matte", self.path("m.%04d.png")], ["--out", self.path("o.%04d.png")]
        r = ["--first", 9, "--last", 10]
        plate = ["--plate", self.path("m.%04d.png")]
        with open(self.path("bad.json"), "w") as f:
            f.write('{"clean.crush": 1,}')
        with open(self.path("unknown.json"), "w") as f:
            f.write('{"clean.crushh": 1}')
        with open(self.path("type.json"), "w") as f:
            f.write('{"clean.enable": 1}')
        cases = [
            ([], "--matte is required"), (m + r, "--out is required"), (m + o, "--first and --last"),
            (m + o + ["--first", 10, "--last", 9], "before --first"), (m + o + ["--first", "x", "--last", 9], "not a number"),
            (m + o + ["--first", 0, "--last", 90000000], "more than"),
            (m + o + r + ["--nope"], "unknown option"), (m + o + r + ["stray"], "unknown option"),
            (m + o + r + ["--plate"], "needs a value"), (m + o + r + m, "given twice"),
            (m + ["--out", self.path("o.png")] + r, "frame number"), (m + ["--out", self.path("o.%d.tif")] + r, ".exr and .png"),
            (m + o + r + ["--set", "clean.nope=1"], "unknown parameter 'clean.nope'"),
            (m + o + r + ["--set", "clean.crush=101"], "outside 0 to 100"),
            (m + o + r + ["--set", "clean.crush=nan"], "not a number"), (m + o + r + ["--set", "clean.crush"], "OP.PARAM=VALUE"),
            (m + o + r + ["--set", "clean.enable=2"], "not true or false"),
            (m + o + r + ["--params", self.path("bad.json")], "expected a name"),
            (m + o + r + ["--params", self.path("unknown.json")], "unknown parameter 'clean.crushh'"),
            (m + o + r + ["--params", self.path("type.json")], "must be true or false"),
            (m + o + r + ["--params", self.path("none.json")], "cannot read"),
            (m + o + r + ["--set", "snap.enable=true"], "--plate is needed by snap"),
            (m + o + r + ["--set", "width.enable=true", "--set", "width.matchPicture=true"], "width.matchPicture"),
            (m + o + r + plate + ["--set", "unmix.enable=true"], "--picture-colour linear"),
            (m + o + r + plate + ["--set", "unmix.enable=true", "--picture-colour", "display"], "convert it first"),
            (m + o + r + ["--picture-colour", "log"], "linear or display"), (m + o + r + ["--scale", 0], "--scale"),
            (m + o + r + ["--scale", 1.5], "--scale"), (m + o + r + ["--threads", 0], "--threads"),
            (m + o + r + ["--out-rgb", self.path("c.%d.exr")], "unmix.enable"),
            (m + o + r + ["--out-changes", self.path("o.%04d.png")], "same name"),
            (m + o + r + ["--analyze-apply"], "needs --analyze"), (m + o + ["--analyze", 9], "--analyze-apply"),
            (m + o + r + ["--record", self.path("o.0010.png")], "name of an output"),
            (m + ["--out", self.path("m.####.png"), "--overwrite"] + r, "is an input file"),
            (m + o + r + ["--overwrite", "--record", self.path("m.0009.png")], "is an input file"),
        ]
        before = sorted(os.listdir(self.dir))
        for args, text in cases:
            code, lines, err = self.run_tool(*args)
            self.assertEqual(code, 2, args)
            self.assertIn(text, err)
            rec = json.loads(lines[-1])
            self.check_record(rec, 2)
            self.assertIn(text, rec["message"])
        self.assertEqual(sorted(os.listdir(self.dir)), before)
        self.assertEqual(read_png(self.path("m.0009.png"))[4], [tuple(r) for r in self.square])

    def test_output_through_a_link_is_an_input(self):
        os.symlink(self.dir, self.path("link"))
        code, rec, _, _ = self.refine("--overwrite", out="link/m.%04d.png")
        self.assertEqual(code, 2)

    def test_input_problems(self):
        os.remove(self.path("m.0011.png"))
        code, rec, lines, _ = self.refine("--record", self.path("r.json"))
        self.assertEqual((code, lines, rec["skipped_frames"]), (3, [], [9, 10, 11, 12]))
        self.assertIn("m.0011.png", rec["message"])
        self.assertEqual(json.load(open(self.path("r.json")))["exit_code"], 3)
        self.assertEqual(glob.glob(self.path("o.*")), [])
        data = open(self.path("m.0010.png"), "rb").read()  # a cut-off file: the frames before it stay
        with open(self.path("m.0011.png"), "wb") as f:
            f.write(data[:len(data) // 2])
        code, rec, lines, _ = self.refine()
        self.assertEqual((code, rec["skipped_frames"], len(lines)), (3, [11, 12], 2))
        self.assertEqual(len(glob.glob(self.path("o.*"))), 2)

    def test_never_overwrites(self):
        with open(self.path("o.0011.png"), "w") as f:
            f.write("keep")
        code, rec, lines, _ = self.refine("--record", self.path("r.json"))
        self.assertEqual((code, lines), (4, []))
        self.assertIn("o.0011.png", rec["message"])
        self.assertEqual(open(self.path("o.0011.png")).read(), "keep")
        self.assertEqual(glob.glob(self.path("o.*")), [self.path("o.0011.png")])
        record = open(self.path("r.json")).read()
        code, rec, _, _ = self.refine("--record", self.path("r.json"), out="p.%04d.png")  # the record is protected too
        self.assertEqual((code, open(self.path("r.json")).read()), (4, record))
        code, rec, _, _ = self.refine("--overwrite", "--record", self.path("r.json"))
        self.assertEqual(code, 0)
        self.assertEqual(read_png(self.path("o.0011.png"))[0], 40)

    def test_cannot_write(self):
        os.mkdir(self.path("ro"))
        os.chmod(self.path("ro"), stat.S_IRUSR | stat.S_IXUSR)
        if os.access(self.path("ro"), os.W_OK):
            self.skipTest("root")
        code, rec, _, _ = self.refine(out="ro/o.%04d.png")
        self.assertEqual((code, rec["frames"]), (1, []))
        self.assertIn("cannot write", rec["message"])

    def test_disk_full(self):
        # A file size limit stands in for the full disk; also one byte short (OpenImageIO's own writers miss it).
        noise = [[(x * 7919 + y * 104729) * 31 % 65536 for x in range(40)] for y in range(30)]
        png(self.path("m.0009.png"), 40, 30, noise)
        for ext in ("png", "exr"):
            self.assertEqual(self.refine(last=9, out="full.%04d." + ext)[0], 0)
            size = os.path.getsize(self.path("full.0009." + ext))
            for most in (0, size // 2, size - 1):
                def limit():
                    signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
                    resource.setrlimit(resource.RLIMIT_FSIZE, (most, most))
                code, rec, _, _ = self.refine(last=9, out="o.%04d." + ext, preexec_fn=limit)  # checks: no temporary files
                self.assertEqual((code, rec["frames"], rec["skipped_frames"]), (1, [], [9]))
                self.assertIn("cannot write", rec["message"])
                self.assertEqual(glob.glob(self.path("o.*")), [])

    # ---- signals ----

    def test_sigterm(self):
        # At different moments of a frame: every published file is whole, nothing else is left.
        for name in ("matte", "rgb"):
            for f in range(1, 201):
                os.symlink("%s/all_%s.exr" % (self.scenes, name), self.path("%s.%04d.exr" % (name, f)))
        stopped = 0
        for k, sig in enumerate([signal.SIGTERM] * 6 + [signal.SIGINT, signal.SIGHUP]):
            out = self.path("t%d" % k)
            p = subprocess.Popen([TOOL, "--matte", self.path("matte.%04d.exr"), "--matte-channel", "R", "--plate",
                                  self.path("rgb.%04d.exr"), "--first", "1", "--last", "200", "--out", out + "/a.%04d.png",
                                  "--out-changes", out + "/b.%04d.png", "--set", "snap.enable=true", "--record",
                                  out + ".json"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                 universal_newlines=True, cwd="/")
            p.stdout.readline()
            time.sleep(0.05 + 0.013 * k)
            t0 = time.time()
            p.send_signal(sig)
            lines = p.stdout.read().splitlines()
            code = p.wait()
            self.assertLess(time.time() - t0, 5)
            p.stdout.close()
            self.assertEqual(code, 5)
            rec = json.loads(lines[-1])
            self.check_record(rec, 5)
            self.assertEqual(json.load(open(out + ".json")), rec)
            done = [f["frame"] for f in rec["frames"]]
            self.assertTrue(done and rec["skipped_frames"])
            self.assertEqual(sorted(os.listdir(out)), sorted("%s.%04d.png" % (n, f) for n in "ab" for f in done))
            for f in done[-2:]:
                self.assertEqual(read_png("%s/a.%04d.png" % (out, f))[0], 480)
            stopped += 1
        self.assertEqual(stopped, 8)

    def test_closed_stdout(self):
        p = subprocess.Popen([TOOL, "--matte", self.path("m.%04d.png"), "--out", self.path("o.%04d.png"), "--first", "9",
                              "--last", "12"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        p.stdout.close()
        self.assertEqual(p.wait(), 0)
        self.assertEqual(len(glob.glob(self.path("o.*"))), 4)

    # ---- help ----

    def test_help_and_version(self):
        code, lines, _ = self.run_tool("--help")
        text = "\n".join(lines)
        self.assertEqual(code, 0)
        _, rec, _, _ = self.refine()
        for name, value in rec["params"].items():
            m = re.search(r"^    %s +default (\S+)" % re.escape(name), text, re.M)
            self.assertTrue(m, name)
            self.assertEqual(json.loads(m.group(1)), value)  # the help's defaults are the ones used
        code, lines, _ = self.run_tool("--version")
        self.assertEqual(code, 0)
        self.assertRegex(lines[0], r"^matterefine-run \d+\.\d+\.\d+ \(\w+\), OpenImageIO 2\.5\.\d+$")


if __name__ == "__main__":
    unittest.main(argv=sys.argv[:1], warnings="ignore")
