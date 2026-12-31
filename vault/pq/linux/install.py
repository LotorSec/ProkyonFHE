#!/usr/bin/python3 -I
"""Install this workstation's verified package under the current user's home."""

import argparse
import contextlib
import fcntl
import hashlib
import json
import os
import platform
import shutil
import stat
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
PREFIX = Path.home() / ".local"
VERSION = "0.4.0"
LAB_VERSION = "0.3.0"
RELEASE = Path("opt/prokyon-pq") / LAB_VERSION
LAB_SCRIPT = RELEASE / "prokyon-pq"
APP = Path("bin/prokyon-personal")
STATE = Path("share/prokyon-install")
BACKUPS = STATE / "backups"
JOURNAL = STATE / "last-change.json"
STAGE = STATE / "stage"
LAB_DESKTOP = Path("share/applications/prokyon-pq.desktop")
APP_DESKTOP = LAB_DESKTOP.with_name("prokyon-personal.desktop")
THUNAR = "share/Thunar/sendto/prokyon-protect.desktop"
DOLPHIN = "share/kio/servicemenus/prokyon-dolphin.desktop"
MARKER = b"/__PROKYON_PREFIX__"
PROTECT = b'Exec="/__PROKYON_PREFIX__/bin/prokyon-personal" protect %f'
LAUNCHERS = {
    APP_DESKTOP.as_posix(): b'Exec="/__PROKYON_PREFIX__/bin/prokyon-personal"',
    LAB_DESKTOP.as_posix(): b'Exec="/__PROKYON_PREFIX__/bin/prokyon-pq" desktop',
    THUNAR: PROTECT,
    DOLPHIN: PROTECT,
}
# Published releases are described by known.json, built from their archives.
# Also recognize original 0.3.2 launchers and an interim visible Lab entry.
INTERIM = {
    LAB_SCRIPT.as_posix(): {
        "exec:49168e4e575f5d0661eae25c186a3d54c4db8035abc51547507b646f8be4d7f1"
    },
    APP_DESKTOP.as_posix(): {
        "file:0b1764109f704d875fdb378c353991836ebeb4db4880625785566a3f2326b85d"
    },
    LAB_DESKTOP.as_posix(): {
        "file:f1f693d0e1a7c1ca78807a86f59222c8e86dba86b6d1150898e9c98ba38ba31e",
        "file:9a6196713d89275a4ded535222016db776d3b1828a089e916a46cdb4adf74e6a",
    },
}
# Folders that belong to this package. Extra files in them are only reported.
OWNED = (
    RELEASE,
    Path("lib/prokyon-personal"),
    Path("share/prokyon-personal"),
    Path("share/licenses/prokyon-personal"),
)


def verify(ok, message):
    if not ok:
        raise SystemExit(message)


def fingerprint(path):
    if path.is_symlink():
        return "link:" + os.readlink(path)
    verify(path.is_file(), f"Expected a regular file at {path}")
    executable = path.stat().st_mode & 0o111
    if executable:
        verify(os.access(path, os.X_OK), f"Cannot execute {path}")
    with path.open("rb") as source:
        digest = hashlib.file_digest(source, "sha256").hexdigest()
    return ("exec:" if executable else "file:") + digest


def inventory(directory):
    return {
        p.relative_to(directory).as_posix(): fingerprint(p)
        for p in sorted(directory.rglob("*"))
        if p.is_symlink() or not p.is_dir()
    }


def sync_directory(directory):
    fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def safe_parent(target, *, create=False):
    p = PREFIX
    for part in ("", *target.relative_to(PREFIX).parts[:-1]):
        p /= part
        if not os.path.lexists(p):
            if not create:
                return
            p.mkdir(mode=0o700)
            sync_directory(p.parent)
        info = p.lstat()
        verify(
            stat.S_ISDIR(info.st_mode)
            and info.st_uid == os.geteuid()
            and not info.st_mode & 0o022,
            f"Unsafe install directory {p}",
        )


def backup_path(name, prior):
    kind, value = prior.split(":", 1)
    if kind == "link":
        value = hashlib.sha256(value.encode()).hexdigest()
    return PREFIX / BACKUPS / f"{Path(name).name}-{value[:16]}"


