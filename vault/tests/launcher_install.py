"""Check a CPU desktop build in a private temporary prefix. Never launches the desktop."""
from pathlib import Path
import os
import json
import runpy
import shlex
import shutil
import stat
import subprocess
import sys
from tempfile import TemporaryDirectory


def check_actions(installed, prefix, mode):
    share = installed / "share"
    if (share / "applications/prokyon-protect.desktop").exists():
        raise RuntimeError("Protect must not be installed as a file handler")
    thunar = share / "Thunar/sendto/prokyon-protect.desktop"
    dolphin = share / "kio/servicemenus/prokyon-dolphin.desktop"
    for action in (thunar, dolphin):
        lines = action.read_text().splitlines()
        commands = [line for line in lines if line.startswith("Exec=")]
        if commands != [f'Exec="{prefix}/bin/prokyon-personal" protect %f']:
            raise RuntimeError(f"unexpected Protect command in {action}")
        if "Name=Protect with Prokyon" not in lines or "NoDisplay=true" in lines:
            raise RuntimeError(f"missing or hidden Protect action in {action}")
        expected = mode if action == thunar else mode | stat.S_IXUSR
        if stat.S_IMODE(action.lstat().st_mode) != expected:
            raise RuntimeError(f"unexpected permissions for {action}")
        if action == thunar:
            subprocess.run(["desktop-file-validate", action], check=True)
        elif not {
            "Type=Service", "MimeType=application/octet-stream;inode/directory;",
            "Actions=ProkyonProtect;", "X-KDE-RequiredNumberOfUrls=1",
            "X-KDE-Protocol=file", "[Desktop Action ProkyonProtect]",
        }.issubset(lines):
            raise RuntimeError("unexpected Dolphin service menu")


def main(build):
    source = Path(__file__).resolve().parents[1]
    cmake = shutil.which("cmake")
    with TemporaryDirectory(dir=build) as folder:
        root = Path(folder)
        # Generate just the metadata with fixed test values. No device calls.
        export = runpy.run_path(str(source / "bin/benchmark-selection"))["write_receipt"]
        metrics = dict(verified_ui=[2, 3, 4], end_to_end=[4, 5, 6], detail=[1, 2, 3])
        rounds = [dict(lanes=metrics, cuda=metrics)] * 3
        previous = os.umask(0o022)
        try:
            export(root, "a" * 64, 102, rounds)
        finally:
            os.umask(previous)
        receipt = root / "selection-profile.json"
        data = json.loads(receipt.read_text())
        if stat.S_IMODE(receipt.stat().st_mode) != 0o600 or len(data["rounds"]) != 3:
            raise RuntimeError("unexpected receipt mode or trial count")
        for row in data["rounds"]:
            for backend in ("lanes", "cuda"):
                if row[backend] != {k: metrics[k] for k in ("verified_ui", "end_to_end")}:
                    raise RuntimeError("unexpected receipt details")
        for pfx, mode in (
            (root / "Local personal", 0o600),
            (Path("/opt/Prokyon Å"), 0o600),
            (Path("/usr"), 0o644),
            (Path("/usr/local"), 0o644),
        ):
            staged = not pfx.is_relative_to(root)
            env = dict(os.environ)
            env.pop("DESTDIR",None)
            if staged:
                env["DESTDIR"] = str(root)
            subprocess.run([cmake,"--install",build,"--prefix",pfx],env=env,
                           check=True,stdout=subprocess.DEVNULL)
            installed = root/pfx.relative_to("/") if staged else pfx
            launcher = installed/"share/applications/prokyon-personal.desktop"
            metadata = launcher.read_text().splitlines()
            if "Name=Prokyon" not in metadata or any(x.startswith("MimeType=") for x in metadata):
                raise RuntimeError("unexpected desktop application name or file association")
            lines = [x for x in metadata if x.startswith("Exec=")]
            if lines != [f'Exec="{pfx}/bin/prokyon-personal"'] or not os.access(
                    installed/"bin/prokyon-personal",os.X_OK):
                raise RuntimeError("installed command mismatch")
            if shlex.split(lines[0][5:]) != [str(pfx / "bin/prokyon-personal")]:
                raise RuntimeError("unexpected desktop arguments")
            if stat.S_IMODE(launcher.lstat().st_mode) != mode:
                raise RuntimeError(f"unexpected launcher permissions for {pfx}")
            if mode == 0o600:
                launcher.chmod(0o644)
                subprocess.run([cmake, f"-DCMAKE_INSTALL_PREFIX={pfx}", "-P", build/"desktop.cmake"],
                               env=env, check=True, stdout=subprocess.DEVNULL)
                if stat.S_IMODE(launcher.lstat().st_mode) != 0o600:
                    raise RuntimeError("existing launcher permissions did not update")
            subprocess.run(["desktop-file-validate",launcher],check=True)
            check_actions(installed, pfx, mode)
            if not os.access(installed / "bin/prokyon-recover", os.X_OK):
                raise RuntimeError("missing recovery command")
            if (installed/"share/prokyon-personal/linear.prokyon").read_bytes() != (
                    source/"examples/linear.prokyon").read_bytes():
                raise RuntimeError("unexpected compute example")
        for char in ('%','$','"','=',chr(10),'\\','`',';'):
            # Pass the path directly to the install script to avoid CLI normalization.
            target = root / ("prefix"+char+"test")
            run = subprocess.run([cmake,f"-DCMAKE_INSTALL_PREFIX={target}","-P",build/"desktop.cmake"],
                                 stdout=subprocess.PIPE,stderr=subprocess.PIPE)
            if run.returncode == 0 or target.exists():
                raise RuntimeError(f"unexpected install prefix accepted ({ord(char)})")
    print("Validated user and staged system launcher paths, permissions, public example and eight prefix refusals")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve())
