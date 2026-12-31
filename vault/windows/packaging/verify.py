"""Check the actual x64 binaries, MSI tables and embedded installer contents."""
import csv
import hashlib
import io
from pathlib import Path
import struct
import subprocess
import sys


def require(condition, description):
    if not condition:
        raise SystemExit(f"Package check failed: {description}")


def run(*args):
    return subprocess.check_output(args, text=True)


def table(name):
    rows = list(csv.reader(io.StringIO(run("msiinfo", "export", msi, name)), delimiter="\t"))
    return [dict(zip(rows[0], row)) for row in rows[3:]]


def gui(binary):
    data = binary.read_bytes()
    offset = struct.unpack_from("<I", data, 60)[0]
    require(data[offset:offset + 6] == b"PE\0\0\x64\x86", f"{binary} is not x64")
    require(struct.unpack_from("<H", data, offset + 24 + 68)[0] == 2, "GUI subsystem")
    require(b'asInvoker' in data and b".rsrc" in data, "manifest and resources")
    return data


msi = Path("setup/Prokyon.msi")
setup = Path(sys.argv[1])
app = Path("Prokyon.exe")
gui(app)
require("prokyon.local/windows/engine" in run("go", "version", "-m", app), "linked engine")
payload = msi.read_bytes()
wrapper = gui(setup)
require(payload in wrapper and hashlib.sha256(payload).hexdigest().encode() in wrapper,
        "embedded MSI or SHA-256 digest")
summary = run("msiinfo", "suminfo", msi)
require("Template: x64;" in summary and "Source: 10 " in summary, "per-user compressed x64 MSI")
require(not any(r["Property"] == "ALLUSERS" for r in table("Property")), "machine install")
registry = table("Registry")
require(len(registry) == 1 and registry[0]["Root"] == "1"
        and registry[0]["Key"] == r"Software\LotorSec\Prokyon", "HKCU only")
locations = {r["Directory"]: (r["Directory_Parent"], r["DefaultDir"]) for r in table("Directory")}
require(locations["ProkyonDir"] == ("UserPrograms", "Prokyon")
        and locations["UserPrograms"] == ("LocalAppDataFolder", "Programs"), "install directory")
shortcuts = table("Shortcut")
require(len(shortcuts) == 1 and shortcuts[0]["Directory_"] == "ProgramMenuFolder"
        and shortcuts[0]["Target"] == "[#Application]", "Start Menu target")
cleanup = table("RemoveFile")
require(len(cleanup) == 1 and cleanup[0]["FileName"] == ""
        and cleanup[0]["DirProperty"] == "ProkyonDir" and cleanup[0]["InstallMode"] == "2",
        "uninstall may remove only the empty app directory")
expected = {"Prokyon.exe", "README.txt", "LICENSE.txt", "ThirdPartyNotices.txt"}
require({r["FileName"] for r in table("File")} == expected, "installed file inventory")
unpacked = Path("unpacked")
unpacked.mkdir()
run("msiextract", "-C", unpacked, msi)
files = [p for p in unpacked.rglob("*") if p.is_file()]
require(len(files) == 4 and {p.name for p in files} == expected, "cabinet inventory")
for path in files:
    require(path.read_bytes() == Path(path.name).read_bytes(), f"installed {path.name} differs")
print("Checked x64 GUI executables, embedded MSI, user scope, shortcut, removal rules and all four files.")