def look(name):
    """Return the installed fingerprint, None if absent, or "other"."""
    target = PREFIX / name
    safe_parent(target)
    if not os.path.lexists(target):
        return None
    info = target.lstat()
    verify(
        info.st_uid == os.geteuid()
        and (stat.S_ISLNK(info.st_mode) or not info.st_mode & 0o022),
        f"Unsafe existing file at {target}",
    )
    if not (stat.S_ISREG(info.st_mode) or stat.S_ISLNK(info.st_mode)):
        return "other"
    return fingerprint(target)


def launcher_fingerprint(name, data):
    kind = "exec:" if name == DOLPHIN else "file:"
    return kind + hashlib.sha256(data).hexdigest()


def default_launcher_mode(name):
    # Dolphin requires the user's service menu to be executable.
    return 0o700 if name == DOLPHIN else 0o600


def valid_launcher_mode(name, mode):
    required = 0o500 if name == DOLPHIN else 0o400
    allowed = default_launcher_mode(name) | 0o044
    return isinstance(mode, int) and mode & required == required and not mode & ~allowed


def launcher_mode(name):
    mode = stat.S_IMODE((PREFIX / name).lstat().st_mode)
    verify(valid_launcher_mode(name, mode), f"Unsupported launcher mode at {name}")
    return mode


def mode_matches(name, modes=None):
    if name not in LAUNCHERS:
        return True
    expected = (modes or {}).get(name, default_launcher_mode(name))
    return launcher_mode(name) == expected


def check_launcher(name, data, command):
    """Enforce each desktop role independently of package hashes."""
    lines = data.splitlines()
    invalid = f"Invalid launcher command or metadata in {name}"
    verify(lines and lines[0] == b"[Desktop Entry]" and data.count(MARKER) == 1, invalid)
    if name == DOLPHIN:
        # Only the service menu may contain a second section and a MIME filter.
        verify(lines[1:] == [
            b"Type=Service",
            b"MimeType=application/octet-stream;inode/directory;",
            b"Actions=ProkyonProtect;",
            b"X-KDE-RequiredNumberOfUrls=1",
            b"X-KDE-Protocol=file",
            b"",
            b"[Desktop Action ProkyonProtect]",
            b"Name=Protect with Prokyon",
            b"Icon=prokyon-personal",
            command,
        ], invalid)
        return
    lab = name == LAB_DESKTOP.as_posix()
    required = {
        b"Type": b"Application",
        b"Exec": command.removeprefix(b"Exec="),
        b"Terminal": b"true" if lab else b"false",
    }
    if lab:
        required[b"NoDisplay"] = b"true"
    if name == THUNAR:
        required[b"Name"] = b"Protect with Prokyon"
    # No additional actions, activation methods or working-directory override.
    labels = {b"Name", b"Comment", b"Icon", b"Categories", b"Keywords", b"StartupWMClass"}
    seen = {}
    for line in lines[1:]:
        key, sep, value = line.partition(b"=")
        verify(sep and key not in seen and b"\0" not in line, invalid)
        translated = key.endswith(b"]") and key.partition(b"[")[0] in {b"Name", b"Comment"}
        verify(key in required or key in labels or translated, invalid)
        seen[key] = value
    verify(all(seen.get(key) == value for key, value in required.items()), invalid)


def render_launchers(source, manifest, prefix):
    """Verify the archived templates and bind their commands to this install."""
    verify(
        manifest.get(APP.as_posix(), "").startswith("exec:")
        and manifest.get("bin/prokyon-pq") == f"link:../{LAB_SCRIPT}"
        and manifest.get(LAB_SCRIPT.as_posix(), "").startswith("exec:"),
        "Missing or invalid desktop launcher target.",
    )
    path = str(prefix)
    verify(
        prefix.is_absolute()
        and ".." not in prefix.parts
        and path.isprintable()
        and not any(c in path for c in '"\\%$`=;'),
        "Unsupported installation prefix for desktop launchers.",
    )
    rendered = {}
    verify(
        "share/applications/prokyon-protect.desktop" not in manifest,
        "Protect must be a file manager action only.",
    )
    for name, command in LAUNCHERS.items():
        if name in (THUNAR, DOLPHIN) and name not in manifest:
            continue  # Packages predating the file manager actions.
        expected = manifest.get(name, "")
        verify(
            expected.startswith("exec:" if name == DOLPHIN else "file:"),
            f"Missing or invalid launcher {name}",
        )
        data = (source / name).read_bytes()
        verify(launcher_fingerprint(name, data) == expected, f"Launcher changed: {name}")
        check_launcher(name, data, command)
        rendered[name] = data.replace(MARKER, path.encode("utf-8"))
    return rendered


