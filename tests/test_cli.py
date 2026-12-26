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


def build_tiff(image_tags, photo_tags, gps_tags=None):
    """Minimal little-endian TIFF/EXIF structure for CLI picture tests."""
    gps_tags = gps_tags or []
    image = list(image_tags)
    image_count = len(image) + 1 + (1 if gps_tags else 0)
    image_at = 8
    photo_at = image_at + 2 + image_count * 12 + 4
    gps_at = photo_at + 2 + len(photo_tags) * 12 + 4
    data_at = gps_at + (2 + len(gps_tags) * 12 + 4 if gps_tags else 0)
    image.append((0x8769, 4, 1, struct.pack("<I", photo_at)))
    if gps_tags:
        image.append((0x8825, 4, 1, struct.pack("<I", gps_at)))
    out = bytearray(b"II*\x00" + struct.pack("<I", image_at))
    data = bytearray()
    ifds = [image, list(photo_tags)] + ([list(gps_tags)] if gps_tags else [])
    for ifd in ifds:
        out += struct.pack("<H", len(ifd))
        for tag, typ, count, value in ifd:
            out += struct.pack("<HHI", tag, typ, count)
            if len(value) <= 4:
                out += value + b"\x00" * (4 - len(value))
            else:
                out += struct.pack("<I", data_at + len(data))
                data += value
        out += struct.pack("<I", 0)
    return bytes(out + data)


def inject_exif(jpeg_bytes, tiff_bytes):
    payload = b"Exif\x00\x00" + tiff_bytes
    segment = b"\xFF\xE1" + struct.pack(">H", len(payload) + 2) + payload
    return jpeg_bytes[:2] + segment + jpeg_bytes[2:]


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
        # Without GPS, --map fails clearly.
        result = run("info", "--map", picture, home=self.home)
        self.assertEqual(result.returncode, 1)
        self.assertEqual(result.stdout, "")
        self.assertIn("no GPS", result.stderr)

    def test_info_expanded_exif_and_map(self):
        base_jpg = os.path.join(self.home, "base.jpg")
        gps_jpg = os.path.join(self.home, "gps.jpg")
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=64x48", "-frames:v", "1",
                        base_jpg], check=True)
        tiff = build_tiff(
            [
                (0x010F, 2, 6, b"Canon\x00"),
                (0x0110, 2, 13, b"Canon EOS R5\x00"),
                (0x0131, 2, 10, b"Darktable\x00"),
                (0x013B, 2, 9, b"Jane Doe\x00"),
                (0x8298, 2, 14, b"2026 Jane Doe\x00"),
            ],
            [
                (0x829A, 5, 1, struct.pack("<II", 1, 250)),
                (0x829D, 5, 1, struct.pack("<II", 28, 10)),
                (0x8827, 3, 1, struct.pack("<H", 400)),
                (0x9204, 10, 1, struct.pack("<ii", 2, 3)),
                (0x9207, 3, 1, struct.pack("<H", 5)),
                (0x9209, 3, 1, struct.pack("<H", 1)),
                (0xA001, 3, 1, struct.pack("<H", 1)),
                (0xA403, 3, 1, struct.pack("<H", 0)),
            ],
            [
                (0x0001, 2, 2, b"N\x00"),
                (0x0002, 5, 3, struct.pack("<IIIIII", 59, 1, 54, 1, 4993, 100)),
                (0x0003, 2, 2, b"E\x00"),
                (0x0004, 5, 3, struct.pack("<IIIIII", 10, 1, 45, 1, 808, 100)),
                (0x0005, 1, 1, b"\x00"),
                (0x0006, 5, 1, struct.pack("<II", 120, 1)),
            ],
        )
        with open(base_jpg, "rb") as src, open(gps_jpg, "wb") as dst:
            dst.write(inject_exif(src.read(), tiff))

        expected_url = "https://www.openstreetmap.org/?mlat=59.913869&mlon=10.752244#map=15/59.913869/10.752244"

        result = run("info", gps_jpg, home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Exposure bias  +0.7 EV", result.stdout)
        self.assertIn("Flash     Fired", result.stdout)
        self.assertIn("Metering  Pattern", result.stdout)
        self.assertIn("White balance  Auto", result.stdout)
        self.assertIn("Color space  sRGB", result.stdout)
        self.assertIn("Location  59.9139° N, 10.7522° E, 120 m", result.stdout)
        self.assertIn("Artist    Jane Doe", result.stdout)
        self.assertIn("Copyright  2026 Jane Doe", result.stdout)
        self.assertIn("Software  Darktable", result.stdout)

        result = run("info", gps_jpg, "--json", home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        info = json.loads(result.stdout)
        self.assertAlmostEqual(info["gps"]["latitude"], 59.91386944, places=5)
        self.assertAlmostEqual(info["gps"]["longitude"], 10.75224444, places=5)
        self.assertAlmostEqual(info["gps"]["altitude"], 120.0, places=5)
        self.assertEqual(info["mapUrl"], expected_url)
        self.assertEqual(info["flash"], True)
        self.assertAlmostEqual(info["exposureBias"], 2.0 / 3.0, places=5)
        self.assertEqual(info["meteringMode"], "Pattern")
        self.assertEqual(info["whiteBalance"], "Auto")
        self.assertEqual(info["colorSpace"], "sRGB")
        self.assertEqual(info["artist"], "Jane Doe")
        self.assertEqual(info["copyright"], "2026 Jane Doe")
        self.assertEqual(info["software"], "Darktable")

        result = run("info", "--map", gps_jpg, home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), expected_url)

        result = run("info", "--map", "--json", gps_jpg, home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        mapped = json.loads(result.stdout)
        self.assertEqual(mapped["mapUrl"], expected_url)
        self.assertAlmostEqual(mapped["gps"]["altitude"], 120.0, places=5)

        # Videos have no GPS location for --map.
        result = run("info", "--map", self.clip, home=self.home)
        self.assertEqual(result.returncode, 1)
        self.assertIn("no GPS", result.stderr)

        # --map is documented in info --help.
        result = run("info", "--help", home=self.home)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("--map", result.stdout)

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
