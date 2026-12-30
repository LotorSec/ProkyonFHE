"""Run the real main() offscreen and check Linux desktop portal prerequisites."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    shot = root / "startup.png"
    env = dict(os.environ, HOME=directory, XDG_RUNTIME_DIR=directory,
               XDG_CONFIG_HOME=directory, XDG_CACHE_HOME=directory,
               QT_QPA_PLATFORM="offscreen", QT_QPA_PLATFORMTHEME="generic",
               QT_QUICK_BACKEND="software", OMARCHY_LOOK_SCREENSHOT=str(shot),
               OMARCHY_LOOK_KEYS="", OMARCHY_LOOK_DELAY_MS="900")
    with subprocess.Popen([sys.argv[1]], env=env) as app:
        try:
            proc = Path("/proc") / str(app.pid)
            # The GUI must restrict core files while allowing a portal to
            # open its client's process root to identify the application.
            deadline = time.monotonic() + 5
            while app.poll() is None and time.monotonic() < deadline:
                if (proc / "coredump_filter").read_text().strip() == "00000000":
                    break
                time.sleep(0.02)
            else:
                raise RuntimeError("GUI did not apply its core filter")
            fd = os.open(proc / "root", os.O_DIRECTORY | os.O_PATH | os.O_CLOEXEC)
            os.close(fd)
            if app.wait(timeout=10) or not shot.read_bytes().startswith(b"\x89PNG\r\n\x1a\n"):
                raise RuntimeError("GUI did not complete a normal offscreen launch")
        finally:
            if app.poll() is None:
                app.kill()