def load_package():
    source = ROOT / "prefix"
    files = inventory(source)
    verify(
        files == json.loads((ROOT / "manifest.json").read_text()),
        "Package contents do not match manifest.",
    )
    # All comparisons, the resumable journal and rollback use installed bytes.
    rendered = render_launchers(source, files, PREFIX)
    files.update({name: launcher_fingerprint(name, data) for name, data in rendered.items()})
    known = {name: set(prints) for name, prints in INTERIM.items()}
    # Only derive prior installed bytes from an exact, pinned template.
    prior = ROOT / "known-launchers.json"
    templates = json.loads(prior.read_text()) if prior.exists() else {}
    for manifest in json.loads((ROOT / "known.json").read_text()).values():
        for name, print_ in manifest.items():
            if name in LAUNCHERS and print_ in templates:
                data = templates[print_].encode("utf-8")
                if launcher_fingerprint(name, data) != print_ or data.count(MARKER) != 1:
                    continue
                print_ = launcher_fingerprint(name, data.replace(MARKER, str(PREFIX).encode()))
            known.setdefault(name, set()).add(print_)
    identity = hashlib.sha256(json.dumps(files, sort_keys=True).encode()).hexdigest()
    return files, known, identity, rendered


def read_journal():
    path = PREFIX / JOURNAL
    safe_parent(path)
    if not os.path.lexists(path):
        return None
    verify(not path.is_symlink(), f"Unsafe install record {path}")
    journal = json.loads(path.read_text())
    modes = journal.get("launcher_modes", {})
    verify(
        isinstance(modes, dict)
        and all(name in LAUNCHERS and valid_launcher_mode(name, mode) for name, mode in modes.items()),
        f"Invalid launcher permissions in {path}",
    )
    for name, _, _ in journal["changes"]:
        verify(
            not Path(name).is_absolute() and ".." not in Path(name).parts,
            f"Unsafe path in {path}",
        )
    return journal


def write_journal(journal):
    path = PREFIX / JOURNAL
    safe_parent(path, create=True)
    with tempfile.NamedTemporaryFile("w", dir=path.parent, delete=False) as out:
        json.dump(journal, out, indent=1)
        out.flush()
        os.fsync(out.fileno())
    os.replace(out.name, path)
    sync_directory(path.parent)


def remove_journal():
    (PREFIX / JOURNAL).unlink()
    sync_directory((PREFIX / JOURNAL).parent)


@contextlib.contextmanager
def locked():
    path = PREFIX / STATE / "lock"
    safe_parent(path, create=True)
    fd = os.open(path, os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW, 0o600)
    try:
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise SystemExit("Another Prokyon installation is running.") from None
        yield
    finally:
        os.close(fd)


@contextlib.contextmanager
def staging():
    """A private scratch folder. Anything left by an interrupted run is removed."""
    path = PREFIX / STAGE
    safe_parent(path / "entry", create=False)
    if os.path.lexists(path):
        shutil.rmtree(path)
    safe_parent(path / "entry", create=True)
    try:
        yield path
    finally:
        shutil.rmtree(path, ignore_errors=True)


def copy_entry(origin, copy, wanted, data=None, *, mode=None):
    if data is None and origin.is_symlink():
        copy.symlink_to(os.readlink(origin))
    else:
        if data is None:
            shutil.copyfile(origin, copy)
        else:
            copy.write_bytes(data)
        if mode is None:
            mode = 0o700 if wanted.startswith("exec:") else 0o600
        copy.chmod(mode)
        with copy.open("rb") as payload:
            os.fsync(payload.fileno())
    verify(fingerprint(copy) == wanted, "Incomplete copy.")


def restore(name, prior, stage, previous_modes):
    """Put one entry back. The backup itself stays in place."""
    target = PREFIX / name
    if prior is None:
        target.unlink()
    else:
        copy = stage / "restore"
        copy_entry(backup_path(name, prior), copy, prior, mode=previous_modes.get(name))
        os.replace(copy, target)
    sync_directory(target.parent)


