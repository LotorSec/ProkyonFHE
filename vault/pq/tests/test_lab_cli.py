"""Exercise diagnostics with mocks and a disposable stand-in interpreter."""

import os
import runpy
import select
import signal
import subprocess
import sys
from pathlib import Path
from unittest.mock import Mock

import pytest


source = Path(__file__).parents[1] / "linux/prokyon-pq"
launcher = runpy.run_path(str(source))
main = launcher["main"]
command = launcher["COMMAND"]
base_env = {"LANG": "C.UTF-8", "PATH": "/usr/bin:/bin"}
session = {
    "HOME": "/test/home",
    "XDG_RUNTIME_DIR": "/test/runtime",
    "DBUS_SESSION_BUS_ADDRESS": "unix:path=/test/bus",
}


@pytest.fixture
def child(monkeypatch):
    for key, value in {**session, "APP_SETTING": "unused"}.items():
        monkeypatch.setenv(key, value)
    calls = Mock()
    calls.start.return_value.wait.return_value = 0
    calls.execute.side_effect = SystemExit
    monkeypatch.setitem(main.__globals__, "prepare_exec", calls.prepare)
    monkeypatch.setattr(subprocess, "Popen", calls.start)
    monkeypatch.setattr(os, "execve", calls.execute)
    monkeypatch.setattr(sys.stdin, "isatty", lambda: False)
    return calls


@pytest.mark.parametrize(
    "args",
    [
        ["demo", "--rev"],
        ["demo", "--measure"],
        ["recovery", "--tp"],
        ["recovery", "--tpm", "--tpm"],
        ["recovery", "--help", "--tpm"],
        ["recovery", "--review"],
        ["recovery", "--receipt-parent"],
        ["recovery", "--receipt-parent="],
        ["recovery", "--receipt-parent", "--tpm"],
        ["check", "--measure"],
        ["desktop", "--review"],
    ],
)
def test_unrecognized_arguments_never_launch(child, args):
    assert main(args) == 2
    assert not child.mock_calls


def test_receipt_directory_value(child, tmp_path):
    parent = tmp_path / "receipt volume"
    option = "--receipt-parent=" + str(parent)
    assert main(["recovery", option]) == 2
    parent.touch()
    assert main(["recovery", option]) == 2
    assert not child.mock_calls
    parent.unlink()
    parent.mkdir()
    for values in (["--receipt-parent", str(parent)], [option]):
        with pytest.raises(SystemExit):
            main(["recovery", *values, "--measure", "--tpm"])
        child.prepare.assert_called_once_with(interactive=False)
        child.execute.assert_called_once_with(
            launcher["PYTHON"],
            [*command, "-m", "prokyon.recovery_drill", "--measure", "--tpm", option],
            {**base_env, **session},
        )
        child.reset_mock()
    assert not list(parent.iterdir())


@pytest.mark.parametrize(
    ("args", "module", "options"),
    [
        (["demo"], "prokyon.demo", []),
        (["demo", "--review"], "prokyon.demo", ["--review"]),
        (["demo", "-h"], "prokyon.demo", ["--help"]),
        (["recovery"], "prokyon.recovery_drill", []),
        (["recovery", "--measure"], "prokyon.recovery_drill", ["--measure"]),
        (["recovery", "--help"], "prokyon.recovery_drill", ["--help"]),
    ],
)
def test_no_session_environment_and_interactive_only_for_review(
    child, args, module, options
):
    with pytest.raises(SystemExit):
        main(args)
    child.prepare.assert_called_once_with(interactive=options == ["--review"])
    child.execute.assert_called_once_with(
        launcher["PYTHON"], [*command, "-m", module, *options], base_env
    )


@pytest.mark.parametrize("action", ["check", "desktop"])
def test_fixed_diagnostics(child, action):
    assert main([action]) == 0
    first, second = child.start.call_args_list
    assert first.args[0] == [*command, "-m", "prokyon.recovery_drill"]
    assert second.args[0][:-1] == [*command, "-c"]
    for call in (first, second):
        assert call.kwargs["close_fds"] is True
        assert call.kwargs["start_new_session"] is True
        assert call.kwargs["stdin"] == subprocess.DEVNULL
        assert call.kwargs["env"] == base_env


