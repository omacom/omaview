"""The command line as an agent uses it: the built binary, no display."""

import json
import os
import struct
import subprocess
import tempfile
import unittest

OMAVIEW = os.environ.get("OMAVIEW", "build/omaview")


def run(*arguments, home):
    environment = {
        key: value
        for key, value in os.environ.items()
        if key not in ("WAYLAND_DISPLAY", "DISPLAY", "QT_QPA_PLATFORM")
    }
    environment.update(HOME=home, XDG_STATE_HOME=os.path.join(home, "state"), LANG="da_DK.UTF-8")
    return subprocess.run([OMAVIEW, *arguments], capture_output=True, text=True, env=environment, timeout=120)


class CommandLineTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.home = cls.directory.name
        cls.clip = os.path.join(cls.home, "clip.mkv")
        with open(os.path.join(cls.home, "chapters.txt"), "w") as chapters:
            chapters.write(";FFMETADATA1\ntitle=Test Clip\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=0\nEND=1500\n"
                           "title=First\n[CHAPTER]\nTIMEBASE=1/1000\nSTART=1500\nEND=3000\ntitle=Second\n")
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=25:duration=3",
                        "-f", "lavfi", "-i", "sine=duration=3", "-i", os.path.join(cls.home, "chapters.txt"),
                        "-map", "0:v", "-map", "1:a", "-map_metadata", "2", "-map_chapters", "2",
                        "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "aac", "-metadata:s:a:0", "language=eng",
                        cls.clip], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def test_help_needs_no_display(self):
        result = run("--help", home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("info <file>", result.stdout)

    def test_info_as_json(self):
        result = run("info", self.clip, "--json", home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        info = json.loads(result.stdout)
        self.assertAlmostEqual(info["duration"], 3.0, delta=0.1)
        self.assertEqual(info["title"], "Test Clip")
        self.assertEqual([s["type"] for s in info["streams"]], ["video", "audio"])
        self.assertEqual(info["streams"][0]["width"], 320)
        self.assertEqual(info["streams"][1]["language"], "eng")
        self.assertEqual([c["title"] for c in info["chapters"]], ["First", "Second"])
        self.assertIsNone(info["resume"])

    def test_info_as_text(self):
        result = run("info", self.clip, home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Chapter   0:00:01.500  Second", result.stdout)

    def test_frame(self):
        out = os.path.join(self.home, "still.png")
        result = run("frame", self.clip, "--at", "0:01.5", "-o", out, "--json", home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        answer = json.loads(result.stdout)
        self.assertEqual((answer["width"], answer["height"]), (320, 180))
        self.assertEqual(answer["at"], 1.5)
        with open(out, "rb") as png:
            self.assertEqual(png.read(8), b"\x89PNG\r\n\x1a\n")

    def test_info_of_a_picture(self):
        picture = os.path.join(self.home, "still.png")
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=64x48", "-frames:v", "1",
                        picture], check=True)
        result = run("info", picture, "--json", home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        info = json.loads(result.stdout)
        self.assertEqual((info["type"], info["format"], info["width"], info["height"]), ("picture", "PNG", 64, 48))
        self.assertFalse(info["animated"])
        result = run("info", picture, home=self.home)
        self.assertIn("Size      64x48", result.stdout)
        # A picture has no frames to take.
        result = run("frame", picture, "-o", os.path.join(self.home, "x.png"), home=self.home)
        self.assertEqual(result.returncode, 1)
        self.assertIn("is a picture", result.stderr)

    def test_info_of_a_heic_picture(self):
        def box(btype, data):
            return struct.pack(">I", 8 + len(data)) + btype + data

        def fullbox(btype, ver, flags, data):
            return box(btype, struct.pack(">I", (ver << 24) | flags) + data)

        def find_box(buf, target, start=0, end=None):
            end = len(buf) if end is None else end
            pos = start
            while pos + 8 <= end:
                sz = struct.unpack(">I", buf[pos:pos + 4])[0]
                if sz < 8 or pos + sz > end:
                    break
                if buf[pos + 4:pos + 8] == target:
                    return buf[pos + 8:pos + sz], buf[pos:pos + sz]
                pos += sz
            raise AssertionError(f"missing {target}")

        def encode_tile(color, w, h, name):
            mp4 = os.path.join(self.home, name + ".mp4")
            subprocess.run([
                "ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", f"color=c={color}:s={w}x{h}:d=0.04",
                "-frames:v", "1", "-c:v", "libx265", "-pix_fmt", "yuv420p", "-x265-params", "log-level=error", mp4
            ], check=True)
            with open(mp4, "rb") as f:
                raw = f.read()
            moov, _ = find_box(raw, b"moov")
            trak, _ = find_box(moov, b"trak")
            mdia, _ = find_box(trak, b"mdia")
            minf, _ = find_box(mdia, b"minf")
            stbl, _ = find_box(minf, b"stbl")
            stsd, _ = find_box(stbl, b"stsd")
            entry_sz = struct.unpack(">I", stsd[8:12])[0]
            _, hvcc = find_box(stsd, b"hvcC", 8 + 86, 8 + entry_sz)
            stsz, _ = find_box(stbl, b"stsz")
            ssz = struct.unpack(">I", stsz[4:8])[0] or struct.unpack(">I", stsz[12:16])[0]
            stco, _ = find_box(stbl, b"stco")
            soff = struct.unpack(">I", stco[8:12])[0]
            return hvcc, raw[soff:soff + ssz]

        thumb = encode_tile("gray", 32, 24, "cli_thumb")
        tiles = [encode_tile(c, 64, 64, f"cli_t{i}") for i, c in enumerate(["red", "green", "blue", "yellow"])]
        ftyp = box(b"ftyp", b"heic" + struct.pack(">I", 0) + b"mif1heic")
        hdlr = fullbox(b"hdlr", 0, 0, struct.pack(">I", 0) + b"pict" + b"\0" * 13)
        pitm = fullbox(b"pitm", 0, 0, struct.pack(">H", 6))
        infe = b"".join(fullbox(b"infe", 2, 1, struct.pack(">HH", i, 0) + b"hvc1\0") for i in range(1, 6))
        infe += fullbox(b"infe", 2, 0, struct.pack(">HH", 6, 0) + b"grid\0")
        iinf = fullbox(b"iinf", 0, 0, struct.pack(">H", 6) + infe)
        iref = fullbox(b"iref", 0, 0, box(b"thmb", struct.pack(">HHH", 1, 1, 6))
                       + box(b"dimg", struct.pack(">HHHHHH", 6, 4, 2, 3, 4, 5)))
        ipco = box(b"ipco", b"".join([
            thumb[0], fullbox(b"ispe", 0, 0, struct.pack(">II", 32, 24)),
            *[t[0] for t in tiles],
            fullbox(b"ispe", 0, 0, struct.pack(">II", 64, 64)),
            fullbox(b"ispe", 0, 0, struct.pack(">II", 120, 100)),
            box(b"irot", b"\x01"),
        ]))
        ipma_entries = [
            struct.pack(">HBBB", 1, 2, 0x81, 0x02),
            struct.pack(">HBBB", 2, 2, 0x83, 0x07),
            struct.pack(">HBBB", 3, 2, 0x84, 0x07),
            struct.pack(">HBBB", 4, 2, 0x85, 0x07),
            struct.pack(">HBBB", 5, 2, 0x86, 0x07),
            struct.pack(">HBBB", 6, 2, 0x08, 0x89),
        ]
        iprp = box(b"iprp", ipco + fullbox(b"ipma", 0, 0, struct.pack(">I", 6) + b"".join(ipma_entries)))
        grid = struct.pack(">BBBBHH", 0, 0, 1, 1, 120, 100)
        idat = box(b"idat", grid)
        items = [(1, 0, thumb[1]), *[(i + 2, 0, t[1]) for i, t in enumerate(tiles)], (6, 1, grid)]

        def assemble(mdat_off):
            body = struct.pack(">BBH", 0x44, 0x00, len(items))
            cur, chunks = mdat_off, []
            for iid, cm, data in items:
                off = 0 if cm == 1 else cur
                if cm == 0:
                    cur += len(data)
                    chunks.append(data)
                body += struct.pack(">HHHHII", iid, cm, 0, 1, off, len(data))
            meta = fullbox(b"meta", 0, 0, hdlr + pitm + iinf + iref + iprp + fullbox(b"iloc", 1, 0, body) + idat)
            return ftyp + meta + box(b"mdat", b"".join(chunks)), len(ftyp) + len(meta) + 8

        _, mdat_off = assemble(0)
        heic_bytes, _ = assemble(mdat_off)
        heic = os.path.join(self.home, "IMG_0001.HEIC")
        with open(heic, "wb") as f:
            f.write(heic_bytes)

        result = run("info", heic, "--json", home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        info = json.loads(result.stdout)
        self.assertEqual((info["type"], info["format"], info["width"], info["height"]), ("picture", "HEIF", 100, 120))
        self.assertFalse(info["animated"])
        result = run("info", heic, home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Format    HEIF", result.stdout)
        self.assertIn("Size      100x120", result.stdout)
        self.assertNotIn("QuickTime", result.stdout)
        result = run("frame", heic, "-o", os.path.join(self.home, "x.png"), home=self.home)
        self.assertEqual(result.returncode, 1)
        self.assertIn("is a picture", result.stderr)

    def test_errors_go_to_stderr_in_english(self):
        result = run("info", os.path.join(self.home, "missing.mkv"), home=self.home)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, "")
        self.assertIn("No such file", result.stderr)
        result = run("frame", self.clip, "--at", "soon", "-o", "x.png", home=self.home)
        self.assertEqual(result.returncode, 1)
        self.assertIn("Not a time", result.stderr)
        result = run("frame", self.clip, "--at", "nan", "-o", "x.png", home=self.home)
        self.assertEqual(result.returncode, 1)
        self.assertIn("Not a time", result.stderr)
        result = run("frame", self.clip, home=self.home)
        self.assertEqual(result.returncode, 1)
        self.assertIn("Usage", result.stderr)

    def test_skill_installs_and_links(self):
        os.makedirs(os.path.join(self.home, ".claude"), exist_ok=True)
        result = run("skill", "install", home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        skill = os.path.join(self.home, ".agents/skills/omaview/SKILL.md")
        with open(skill) as text:
            self.assertIn("name: omaview", text.read())
        link = os.path.join(self.home, ".claude/skills/omaview")
        self.assertTrue(os.path.islink(link))
        self.assertEqual(os.readlink(link), "../../.agents/skills/omaview")
        printed = run("skill", home=self.home)
        self.assertIn("omaview frame", printed.stdout)


if __name__ == "__main__":
    unittest.main()