def make_plan(files, known, identity):
    journal = read_journal()
    conflicts, changes = [], []
    if journal and journal["status"] == "rolling-back":
        conflicts.append("A rollback was interrupted. Finish it with --rollback.")
    elif journal and journal["status"] == "pending" and journal["package"] != identity:
        conflicts.append(
            f"An install of {journal['version']} was interrupted. Run that package "
            "again, or use --rollback."
        )
    for name, wanted in files.items():
        prior = look(name)
        if prior == wanted and mode_matches(name):
            continue
        if prior is not None:
            if prior != wanted and prior not in known.get(name, ()):
                conflicts.append(
                    f"Preserved a different installed file at {PREFIX / name}."
                )
                continue
            saved = backup_path(name, prior)
            safe_parent(saved)
            if os.path.lexists(saved) and fingerprint(saved) != prior:
                conflicts.append(f"Existing backup conflict at {saved}.")
                continue
        changes.append((name, prior, wanted))
    # Dependencies before the launcher, then publish the desktop binary last.
    changes.sort(
        key=lambda change: (
            Path(change[0]) == APP,
            change[0] in LAUNCHERS,
            not Path(change[0]).is_relative_to(RELEASE),
        )
    )
    return journal, changes, conflicts


def left_alone(files):
    found = []
    for folder in OWNED:
        top = PREFIX / folder
        safe_parent(top / "entry")
        if top.is_dir() and not top.is_symlink():
            found += [p for p in top.rglob("*") if p.is_symlink() or not p.is_dir()]
    found += (PREFIX / LAB_DESKTOP.parent).glob("prokyon*.desktop")
    return sorted(
        str(p) for p in found if p.relative_to(PREFIX).as_posix() not in files
    )


def preview(files, changes, conflicts):
    print(f"Prokyon {VERSION} with PQ Lab {LAB_VERSION}. Preview only.")
    for name in files:
        if name.endswith(".desktop"):
            lines = (ROOT / "prefix" / name).read_text().splitlines()
            title = next((s[5:] for s in lines if s.startswith("Name=")), name)
            if name in (DOLPHIN, THUNAR):
                print(f"{'Dolphin' if name == DOLPHIN else 'Thunar'} action: {title}")
            else:
                hidden = "NoDisplay=true" in lines
                print(f"{'Hidden' if hidden else 'Visible'} launcher: {title}")
    tools = [Path(n).name for n in files if Path(n).parent == Path("bin")]
    print("Tools:", ", ".join(sorted(tools)))
    for name, prior, wanted in sorted(changes):
        reason = f" (permissions only, {default_launcher_mode(name):04o})" if prior == wanted else ""
        print(f"  {'add   ' if prior is None else 'update'} {PREFIX / name}{reason}")
    added = sum(prior is None for _, prior, _ in changes)
    print(
        f"Would add {added}, update {len(changes) - added}. "
        f"Already current or blocked: {len(files) - len(changes)}."
    )
    for path in left_alone(files):
        print("  leave alone", path)
    for problem in conflicts:
        print("  BLOCKED", problem)


def check_host():
    verify(os.geteuid() != 0, "Run as your desktop user.")
    verify(
        sys.version_info[:2] == (3, 14)
        and sys.platform == "linux"
        and platform.machine() == "x86_64",
        "Requires this x86-64 Linux host with Python 3.14.",
    )
    os.umask(0o077)


def install(*, dry_run=False):
    check_host()
    files, known, identity, rendered = load_package()
    if dry_run:
        _, changes, conflicts = make_plan(files, known, identity)
        preview(files, changes, conflicts)
        verify(not conflicts, "Installation would stop. Nothing was changed.")
        return
    # Refuse before creating even the lock. The plan is repeated once locked.
    conflicts = make_plan(files, known, identity)[2]
    verify(not conflicts, "\n".join([*conflicts, "Installation stopped."]))
    with locked():
        journal, changes, conflicts = make_plan(files, known, identity)
        verify(not conflicts, "\n".join([*conflicts, "Installation stopped."]))
        if changes:
            publish(files, identity, journal, changes, rendered)
        elif journal and journal["status"] == "pending":
            write_journal({**journal, "status": "complete"})
    print(
        f"Verified {len(files)} entries under {PREFIX}. Installed or updated {len(changes)}."
    )
    print(
        "Start Prokyon with prokyon open. Run the separate lab with prokyon-pq check."
    )


