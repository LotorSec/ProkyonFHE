"""Exercise separate clients and the real desktop in an isolated graphical session."""
from contextlib import contextmanager
import errno
import fcntl
import json
import os
from pathlib import Path
import pty
import re
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import termios
import time

desktop = Path(sys.argv[1]).absolute()
exe = str(desktop.with_name("prokyon"))
assert os.path.samefile(desktop, exe)
secret = b"example-only passphrase 1234"
protection_fields = ("deletionGuard", "autoSnapshots", "ninefoldSnapshots", "externalBackups")
# The test shell owns one controlling PTY, inherited by all its clients.
os.setsid()
master, slave = pty.openpty()
fcntl.ioctl(slave, termios.TIOCSCTTY, 0)
signal.signal(signal.SIGHUP, signal.SIG_IGN)



def run(*args, ok=True, terminal=True):
    p = subprocess.run([exe, *args, "--json"], env=env, cwd=home, capture_output=True, stdin=slave if terminal else subprocess.DEVNULL, timeout=30)
    assert secret not in p.stderr + p.stdout
    assert (p.returncode == 0) == ok, (args, p.returncode, p.stdout, p.stderr)
    response = json.loads(p.stdout if ok else p.stderr)
    assert response["ok"] == ok, (args, response)
    return response


def interactive(command, *, mismatch=False, cancel=False, before_input=None, lockdown=False):
    # A real controlling terminal, with no password passed through argv or env.
    pid = os.fork()
    if pid == 0:
        os.dup2(slave, 0)
        os.dup2(slave, 1)
        os.dup2(slave, 2)
        os.execve(exe, [exe, command, "--json"], env)
    output = b""
    deadline = time.monotonic() + 20

    def poll():
        remaining = deadline - time.monotonic()
        assert remaining > 0 and select.select([master], [], [], remaining)[0], "Prompt timed out"
        try:
            return os.read(master, 16384)
        except OSError as err:
            if err.errno != errno.EIO:
                raise
            return b""

    try:
        for index in range(2 if command == "create" else 1):
            marker = b"Confirm passphrase" if index else b"assphrase:"
            while marker not in output:
                chunk = poll()
                assert chunk, "Missing private prompt"
                output += chunk
            assert not termios.tcgetattr(master)[3] & termios.ECHO
            if cancel:
                os.kill(pid, signal.SIGINT)
                break
            if lockdown:
                settings_click("emergencyLock")
                break  # The desktop must end the open prompt without input.
            if not index and before_input:
                before_input()
            os.write(master, (b"incorrect confirmation" if mismatch and index else secret) + b"\n")
        while b'"ok":' not in output:
            output += poll()
        assert secret not in output and b"incorrect confirmation" not in output
        assert termios.tcgetattr(master)[3] & termios.ECHO
        status = os.waitpid(pid, 0)[1]
        pid = 0
        assert (status == 0) == (not (cancel or mismatch or before_input or lockdown)), "Wrong exit status after private prompt"
    finally:
        if pid:
            os.kill(pid, signal.SIGKILL)
            os.waitpid(pid, 0)


@contextmanager
def temporary_desktop():
    root = Path(tempfile.mkdtemp(prefix="prokyon-terminal-"))
    try:
        yield root
    finally:
        # Leave the fixture intact if a mount cannot be closed, even on test failure.
        for view in (root / "run").glob("Prokyon-*"):
            if view.is_mount():
                subprocess.run(["/usr/bin/fusermount3", "-u", str(view)], check=True, timeout=10)
                if view.is_mount():
                    raise RuntimeError("Temporary vault is still mounted")
        # Snapshot directories are intentionally read-only. Only directories
        # need write access to remove the disposable contents.
        recovery = root / "home" / ".prokyon-recovery"
        if recovery.is_dir():
            for _, _, _, fd in os.fwalk(recovery, follow_symlinks=False):
                os.fchmod(fd, 0o700)
        shutil.rmtree(root)