def test_diagnostic_launch_failure(child):
    child.execute.side_effect = OSError
    assert main(["recovery"]) == 1


# The relay must leave enough time for finally blocks to finish, including
# when a signal reaches only the launcher rather than the terminal group.
STAND_IN = """#!/usr/bin/python3 -I
import os, signal, stat, sys, time
from pathlib import Path

assert stat.S_ISFIFO(os.fstat(0).st_mode) == ("--review" in sys.argv)
try:
    os.fstat(111)
except OSError:
    pass
else:
    raise AssertionError("extra descriptor inherited")

def stop(signum, frame):
    raise SystemExit(128 + signum)

signal.signal(signal.SIGINT, stop)
signal.signal(signal.SIGTERM, stop)
try:
    print("ready", os.getpid(), flush=True)
    time.sleep(8)
finally:
    time.sleep(0.45)
    Path("cleaned").touch()
"""


@pytest.mark.parametrize(
    ("args", "sig"),
    [
        (["demo", "--review"], signal.SIGINT),
        (["recovery"], signal.SIGTERM),
        (["check"], signal.SIGINT),
        (["desktop"], signal.SIGTERM),
    ],
)
def test_interruption_allows_cleanup(tmp_path, args, sig):
    launch = tmp_path / "prokyon-pq"
    launch.write_bytes(source.read_bytes())
    helper = tmp_path / "runtime/bin/python3"
    helper.parent.mkdir(parents=True)
    helper.write_text(STAND_IN)
    helper.chmod(0o700)
    # Install the extra descriptor in the disposable process only.
    bootstrap = (
        "import os,sys; os.dup2(1,111); "
        "os.execv(sys.executable,[sys.executable,'-IB',*sys.argv[1:]])"
    )
    with subprocess.Popen(
        [sys.executable, "-IB", "-c", bootstrap, launch, *args],
        cwd=tmp_path,
        env=base_env,
        start_new_session=True,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        bufsize=0,
    ) as proc:
        try:
            if args[0] in ("check", "desktop"):
                assert select.select([proc.stdout], [], [], 5)[0]
                assert b"Local verification" in proc.stdout.readline()
                proc.stdout.readline()
            assert select.select([proc.stdout], [], [], 5)[0]
            label, pid = proc.stdout.readline().split()
            assert label == b"ready"
            if args[0] in ("demo", "recovery"):
                assert int(pid) == proc.pid
            if sig == signal.SIGINT:
                os.killpg(proc.pid, sig)
            else:
                proc.send_signal(sig)
            assert proc.wait(timeout=5) == 128 + sig
            assert (tmp_path / "cleaned").exists()
        finally:
            if proc.poll() is None:
                proc.kill()


@pytest.mark.parametrize("module", ["demo", "recovery_drill"])
def test_real_diagnostic_termination_unwinds_workspace(tmp_path, module):
    # Stop at the first operation inside the actual temporary workspace.
    # Use a separate interpreter so the drill's process limits are isolated.
    probe = """
import os, runpy, signal, sys, tempfile
from pathlib import Path
sys.path.insert(0, sys.argv[1])
module = sys.argv[2]
sys.argv = [module]
import prokyon.vault
tempfile.tempdir = str(Path.cwd())

def terminate():
    assert list(Path.cwd().iterdir())
    os.kill(os.getpid(), signal.SIGTERM)

if module == 'demo':
    prokyon.vault.synthetic = terminate
else:
    os.sched_getaffinity = lambda pid: terminate()
runpy.run_module("prokyon." + module, run_name="__main__")
"""
    result = subprocess.run(
        [sys.executable, "-IB", "-c", probe, source.parents[1], module],
        cwd=tmp_path,
        timeout=15,
        capture_output=True,
    )
    assert result.returncode == 128 + signal.SIGTERM, result.stderr
    assert not list(tmp_path.iterdir())