def publish(files, identity, journal, changes, rendered):
    source = ROOT / "prefix"
    # Manifest fingerprints distinguish executable and data files but omit
    # read permissions. Keep the original launcher modes separately for a
    # precise rollback, including when only permissions changed.
    previous_modes = {
        name: launcher_mode(name)
        for name, prior, _ in changes
        if prior is not None and name in LAUNCHERS
    }
    with staging() as stage:
        # Every new copy and backup must exist before anything is switched.
        for number, (name, prior, wanted) in enumerate(changes):
            safe_parent(PREFIX / name, create=True)
            copy_entry(source / name, stage / str(number), wanted, rendered.get(name))
            if prior is not None:
                saved = backup_path(name, prior)
                safe_parent(saved, create=True)
                if not os.path.lexists(saved):
                    origin = PREFIX / name
                    if name in LAUNCHERS:
                        # Preserve a private backup even for a public legacy launcher.
                        private = stage / f"prior-{number}"
                        copy_entry(origin, private, prior)
                        origin = private
                    os.link(origin, saved, follow_symlinks=False)
                    sync_directory(saved.parent)
                verify(fingerprint(saved) == prior, "Cannot confirm backup.")
                print("Previous file preserved at", saved)
        # Resuming keeps the original state so rollback still reaches it.
        record = {}
        original_modes = previous_modes.copy()
        if journal and journal["status"] == "pending":
            record = {change[0]: change for change in journal["changes"]}
            original_modes.update(journal.get("launcher_modes", {}))
        for name, prior, wanted in changes:
            record.setdefault(name, (name, prior, wanted))
        current = {
            "package": identity,
            "version": VERSION,
            "status": "pending",
            "changes": list(record.values()),
            "launcher_modes": original_modes,
        }
        write_journal(current)
        try:
            for number, (name, prior, wanted) in enumerate(changes):
                copy, target = stage / str(number), PREFIX / name
                verify(
                    look(name) == prior and (prior is None or mode_matches(name, previous_modes)),
                    "Existing file changed during install.",
                )
                if prior is None:
                    os.link(copy, target, follow_symlinks=False)
                else:
                    os.replace(copy, target)
                sync_directory(target.parent)
            verify(
                all(look(name) == wanted and mode_matches(name) for name, wanted in files.items()),
                "Installed files did not pass readback.",
            )
            write_journal({**current, "status": "complete"})
        except BaseException:
            # Return to how this run found things. If this fails too, the
            # pending record remains for --rollback or another attempt.
            for name, prior, wanted in reversed(changes):
                if look(name) == wanted and mode_matches(name):
                    restore(name, prior, stage, previous_modes)
            if journal:
                write_journal(journal)
            else:
                remove_journal()
            print("Installation interrupted. Previous files were restored.")
            raise


def rollback_plan():
    journal = read_journal()
    changes, conflicts = [], []
    for name, prior, wanted in reversed(journal["changes"] if journal else []):
        current = look(name)
        if current == prior and (prior is None or mode_matches(name, journal.get("launcher_modes"))):
            continue
        if current != wanted or not mode_matches(name):
            conflicts.append(f"Preserved a different installed file at {PREFIX / name}.")
            continue
        if prior is not None:
            saved = backup_path(name, prior)
            safe_parent(saved)
            if not os.path.lexists(saved) or fingerprint(saved) != prior:
                conflicts.append(f"Missing or changed backup at {saved}.")
                continue
        changes.append((name, prior, wanted))
    return journal, changes, conflicts


def rollback(*, dry_run=False):
    """Undo the last install that changed files, or one that was interrupted."""
    check_host()
    journal, changes, conflicts = rollback_plan()
    if not journal:
        print("Nothing to roll back.")
        return
    if dry_run:
        print("Rollback preview. Nothing is written.")
        for name, prior, _ in changes:
            print(f"  {'remove ' if prior is None else 'restore'} {PREFIX / name}")
        for problem in conflicts:
            print("  BLOCKED", problem)
        verify(not conflicts, "Rollback would stop. Nothing was changed.")
        return
    with locked():
        journal, changes, conflicts = rollback_plan()
        verify(journal is not None, "Nothing to roll back.")
        verify(not conflicts, "\n".join([*conflicts, "Rollback stopped."]))
        with staging() as stage:
            write_journal({**journal, "status": "rolling-back"})
            for name, prior, _ in changes:
                restore(name, prior, stage, journal.get("launcher_modes", {}))
            remove_journal()
    print(f"Rolled back {len(changes)} entries under {PREFIX}.")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--dry-run", action="store_true", help="list changes without writing"
    )
    parser.add_argument(
        "--rollback", action="store_true", help="undo the last changing install"
    )
    args = parser.parse_args(argv)
    (rollback if args.rollback else install)(dry_run=args.dry_run)


if __name__ == "__main__":
    main()