with temporary_desktop() as root:
    home, runtime = root / "home", root / "run"
    home.mkdir(mode=0o700)
    runtime.mkdir(mode=0o700)
    env = dict(os.environ, HOME=str(home), XDG_RUNTIME_DIR=str(runtime), CUDA_VISIBLE_DEVICES="",
               XDG_CONFIG_HOME=str(home / ".config"), XDG_CACHE_HOME=str(home / ".cache"),
               QT_QPA_PLATFORM="offscreen", QT_QPA_PLATFORMTHEME="generic", QT_QUICK_BACKEND="software")
    for key in list(env):
        if key.startswith("OMARCHY_LOOK_") or key == "HYPRLAND_INSTANCE_SIGNATURE":
            del env[key]
    help_text = subprocess.check_output([exe, "--help"], env=env)
    assert b"Usage: prokyon COMMAND" in help_text and b"prokyon-personal " not in help_text
    assert b"files enter" in help_text and b"ninefold" in help_text
    assert all(cmd in help_text for cmd in (b"protection", b"history", b"snapshot", b"recover VERSION_ID"))
    assert all(cmd in help_text for cmd in (b"select folder PATH", b"copy-folder PATH", b"forget-folder FOLDER_ID"))
    assert b"copy --vault-only FILE" in help_text and b"copy-folder --vault-only PATH" in help_text
    assert all(cmd in help_text for cmd in (b"lock-file PATH", b"lock-file --post-quantum PATH", b"lock-file --age PATH"))
    assert run("status")["openViews"] == 0
    run("label", "--pin", ok=False)
    run("select", "folder-" + "F" * 64, ok=False)
    run("forget-folder", "folder-" + "a" * 63, ok=False)
    run("forget-folder", "home", ok=False)
    run("unlock", "argument-not-allowed", ok=False)
    run("unlock", ok=False, terminal=False)
    assert not (runtime / "prokyon-personal.sock").exists()
    def start(program, *arguments):
        socket = runtime / "prokyon-personal.sock"
        old = socket.stat().st_ctime_ns if socket.exists() else 0
        app = subprocess.Popen([program, *(arguments or ("open",))], cwd=home, env=env, stderr=subprocess.PIPE, stdout=subprocess.PIPE)
        limit = time.monotonic() + 10
        while not socket.exists() or socket.stat().st_ctime_ns == old:
            assert app.poll() is None and time.monotonic() < limit, "No terminal listener"
            time.sleep(0.05)
        return app

    # Production process and short name, without any test hooks.
    screen = start(desktop)
    try:
        summary = run("status")
        assert not summary["paired"] and "target" not in summary and "drive" not in summary
        assert summary["lockState"] == "locked" and "lockRetry" not in summary
        assert all(field not in summary for field in protection_fields)
        assert "prokyon connect" in run("history", ok=False)["error"]
        assert "prokyon connect" in run("snapshot", ok=False)["error"]
        run("vaults", ok=False)
        run("files", "folder", ".", ok=False)
        run("select", "folder", ".", ok=False)
        for flags in ((), ("--vault-only",)):
            assert "prokyon connect" in run("copy", *flags, "test.txt", ok=False)["error"]
        run("copy-folder", ".", ok=False)
        for flags in ((), ("--post-quantum",), ("--age",)):
            assert "prokyon connect" in run("lock-file", *flags, "test.txt", ok=False)["error"]
        run("unlock-file", "test.age", ok=False)
        run("unlock-file", "test.pqk", ok=False)
        run("forget-folder", "folder-" + "a" * 64, ok=False)
        run("theme", "dark", ok=False)
        run("connect", terminal=False, ok=False)
        candidate = home / "a file with spaces.txt"
        candidate.write_bytes(b"untouched")
        subprocess.run([desktop, "protect", candidate], env=env, timeout=10, check=True)
        assert candidate.read_bytes() == b"untouched"
        assert not candidate.with_suffix(".txt.age").exists() and not candidate.with_suffix(".txt.pqk").exists()
        assert not run("status")["paired"]
        assert run("lock")["openViews"] == 0
    finally:
        screen.terminate()
        screen.wait(timeout=8)
    standalone = run("status")  # after a stale socket
    assert not standalone["paired"] and standalone["lockState"] == "locked"
    if len(sys.argv) == 2:
        sys.exit(0)
    # Same GUI sources plus test-only Qt mouse events in an uninstalled executable.
    exe = str(Path(sys.argv[2]).absolute())
    def pair(allow=True):
        (home / ".test-click").write_text("approveTerminal" if allow else "denyTerminal")
        result = run("connect", ok=allow)
        assert result.get("paired", False) == allow

    if sys.argv[3:] == ["--cold-start"]:
        # Run inside the disposable PID namespace in terminal_cold_start.sh.
        # The desktop is launched detached by the real connect client.
        pair()
        assert run("status")["paired"]
        assert run("lock")["openViews"] == 0
        pair()
        run("quit")
        deadline = time.monotonic() + 6
        while (runtime / "prokyon-personal.sock").exists():
            assert time.monotonic() < deadline
            time.sleep(0.05)
        print("PASS cold desktop start, approval, lock, reconnect and quit")
        sys.exit(0)

    def settings_click(button):
        marker = home / ".test-click"
        marker.write_text(button)
        deadline = time.monotonic() + 5
        while marker.exists():
            assert time.monotonic() < deadline, button
            time.sleep(0.02)

    screen = start(exe)
    try:
        assert run("status")["ok"]
        pair(False)
        run("vaults", ok=False)
        pair()
        settings_click("emergencyLock")
        status = run("status")
        assert status["lockdown"] and not status["paired"]
        assert "target" not in status and "drive" not in status
        assert run("open")["lockdown"]
        assert run("lock")["openViews"] == 0
        for command in (("connect",), ("create",), ("vaults",), ("files",), ("quit",)):
            assert "lockdown" in run(*command, ok=False)["error"]
        review = subprocess.run([exe, "protect", candidate], env=env, capture_output=True, timeout=10)
        assert review.returncode != 0 and candidate.read_bytes() == b"untouched"
        settings_click("resumeAccess")
        assert not run("status")["paired"]
        run("vaults", ok=False)

        # An unapproved prompt that was visible before lockdown must also end.
        (home / ".test-click").write_text("emergencyDuringPairing")
        run("connect", ok=False)
        assert run("status")["lockdown"]
        settings_click("resumeAccess")
        pair()
        if run("status")["canCreate"]:
            interactive("create", lockdown=True)
            assert run("status")["lockdown"]
            settings_click("resumeAccess")
            pair()
            assert run("status")["canCreate"]
        if sys.argv[3:] == ["--lockdown"]:
            run("quit")
            assert screen.wait(timeout=6) == 0
            logs = b"".join(screen.communicate())
            assert b"qrc:/" not in logs and b"QMetaObject::invokeMethod" not in logs, logs
            print("PASS emergency lockdown, pending approvals, revoked access and desktop resume")
            sys.exit(0)
        run("vaults", terminal=False, ok=False)
        assert not run("disconnect")["paired"]
        run("activity", ok=False)
        pair()
        assert (runtime / "prokyon-personal.sock").stat().st_mode & 0o777 == 0o600
        assert run("status")["canCreate"]
        # Paired requests may ask the desktop to open a prompt, never
        # supply a single-file password or confirm a deletion in the shell.
        pq_available = False
        if os.environ.get("FILE_HELPER"):
            source = home / "standalone.txt"
            source.write_bytes(b"only synthetic files")
            for flags in ((), ("--post-quantum",), ("--age",)):
                run("lock-file", *flags, source.name, "extra", ok=False)
            for flag in ("--post-quantum", "--age"):
                run("lock-file", flag, ok=False)
                run("unlock-file", flag, source.name, ok=False)
            run("lock-file", "--post-quantum", "--age", source.name, ok=False)

            def request_review(*args, prompt=False):
                response = run(*args)
                assert response["reviewRequested"] and "verified" not in response
                # The isolated bus has no portal to keep a PQ key chooser open.
                if prompt:
                    assert run("status")["busy"]
                assert run("lock")["openViews"] == 0
                assert not run("status")["paired"]
                pair()

            # A conflicting .pqk must stop the default request, even when
            # a new .age would be possible. Only --age may choose that path.
            archive = home / "standalone.txt.pqk"
            archive.write_bytes(b"existing archive")
            error = run("lock-file", source.name, ok=False)["error"]
            assert run("lock-file", "--post-quantum", source.name, ok=False)["error"] == error
            pq_available = "Post-quantum file support is unavailable" not in error
            if os.environ.get("PROKYON_TEST_UNIFIED_BRIDGE") == "1":
                assert pq_available
            request_review("lock-file", "--age", source.name, prompt=True)
            legacy = home / "legacy.age"
            legacy.write_bytes(b"existing legacy copy")
            request_review("unlock-file", legacy.name, prompt=True)
            assert legacy.read_bytes() == b"existing legacy copy" and not (home / "legacy").exists()
            if pq_available:
                request_review("unlock-file", archive.name)
                assert not (home / "Restored standalone.txt").exists()
            else:
                assert run("unlock-file", archive.name, ok=False)["error"] == error
            assert archive.read_bytes() == b"existing archive"
            archive.unlink()
            for flags in ((), ("--post-quantum",)):
                if pq_available:
                    request_review("lock-file", *flags, source.name)
                else:
                    assert run("lock-file", *flags, source.name, ok=False)["error"] == error
            assert source.read_bytes() == b"only synthetic files"
            assert not (home / "standalone.txt.age").exists() and not archive.exists()
            run("unlock-file", source.name, ok=False)
            run("show", "drive")
        # A separate parent process does not inherit the approval even on
        # the same foreground terminal.
        other = subprocess.run([sys.executable, "-c",
                                "import subprocess,sys; sys.exit(subprocess.call([sys.argv[1],'vaults']))",
                                exe], env=env, stdin=slave, capture_output=True, timeout=10)
        assert other.returncode == 1 and b"prokyon connect" in other.stderr
        assert run("open")["view"] == "drive"
        assert not run("vaults")["scanning"]
        assert run("show", "workspace")["view"] == "workspace"
        settings = run("show", "settings")
        assert settings["view"] == "settings" and not settings["activityVisible"]
        assert settings["activityPreference"] and settings["appearanceSaved"]
        settings_click("settingsHelp")
        settings_click("closeHelp")  # Only handled when the help sheet opened.
        settings_click("settingsDisconnect")
        assert not run("status")["paired"]
        run("activity", ok=False)
        pair()
        assert run("motion", "reduced")["motion"] == "reduced"
        run("motion", "invalid", ok=False)
        assert run("motion", "normal")["motion"] == "normal"
        assert run("theme", "dark")["theme"] == "dark"
        assert run("sidebar", "collapse")["sidebar"] == "collapsed"
        assert not run("activity", "hide")["activityVisible"]
        assert run("select", "home")["view"] == "drive"
        run("snapshot", ok=False)  # No vault yet.
        run("select", "0", ok=False)
        run("copy", "fixture.txt", ok=False)
        run("copy", "--vault-only", "fixture.txt", ok=False)
        interactive("create", mismatch=True)
        interactive("create", cancel=True)
        assert run("status")["canCreate"]
        interactive("create")
        assert run("status")["canUnlock"]
        assert run("label", "Home library", "Personal", "--pin")["view"] == "vaults"
        entry = run("vaults")["vaults"][0]
        assert entry["pinned"] and entry["name"] == "Home library" and entry["status"] == "locked"
        interactive("unlock")
        assert run("status")["vaultState"] == "open"
        run("snapshot", ok=False)  # Copies require a locked vault.
        run("quit", ok=False)
        run("select", "home", ok=False)
        source = home / "fixture.txt"
        source.write_bytes(b"private copy fixture")
        run("copy", "--vault-only", ok=False)
        run("copy", "--vault-only", source.name, "extra", ok=False)
        run("copy", "--age", source.name, ok=False)
        if pq_available:
            request_review("copy", "./fixture.txt")
            interactive("unlock")
        else:
            assert "Post-quantum file support is unavailable" in run("copy", source.name, ok=False)["error"]
        for name in ("file.pqkey", "private.identity"):
            credential = home / name
            credential.write_bytes(b"synthetic credential")
            run("copy", name, ok=False)
            run("copy", "--vault-only", name, ok=False)
        assert not run("files", "vault")["rows"]
        assert source.read_bytes() == b"private copy fixture"
        assert not (home / "fixture.txt.pqk").exists()
        assert run("copy", "--vault-only", "./fixture.txt")["verified"]
        run("copy", "--vault-only", source.name, ok=False)
        row = run("files", "vault")["rows"][0]
        assert row["status"] == "inside" and "stamp" not in row
        for folder in (".", "./", "../home/", str(home)):
            assert run("files", "folder", folder)["rows"][0]["status"] == "outside"
        assert run("lock")["openViews"] == 0
        run("files", ok=False)
        assert not run("status")["paired"]
        pair()
        assert run("show", "protection")["view"] == "protection"
        summary = run("status")
        assert summary["canUnlock"] and all(summary[field] is False for field in protection_fields)
        assert run("history")["history"] == []
        assert run("snapshot")["verified"]
        version, = run("history")["history"]
        assert re.fullmatch(r"v1-\d{8}-\d{6}-\d{3}Z-[a-f0-9]{32}", version["id"])
        assert version["when"] and version["vault"] == summary["target"].split(":")[-1][:10]
        assert version["external"] is False and version["ninefold"] is False
        assert "path" not in version and "key" not in version and str(home) not in json.dumps(version)
        # Neither malformed input nor an absent version should open a chooser.
        run("recover", ok=False)
        run("recover", version["id"][:-1], ok=False)
        run("recover", version["id"], "extra", ok=False)
        absent = version["id"][:-1] + ("0" if version["id"][-1] != "0" else "1")
        run("recover", absent, ok=False)
        assert not run("status")["busy"]
        assert run("history")["history"] == [version]
        assert run("show", "drive")["view"] == "drive"
        assert run("check")["fheSelfCheckPassed"]
        jobs = desktop.parent
        if not (jobs / "linear.prokyon").is_file():
            jobs = jobs.parent / "share/prokyon-personal"
        (home / "job.prokyon").write_bytes((jobs / "linear.prokyon").read_bytes())
        (home / "choices.prokyon").write_bytes((jobs / "selection.prokyon").read_bytes())
        run("run", "linear", "./job.prokyon", ok=False)
        assert run("compute", "on")["compute"]
        run("run", "linear", "example", "cpu", ok=False)
        assert run("run", "linear", str(home / "job.prokyon"), "cpu")["result"]["verified"]
        assert run("run", "linear", "./job.prokyon", "cpu")["result"]["verified"]
        assert not run("status")["linearGpu"]
        assert "GPU" in run("run", "linear", "./job.prokyon", "gpu", ok=False)["error"]
        assert run("ninefold", "on")["ninefold"]
        run("run", "selection", "example", "cpu", ok=False)
        selection = run("run", "selection", "./choices.prokyon", "cpu")["result"]
        assert selection["verified"] and selection["stores"] == 9
        assert not run("compute", "off")["compute"]
        assert run("unlabel")["view"] == "vaults"
        assert run("vaults")["vaults"][0]["name"] == ""
        assert "fixture.txt" not in json.dumps(run("activity"))
        # A newly selected vault must not receive a passphrase for an earlier one.
        # Swap two *locked*, disposable fixture directories during the prompt.
        original = home / ".prokyon-vault"
        alternate = home / ".fixture"
        original.rename(alternate)
        run("refresh")
        interactive("create")

        def change_location():
            original.rename(home / ".second")
            alternate.rename(original)
            run("refresh")

        interactive("unlock", before_input=change_location)
        assert run("status")["canUnlock"]

        # Preview and selection are separate. Two new folders, even with
        # identical names, must never share a create prompt.
        first, second = home / "My files", home / "other" / "My files"
        first.mkdir()
        second.mkdir(parents=True)
        (first / "notes.txt").write_bytes(b"folder fixture")
        (first / ".hidden").write_bytes(b"hidden fixture")
        assert not run("files", "folder", first.name)["inVault"]
        assert run("status")["target"].startswith("home:")
        run("select", "folder", "/", ok=False)
        run("select", "folder", "missing folder", ok=False)
        assert run("select", "folder", first.name)["drive"] == str(first)
        interactive("create", before_input=lambda: run("select", "folder", str(second)))
        assert not any((p / ".prokyon-vault").exists() for p in (first, second))

        def replace_empty_folder():
            second.rename(second.with_name("previous"))
            second.mkdir()
            assert run("select", "folder", str(second))["canCreate"]

        interactive("create", before_input=replace_empty_folder)
        assert not (second / ".prokyon-vault").exists()
        assert run("select", "folder", first.name)["canCreate"]
        interactive("create")
        entry = next(row for row in run("vaults")["vaults"] if row.get("folder") == str(first))
        folder_id = entry["id"]
        assert entry["selected"] and entry["remembered"] and re.fullmatch(r"folder-[a-f0-9]{64}", folder_id)
        assert run("select", "home")["target"].startswith("home:")
        assert run("select", folder_id)["canUnlock"]
        assert run("history")["history"] == []  # The desktop version belongs to a different vault.
        assert run("status")["unlockAttemptsRemaining"] == 5
        run("copy-folder", first.name, ok=False)
        interactive("unlock")
        run("forget-folder", folder_id, ok=False)
        run("select", "folder", str(second), ok=False)
        (second / "alias").symlink_to(first / "notes.txt")
        run("copy-folder", "--vault-only", ok=False)
        run("copy-folder", "--vault-only", str(second), ok=False)
        review = run("copy-folder", first.name)
        assert review["reviewRequested"] and "verified" not in review
        assert run("lock")["openViews"] == 0
        pair()
        interactive("unlock")
        assert not run("files", "vault")["rows"]
        assert run("copy-folder", "--vault-only", first.name)["verified"]
        run("copy-folder", "--vault-only", first.name, ok=False)
        assert run("lock")["openViews"] == 0
        summary = run("status")
        assert not summary["paired"] and "drive" not in summary and "target" not in summary
        assert all(field not in summary for field in protection_fields)
        assert "prokyon connect" in run("history", ok=False)["error"]
        assert str(first) not in json.dumps(summary)
        run("vaults", ok=False)
        pair()
        # Confirm the decrypted contents survive a real unmount and reopen.
        interactive("unlock")
        view, = [path for path in runtime.glob("Prokyon-*") if path.is_mount()]
        copied = view / first.name
        assert (copied / "notes.txt").read_bytes() == b"folder fixture"
        assert (copied / ".hidden").read_bytes() == b"hidden fixture"
        assert not (copied / ".prokyon-vault").exists()
        assert run("status")["lockState"] == "open"
        # A held-open file makes the lock fail without forcing the unmount.
        with (copied / "notes.txt").open("rb"):
            reply = run("lock", ok=False)
            assert reply["lockState"] == "busy" and reply["openViews"] == 1
            assert not reply["paired"] and "retrying" not in reply
            summary = run("status")
            assert summary["lockState"] == "busy" and "lockRetry" not in summary
            reply = run("lock", "retry", ok=False)
            assert reply["lockState"] == "busy" and reply["retrying"] and not reply["paired"]
            run("lock", "cancel", ok=False)  # Cancel needs approval.
            pair()
            assert run("status")["lockRetry"]
            reply = run("lock", "cancel")
            assert not reply["lockRetry"] and reply["lockState"] == "busy"
        time.sleep(6)  # Past the 5 s retry interval: cancel must leave it open.
        summary = run("status")
        assert summary["lockState"] == "busy" and not summary["lockRetry"] and view.is_mount()
        with (copied / "notes.txt").open("rb"):
            assert run("lock", "retry", ok=False)["retrying"]
        limit = time.monotonic() + 15
        while run("status")["lockState"] != "locked":
            assert time.monotonic() < limit, "Lock retry did not finish"
            time.sleep(0.5)
        assert not view.is_mount()
        pair()
        assert not run("status")["lockRetry"]
        assert run("lock")["openViews"] == 0
        pair()
        run("select", "home")
        moved = home / "disconnected"
        first.rename(moved)
        run("select", folder_id, ok=False)
        first.mkdir()
        run("select", folder_id, ok=False)  # empty replacement at the saved path
        assert run("status")["target"].startswith("home:")
        first.rmdir()
        moved.rename(first)
        assert run("select", folder_id)["canUnlock"]
        run("forget-folder", folder_id)
        assert not any(row["id"] == folder_id for row in run("vaults")["vaults"])
        run("select", folder_id, ok=False)
        assert (first / ".prokyon-vault" / "gocryptfs.conf").is_file()
        assert (first / "notes.txt").read_bytes() == b"folder fixture"
        assert (first / ".hidden").read_bytes() == b"hidden fixture"
        run("quit")
        assert screen.wait(timeout=6) == 0
        assert not (runtime / "prokyon-personal.sock").exists()
        logs = b"".join(screen.communicate())
        assert secret not in logs and b"fixture.txt" not in logs
        assert b"QMetaObject::invokeMethod" not in logs and b"qrc:/" not in logs, logs

        # Cold launch with existing vault state. Wait for a real, visible
        # review and dismiss it without granting permission to make a copy.
        marker = home / ".test-click"
        marker.write_text("closeReview")
        screen = start(exe, "protect", candidate)
        deadline = time.monotonic() + 12
        while marker.exists():
            assert time.monotonic() < deadline and screen.poll() is None, "No review on startup"
            time.sleep(.05)
        assert candidate.read_bytes() == b"untouched"
        assert not candidate.with_suffix(".txt.age").exists() and not candidate.with_suffix(".txt.pqk").exists()
        screen.terminate()
        screen.wait(timeout=8)

        # An already suspended terminal stays suspended when the real
        # desktop starts. Status and emergency locking must still work.
        guard = home / ".config" / "prokyon-personal" / "terminal-guard.json"
        guard.write_text(json.dumps({"version": 1, "entries": [{"key": "c" * 64, "failures": 5}]}))
        guard.chmod(0o600)
        exe = str(desktop.with_name("prokyon"))
        screen = start(desktop)
        assert not run("status")["paired"]
        assert "suspended" in run("connect", ok=False)["error"]
        run("vaults", ok=False)
        run("unlock", ok=False)
        assert run("lock")["openViews"] == 0
        assert "suspended" in run("connect", ok=False)["error"]
        screen.terminate()
        screen.wait(timeout=8)
    finally:
        if screen.poll() is None:
            try:
                run("lock")
            finally:
                screen.terminate()
                screen.wait(timeout=10)
