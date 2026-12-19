"""The command line as an agent uses it: the built binary, no display."""

import hashlib
import json
import os
import socket
import stat
import struct
import subprocess
import tempfile
import threading
import time
import unittest

OMAVIEW = os.environ.get("OMAVIEW", "build/omaview")
OFFSCREEN_SOCKET = f"p-{hashlib.sha256(b'p:offscreen').hexdigest()[:12]}.sock"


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
        self.assertIn("--reuse-window", result.stdout)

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


def gui_env(home, runtime_dir):
    environment = {
        key: value
        for key, value in os.environ.items()
        if key not in ("WAYLAND_DISPLAY", "DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE", "QT_QPA_PLATFORM")
    }
    environment.update(
        HOME=home,
        XDG_STATE_HOME=os.path.join(home, "state"),
        XDG_CACHE_HOME=os.path.join(home, "cache"),
        XDG_RUNTIME_DIR=runtime_dir,
        QT_QPA_PLATFORM="offscreen",
        LANG="en_US.UTF-8",
    )
    return environment


def wait_for(predicate, timeout=10.0, interval=0.02):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return True
        time.sleep(interval)
    return predicate()


def stop_process(process):
    if process is None or process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=5)


def recv_exact(conn, count):
    chunks = bytearray()
    while len(chunks) < count:
        chunk = conn.recv(count - len(chunks))
        if not chunk:
            raise EOFError("short read from peer")
        chunks.extend(chunk)
    return bytes(chunks)


class WindowReuseTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.work = cls.directory.name
        cls.dir1 = os.path.join(cls.work, "dir1")
        cls.dir2 = os.path.join(cls.work, "dir2")
        cls.sub = os.path.join(cls.dir2, "sub")
        os.makedirs(cls.dir1)
        os.makedirs(cls.sub)
        cls.pic_a = os.path.join(cls.dir1, "a.png")
        cls.pic_b = os.path.join(cls.dir2, "b.png")
        cls.pic_c = os.path.join(cls.dir2, "c.png")
        for path in (cls.pic_a, cls.pic_b, cls.pic_c):
            subprocess.run(
                ["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "color=c=blue:s=32x32", "-frames:v", "1", path],
                check=True,
            )

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def test_sender_framing_normalization_and_default_isolation(self):
        with tempfile.TemporaryDirectory() as runtime_dir, tempfile.TemporaryDirectory() as home:
            sock_dir = os.path.join(runtime_dir, "omaview")
            os.makedirs(sock_dir, mode=0o700)
            sock_path = os.path.join(sock_dir, OFFSCREEN_SOCKET)

            received = []
            stop_event = threading.Event()
            server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            server.bind(sock_path)
            os.chmod(sock_path, 0o700)
            server.listen(8)
            server.settimeout(0.1)

            def serve():
                while not stop_event.is_set():
                    try:
                        conn, _ = server.accept()
                    except socket.timeout:
                        continue
                    except OSError:
                        break
                    with conn:
                        conn.settimeout(2.0)
                        (length,) = struct.unpack(">I", recv_exact(conn, 4))
                        payload = json.loads(recv_exact(conn, length).decode("utf-8"))
                        received.append(payload)
                        conn.sendall(b"OK\n")

            thread = threading.Thread(target=serve, daemon=True)
            thread.start()
            default_proc = None
            try:
                env = gui_env(home, runtime_dir)

                cases = [
                    (["--reuse-window", "./sub/../b.png", "c.png"], [self.pic_b, self.pic_c]),
                    (["open", "--reuse-window", "c.png", "b.png"], [self.pic_c, self.pic_b]),
                    (["--reuse-window", "open", "b.png"], [self.pic_b]),
                    (
                        ["--reuse-window", "--", "--reuse-window", "open"],
                        [os.path.join(self.dir2, "--reuse-window"), os.path.join(self.dir2, "open")],
                    ),
                    (["--reuse-window"], []),
                ]
                for args, expected_files in cases:
                    result = subprocess.run(
                        [OMAVIEW, *args], cwd=self.dir2, env=env, capture_output=True, text=True, timeout=15
                    )
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(received[-1], {"v": 1, "files": expected_files})

                count_before = len(received)
                # Non-GUI commands never dispatch to the viewer socket.
                info_res = subprocess.run(
                    [OMAVIEW, "info", self.pic_a, "--json"], env=env, capture_output=True, text=True, timeout=15
                )
                self.assertEqual(info_res.returncode, 0, info_res.stderr)
                self.assertEqual(json.loads(info_res.stdout)["type"], "picture")
                help_res = subprocess.run(
                    [OMAVIEW, "--help"], env=env, capture_output=True, text=True, timeout=15
                )
                self.assertEqual(help_res.returncode, 0, help_res.stderr)
                self.assertEqual(len(received), count_before)

                # Default launch without --reuse-window opens a separate window and does not dispatch.
                default_proc = subprocess.Popen(
                    [OMAVIEW, self.pic_a], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
                )
                time.sleep(0.5)
                self.assertIsNone(default_proc.poll())
                self.assertEqual(len(received), count_before)
            finally:
                stop_process(default_proc)
                stop_event.set()
                server.close()
                thread.join(timeout=2)

    def test_two_process_reuse_separate_default_and_stale_recovery(self):
        with tempfile.TemporaryDirectory() as runtime_dir, tempfile.TemporaryDirectory() as home:
            env = gui_env(home, runtime_dir)
            sock_dir = os.path.join(runtime_dir, "omaview")
            sock_path = os.path.join(sock_dir, OFFSCREEN_SOCKET)

            proc1 = proc_default = proc4 = None
            try:
                proc1 = subprocess.Popen(
                    [OMAVIEW, "--reuse-window", "a.png"],
                    cwd=self.dir1,
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                self.assertTrue(wait_for(lambda: os.path.exists(sock_path), timeout=10.0))
                self.assertEqual(stat.S_IMODE(os.lstat(sock_dir).st_mode), 0o700)
                self.assertEqual(stat.S_IMODE(os.lstat(sock_path).st_mode), 0o700)

                # Second opt-in launch from another working directory dispatches and exits 0.
                proc2 = subprocess.run(
                    [OMAVIEW, "--reuse-window", "./sub/../b.png"],
                    cwd=self.dir2,
                    env=env,
                    capture_output=True,
                    text=True,
                    timeout=15,
                )
                self.assertEqual(proc2.returncode, 0, proc2.stderr)
                self.assertIsNone(proc1.poll())

                # Default launch stays a separate window.
                proc_default = subprocess.Popen(
                    [OMAVIEW, "c.png"],
                    cwd=self.dir2,
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                time.sleep(0.5)
                self.assertIsNone(proc_default.poll())
                stop_process(proc_default)
                proc_default = None

                # Simulate crash (SIGKILL) leaving a stale socket behind.
                proc1.kill()
                proc1.wait(timeout=5)
                proc1 = None
                self.assertTrue(os.path.exists(sock_path))
                stale_ino = os.lstat(sock_path).st_ino

                def new_socket_ready():
                    try:
                        return os.lstat(sock_path).st_ino != stale_ino
                    except FileNotFoundError:
                        return False

                # Next opt-in launch recovers the stale socket and serves later callers.
                proc4 = subprocess.Popen(
                    [OMAVIEW, "--reuse-window", "a.png"],
                    cwd=self.dir1,
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                self.assertTrue(wait_for(new_socket_ready, timeout=10.0))

                proc5 = subprocess.run(
                    [OMAVIEW, "--reuse-window", "b.png"],
                    cwd=self.dir2,
                    env=env,
                    capture_output=True,
                    text=True,
                    timeout=15,
                )
                self.assertEqual(proc5.returncode, 0, proc5.stderr)
                self.assertIsNone(proc4.poll())
            finally:
                stop_process(proc_default)
                stop_process(proc1)
                stop_process(proc4)

    def test_unresponsive_server_not_taken_over_and_concurrent_start(self):
        # Part 1: A live server that stalls must not block forever or be unlinked/taken over.
        with tempfile.TemporaryDirectory() as runtime_dir, tempfile.TemporaryDirectory() as home:
            sock_dir = os.path.join(runtime_dir, "omaview")
            os.makedirs(sock_dir, mode=0o700)
            sock_path = os.path.join(sock_dir, OFFSCREEN_SOCKET)

            server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            server.bind(sock_path)
            os.chmod(sock_path, 0o700)
            server.listen(4)
            server.settimeout(0.1)
            orig_ino = os.lstat(sock_path).st_ino

            accepted = threading.Event()
            stop_event = threading.Event()
            held = []

            def stall_server():
                while not stop_event.is_set():
                    try:
                        conn, _ = server.accept()
                    except socket.timeout:
                        continue
                    except OSError:
                        break
                    held.append(conn)
                    accepted.set()

            thread = threading.Thread(target=stall_server, daemon=True)
            thread.start()
            fallback_proc = None
            try:
                env = gui_env(home, runtime_dir)
                fallback_proc = subprocess.Popen(
                    [OMAVIEW, "--reuse-window", self.pic_a],
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                self.assertTrue(accepted.wait(timeout=5.0))
                # After the bounded dispatch timeout, fallback_proc opens its own window
                # without unlinking or stealing the live server's socket.
                time.sleep(3.2)
                self.assertIsNone(fallback_proc.poll())
                self.assertEqual(os.lstat(sock_path).st_ino, orig_ino)
            finally:
                stop_process(fallback_proc)
                stop_event.set()
                for conn in held:
                    conn.close()
                server.close()
                thread.join(timeout=2)

        # Part 2: Two simultaneous opt-in launches serialize cleanly: one stays primary, one dispatches.
        with tempfile.TemporaryDirectory() as runtime_dir, tempfile.TemporaryDirectory() as home:
            env = gui_env(home, runtime_dir)
            sock_path = os.path.join(runtime_dir, "omaview", OFFSCREEN_SOCKET)
            proc_a = proc_b = None
            try:
                proc_a = subprocess.Popen(
                    [OMAVIEW, "--reuse-window", self.pic_a],
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                proc_b = subprocess.Popen(
                    [OMAVIEW, "--reuse-window", self.pic_b],
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                self.assertTrue(wait_for(lambda: proc_a.poll() is not None or proc_b.poll() is not None, timeout=10.0))
                time.sleep(0.3)
                finished = [p for p in (proc_a, proc_b) if p.poll() is not None]
                running = [p for p in (proc_a, proc_b) if p.poll() is None]
                self.assertEqual(len(finished), 1)
                self.assertEqual(finished[0].returncode, 0)
                self.assertEqual(len(running), 1)
                self.assertTrue(os.path.exists(sock_path))

                # A third launch dispatches cleanly to the surviving primary.
                proc_c = subprocess.run(
                    [OMAVIEW, "--reuse-window", self.pic_c],
                    env=env,
                    capture_output=True,
                    text=True,
                    timeout=15,
                )
                self.assertEqual(proc_c.returncode, 0, proc_c.stderr)
                self.assertIsNone(running[0].poll())
            finally:
                stop_process(proc_a)
                stop_process(proc_b)


if __name__ == "__main__":
    unittest.main()
