"""Exercise the user installer in a private directory with disposable files."""

import contextlib
import hashlib
import importlib.util
import io
import json
import os
import runpy
import shlex
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock


# Fixed reference for the archived 0.3.2 launcher.
PERSONAL_032 = """[Desktop Entry]
Type=Application
Name=Prokyon Personal
Name[da]=Prokyon Personal
Name[ar]=Prokyon Personal
Comment=Lock and open encrypted folders on this computer and external drives
Comment[da]=Lås og åbn krypterede mapper på computeren og eksterne drev
Comment[ar]=اقفل وافتح المجلدات المشفرة على هذا الجهاز والأقراص الخارجية
Exec=prokyon-personal
Icon=prokyon-personal
Terminal=false
Categories=Utility;
Keywords=vault;encryption;drive;usb;
StartupWMClass=prokyon-personal
""".encode()


class RehearsalTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.release = runpy.run_path(Path(__file__).with_name("rehearse_upgrade.py"))

    @staticmethod
    def archives(last):
        return [arg for i in range(last + 1) for arg in (f"--v03{i}", f"{i}.tar.gz")]

    def test_rehearsal_targets_and_predecessors(self):
        installer = runpy.run_path(Path(__file__).with_name("install.py"))
        self.assertEqual(installer["VERSION"], self.release["TARGET"])
        for i in range(3, 9):
            with self.subTest(target=i):
                version = f"0.3.{i}"
                digest = self.release["PINS"].get(version, "a" * 64)
                args = self.archives(i) + [f"--v03{i}-sha256", digest]
                self.assertEqual(
                    self.release["parse_archives"](args),
                    (
                        version,
                        Path(f"{i}.tar.gz"),
                        digest,
                        [(f"0.3.{j}", Path(f"{j}.tar.gz")) for j in range(i)],
                    ),
                )

    def test_preview_requires_independent_previous_digest(self):
        args = self.archives(8) + ["--v040", "new.tar.gz", "--v040-sha256", "e" * 64]
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            self.release["parse_archives"](args)
        target, _, _, previous = self.release["parse_archives"](args + ["--v038-sha256", "d" * 64])
        self.assertEqual(target, "0.4.0")
        self.assertEqual(previous[-1], ("0.3.8", Path("8.tar.gz"), "d" * 64))

    def test_rehearsal_rejects_incomplete_or_unpinned_inputs(self):
        for args in (
            self.archives(5),
            self.archives(6),
            self.archives(7),
            self.archives(8),
            self.archives(6) + ["--v036-sha256", "a" * 64],
            self.archives(5) + ["--v037", "7.tar.gz", "--v037-sha256", "a" * 64],
            self.archives(3) + ["--v035", "5.tar.gz", "--v035-sha256", "a" * 64],
            self.archives(4) + ["--v036", "6.tar.gz", "--v036-sha256", "a" * 64],
            self.archives(4) + ["--v034-sha256", "a" * 64],
            self.archives(4) + ["--v035-sha256", "b" * 64],
            self.archives(5) + ["--v035-sha256", "b" * 64],
            self.archives(5) + ["--v036-sha256", "b" * 64],
            self.archives(5) + ["--v034-sha256", "a" * 64, "--v035-sha256", "b" * 64],
            self.archives(6) + ["--v035-sha256", "a" * 64, "--v036-sha256", "b" * 64],
        ):
            with self.subTest(args=args), contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit) as error:
                    self.release["parse_archives"](args)
                self.assertEqual(error.exception.code, 2)


class InstallTests(unittest.TestCase):
    def setUp(self):
        old_mask = os.umask(0o077)
        self.addCleanup(os.umask, old_mask)
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        spec = importlib.util.spec_from_file_location(
            "installer", Path(__file__).with_name("install.py")
        )
        self.installer = inst = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(inst)
        inst.ROOT, inst.PREFIX = root, root / ".local"
        payload = root / "prefix"
        self.app = inst.PREFIX / inst.APP
        self.tool = inst.PREFIX / inst.LAB_SCRIPT
        self.origin = payload / inst.APP
        self.put(self.origin, b"new")
        self.put(payload / inst.LAB_SCRIPT, b"runtime")
        (payload / "bin/prokyon").symlink_to("prokyon-personal")
        (payload / "bin/prokyon-pq").symlink_to("../" + str(inst.LAB_SCRIPT))
        self.add_launcher(inst.APP_DESKTOP)
        (payload / inst.LAB_DESKTOP).write_bytes(
            Path(__file__).with_name(inst.LAB_DESKTOP.name).read_bytes()
        )
        self.known = {"old": {inst.APP.as_posix(): self.exec_print(b"previous")}}
        self.save(inst)

    def add_launcher(self, name):
        entry = self.installer.ROOT / "prefix" / name
        template = Path(__file__).resolve().parents[2] / "share" / (entry.name + ".in")
        entry.parent.mkdir(parents=True, exist_ok=True)
        entry.write_bytes(template.read_bytes().replace(
            b"@PROKYON_DESKTOP_EXEC@", b"/__PROKYON_PREFIX__/bin/prokyon-personal"
        ))
        entry.chmod(0o700 if name == self.installer.DOLPHIN else 0o600)
        return entry

    @staticmethod
    def exec_print(data):
        return "exec:" + hashlib.sha256(data).hexdigest()

    def save(self, inst):
        payload = inst.ROOT / "prefix"
        (inst.ROOT / "manifest.json").write_text(json.dumps(inst.inventory(payload)))
        (inst.ROOT / "known.json").write_text(json.dumps(self.known))

    def snapshot(self):
        prefix = self.installer.PREFIX
        if not prefix.exists():
            return None
        return {
            name: value
            for name, value in self.installer.inventory(prefix).items()
            if not name.startswith("share/prokyon-install/")
        }

    def upgradeable(self):
        """An older install with one changed tool and one entry not there yet."""
        self.put(self.app, b"previous")
        self.put(self.tool, b"old runtime")
        self.known["old"][self.installer.LAB_SCRIPT.as_posix()] = self.exec_print(b"old runtime")
        self.save(self.installer)

    def interrupt(self, after):
        """Fail when publishing, after the given number of switched entries."""
        real, count = os.replace, []

        def replace(source, target):
            if Path(source).parent.name == "stage" and Path(source).name.isdigit():
                if len(count) == after:
                    raise KeyboardInterrupt
                count.append(1)
            real(source, target)

        return mock.patch.object(os, "replace", replace)

    @staticmethod
    def put(file, data):
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(data)
        file.chmod(0o700)

    def install(self):
        with contextlib.redirect_stdout(io.StringIO()) as log:
            self.installer.install()
        return log.getvalue()

    def test_fresh_and_repeat(self):
        self.install()
        self.assertEqual((self.app.parent / "prokyon").read_bytes(), b"new")
        self.assertIn("updated 0.", self.install())

    def test_launchers_bound_to_final_prefix(self):
        inst = self.installer
        source = inst.ROOT / "prefix"
        original = inst.inventory(source)
        for home in ("first home", "Århus"):
            inst.PREFIX = inst.ROOT / home / ".local"
            inst.PREFIX.parent.mkdir()
            self.install()
            for entry, tool, args in (
                (inst.APP_DESKTOP, "prokyon-personal", ""),
                (inst.LAB_DESKTOP, "prokyon-pq", " desktop"),
            ):
                launcher = inst.PREFIX / entry
                self.assertEqual(stat.S_IMODE(launcher.lstat().st_mode), 0o600)
                lines = launcher.read_text().splitlines()
                self.assertEqual(
                    [s for s in lines if s.startswith("Exec=")],
                    [f'Exec="{inst.PREFIX}/bin/{tool}"{args}'],
                )
                command = next(s[5:] for s in lines if s.startswith("Exec="))
                self.assertEqual(shlex.split(command), [str(inst.PREFIX / "bin" / tool), *args.split()])
                self.assertEqual("NoDisplay=true" in lines, entry == inst.LAB_DESKTOP)
            self.assertIn("updated 0.", self.install())
        self.assertEqual(inst.inventory(source), original)

    def test_file_manager_actions_upgrade_and_rollback(self):
        inst = self.installer
        inst.PREFIX = inst.ROOT / "Århus home" / ".local"
        inst.PREFIX.parent.mkdir()
        self.install()
        before = self.snapshot()
        for name in (inst.THUNAR, inst.DOLPHIN):
            self.add_launcher(name)
        self.save(inst)
        with contextlib.redirect_stdout(io.StringIO()) as preview:
            inst.install(dry_run=True)
        for label in ("Visible launcher: Prokyon", "Thunar action: Protect with Prokyon",
                      "Dolphin action: Protect with Prokyon"):
            self.assertIn(label, preview.getvalue().splitlines())
        self.assertEqual(self.snapshot(), before)
        self.assertIn("updated 2.", self.install())
        check = runpy.run_path(Path(__file__).with_name("rehearse_upgrade.py"))["check_installed"]
        check(inst.ROOT, inst.PREFIX)
        self.assertIn("updated 0.", self.install())
        with contextlib.redirect_stdout(io.StringIO()):
            inst.rollback()
        self.assertEqual(self.snapshot(), before)

    def test_service_menu_permission_rollback(self):
        inst = self.installer
        self.add_launcher(inst.DOLPHIN)
        self.save(inst)
        self.install()
        menu = inst.PREFIX / inst.DOLPHIN
        menu.chmod(0o744)
        self.assertIn("updated 1.", self.install())
        self.assertEqual(stat.S_IMODE(menu.stat().st_mode), 0o700)
        with contextlib.redirect_stdout(io.StringIO()):
            inst.rollback()
        self.assertEqual(stat.S_IMODE(menu.stat().st_mode), 0o744)

    def test_protect_is_not_an_application_handler(self):
        inst = self.installer
        self.add_launcher("share/applications/prokyon-protect.desktop")
        self.save(inst)
        with self.assertRaisesRegex(SystemExit, "file manager action"):
            self.install()
        self.assertFalse(inst.PREFIX.exists())

    def legacy_modes(self):
        inst = self.installer
        self.install()
        paths = [inst.PREFIX / entry for entry in (inst.APP_DESKTOP, inst.LAB_DESKTOP)]
        paths[0].chmod(0o644)
        paths[1].chmod(0o640)
        return paths

    def test_launcher_permissions_only_upgrade_and_rollback(self):
        inst = self.installer
        paths = self.legacy_modes()
        before = self.snapshot()

        def modes():
            return [stat.S_IMODE(p.lstat().st_mode) for p in paths]

        with contextlib.redirect_stdout(io.StringIO()) as preview:
            inst.install(dry_run=True)
        self.assertEqual(preview.getvalue().count("permissions only"), 2)
        self.assertEqual(modes(), [0o644, 0o640])
        self.assertIn("updated 2.", self.install())
        self.assertEqual(modes(), [0o600, 0o600])
        self.assertEqual(self.snapshot(), before)
        self.assertIn("updated 0.", self.install())
        for path in paths:
            saved = inst.backup_path(path.name, inst.fingerprint(path))
            self.assertEqual(stat.S_IMODE(saved.lstat().st_mode), 0o600)
        with contextlib.redirect_stdout(io.StringIO()):
            inst.rollback(dry_run=True)
            self.assertEqual(modes(), [0o600, 0o600])
            inst.rollback()
        self.assertEqual(modes(), [0o644, 0o640])
        self.assertEqual(self.snapshot(), before)

    def test_interrupted_launcher_mode_upgrade(self):
        inst = self.installer
        paths = self.legacy_modes()

        def modes():
            return [stat.S_IMODE(p.lstat().st_mode) for p in paths]

        with self.interrupt(after=1), self.assertRaises(KeyboardInterrupt):
            self.install()
        self.assertEqual(modes(), [0o644, 0o640])
        with (
            self.interrupt(after=1),
            mock.patch.object(inst, "restore", side_effect=OSError),
            self.assertRaises(OSError),
        ):
            self.install()
        self.assertEqual(modes(), [0o600, 0o640])
        self.install()
        self.assertEqual(modes(), [0o600, 0o600])
        with contextlib.redirect_stdout(io.StringIO()):
            inst.rollback()
        self.assertEqual(modes(), [0o644, 0o640])

    def test_launcher_mode_repair_requires_matching_bytes(self):
        app, lab = self.legacy_modes()
        lab.write_bytes(lab.read_bytes() + b"# custom\n")
        before = self.snapshot()
        with self.assertRaisesRegex(SystemExit, "different installed file"):
            self.install()
        self.assertEqual(stat.S_IMODE(app.lstat().st_mode), 0o644)
        self.assertEqual(self.snapshot(), before)

    def test_rollback_preserves_subsequent_launcher_mode_edits(self):
        inst = self.installer
        app, lab = self.legacy_modes()
        self.install()
        app.chmod(0o640)
        with self.assertRaisesRegex(SystemExit, "different installed file"):
            inst.rollback()
        self.assertEqual(stat.S_IMODE(app.lstat().st_mode), 0o640)
        self.assertEqual(stat.S_IMODE(lab.lstat().st_mode), 0o600)

    def test_unsupported_prefix_stops_before_writes(self):
        inst = self.installer
        for char in '"\\%$`=;\n\t':
            with self.subTest(char=char):
                inst.PREFIX = inst.ROOT / ("invalid" + char)
                with self.assertRaisesRegex(SystemExit, "Unsupported installation prefix"):
                    self.install()
                self.assertFalse(inst.PREFIX.exists())

    def test_launcher_manifest_and_command_required(self):
        inst = self.installer
        template = inst.ROOT / "prefix" / inst.LAB_DESKTOP
        template.write_bytes(template.read_bytes().replace(b'" desktop', b'"'))
        with self.assertRaisesRegex(SystemExit, "manifest"):
            self.install()
        self.save(inst)
        with self.assertRaisesRegex(SystemExit, "Invalid launcher command"):
            self.install()
        self.assertFalse(inst.PREFIX.exists())

    def test_desktop_policy_is_independent_of_manifest(self):
        # Even a newly generated manifest must describe the approved app roles.
        inst = self.installer
        self.add_launcher(inst.THUNAR)
        self.add_launcher(inst.DOLPHIN)
        cases = (
            (inst.APP_DESKTOP, b"Terminal=false", b"Terminal=true"),
            (inst.LAB_DESKTOP, b"Terminal=true", b"Terminal=false"),
            (inst.LAB_DESKTOP, b"NoDisplay=true", b"NoDisplay=false"),
            (inst.APP_DESKTOP, b"Type=Application", b"Type=Link"),
            (inst.APP_DESKTOP, b"Type=Application", b"Type=Application\nDBusActivatable=true"),
            (inst.APP_DESKTOP, b"Type=Application", b"Type=Application\n[Desktop Action Extra]"),
            (inst.LAB_DESKTOP, b"Terminal=true", b"Terminal=true\nTerminal=true"),
            (inst.THUNAR, b"Terminal=false", b"Terminal=false\nNoDisplay=true"),
            (inst.THUNAR, b"protect %f", b"protect %F"),
            (inst.DOLPHIN, b"protect %f", b"protect %u"),
            (inst.DOLPHIN, b"X-KDE-Protocol=file", b"X-KDE-Protocol=https"),
        )
        for index, (entry, previous, changed) in enumerate(cases):
            with self.subTest(entry=entry, changed=changed):
                # A failing subtest must not leave an installation that
                # changes the outcome of the next template check.
                inst.PREFIX = inst.ROOT / f".local-{index}"
                template = inst.ROOT / "prefix" / entry
                original = template.read_bytes()
                self.assertIn(previous, original)
                try:
                    template.write_bytes(original.replace(previous, changed))
                    self.save(inst)
                    with self.assertRaises(SystemExit):
                        self.install()
                    self.assertFalse(inst.PREFIX.exists())
                finally:
                    template.write_bytes(original)

    def test_manifest_must_include_launcher_target(self):
        inst = self.installer
        (inst.ROOT / "prefix" / inst.LAB_SCRIPT).unlink()
        self.save(inst)
        with self.assertRaisesRegex(SystemExit, "launcher target"):
            self.install()
        self.assertFalse(inst.PREFIX.exists())

    def test_original_032_launchers_resume_and_rollback(self):
        inst = self.installer
        app = inst.PREFIX / inst.APP_DESKTOP
        lab = inst.PREFIX / inst.LAB_DESKTOP
        app.parent.mkdir(parents=True)
        app.write_bytes(PERSONAL_032)
        app.chmod(0o644)
        template = (inst.ROOT / "prefix" / inst.LAB_DESKTOP).read_bytes()
        lab.write_bytes(template.replace(b'"/__PROKYON_PREFIX__/bin/prokyon-pq"', b"prokyon-pq"))
        before = self.snapshot()
        with (
            self.interrupt(after=1),
            mock.patch.object(inst, "restore", side_effect=OSError),
            self.assertRaises(OSError),
        ):
            self.install()
        self.assertIn(f'Exec="{inst.PREFIX}/bin/prokyon-personal"', app.read_text())
        self.assertEqual(stat.S_IMODE(app.lstat().st_mode), 0o600)
        self.install()
        self.assertIn(f'Exec="{inst.PREFIX}/bin/prokyon-pq" desktop', lab.read_text())
        self.assertIn("updated 0.", self.install())
        with contextlib.redirect_stdout(io.StringIO()):
            inst.rollback()
        self.assertEqual(self.snapshot(), before)
        self.assertEqual(stat.S_IMODE(app.lstat().st_mode), 0o644)

    def test_prior_template_requires_exact_manifest_digest(self):
        inst = self.installer
        name = inst.APP_DESKTOP
        template = (inst.ROOT / "prefix" / name).read_bytes() + b"# prior version\n"
        digest = "file:" + hashlib.sha256(template).hexdigest()
        self.known["old"][name.as_posix()] = digest
        self.save(inst)
        installed = inst.PREFIX / name
        installed.parent.mkdir(parents=True)
        old = template.replace(b"/__PROKYON_PREFIX__", str(inst.PREFIX).encode())
        installed.write_bytes(old)
        prior = inst.ROOT / "known-launchers.json"
        for templates in ({}, {digest: template.decode() + "# edit"}):
            prior.write_text(json.dumps(templates))
            with self.assertRaisesRegex(SystemExit, "different installed file"):
                self.install()
            self.assertEqual(installed.read_bytes(), old)
        prior.write_text(json.dumps({digest: template.decode()}))
        self.install()
        self.assertNotIn(b"# prior version", installed.read_bytes())
        with contextlib.redirect_stdout(io.StringIO()):
            inst.rollback()
        self.assertEqual(installed.read_bytes(), old)

    def test_pq_child_environment(self):
        main = runpy.run_path(Path(__file__).with_name("prokyon-pq"))["main"]
        prepare = mock.Mock()
        session = {
            "HOME": str(self.installer.ROOT),
            "XDG_RUNTIME_DIR": str(self.installer.ROOT / "runtime"),
            "DBUS_SESSION_BUS_ADDRESS": "unix:path=/synthetic",
        }
        clean = {"LANG": "C.UTF-8", "PATH": "/usr/bin:/bin"}
        with (
            mock.patch.dict(os.environ, {**session, "UNRELATED": "ignore"}, clear=True),
            mock.patch.dict(main.__globals__, prepare_exec=prepare),
            mock.patch.object(subprocess, "Popen") as run,
            mock.patch.object(os, "execve", side_effect=SystemExit) as execute,
            mock.patch.object(sys.stdin, "isatty", return_value=False),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            run.return_value.wait.return_value = 0
            self.assertEqual(main(["desktop"]), 0)
            self.assertEqual([c.kwargs["env"] for c in run.call_args_list], [clean, clean])
            with self.assertRaises(SystemExit):
                main(["demo"])
            self.assertEqual(execute.call_args.args[2], clean)
            with self.assertRaises(SystemExit):
                main(["recovery", "--tpm"])
            self.assertEqual(execute.call_args.args[2], {**clean, **session})
            self.assertEqual(prepare.call_args_list, [mock.call(interactive=False)] * 2)
            self.assertEqual(run.call_count, 2)
            for call in run.call_args_list:
                self.assertTrue(call.kwargs["close_fds"])
                self.assertEqual(call.kwargs["stdin"], subprocess.DEVNULL)

    def test_approved_upgrade(self):
        self.put(self.app, b"previous")
        self.install()
        self.assertEqual(self.app.read_bytes(), b"new")
        saved = self.installer.backup_path(self.installer.APP, self.exec_print(b"previous"))
        self.assertEqual(saved.read_bytes(), b"previous")
        self.assertIn("updated 0.", self.install())

    def test_other_version_stops_before_changes(self):
        self.put(self.app, b"custom")
        with self.assertRaisesRegex(SystemExit, "different installed file"):
            self.install()
        self.assertEqual(self.app.read_bytes(), b"custom")
        self.assertFalse((self.installer.PREFIX / "opt").exists())
        self.assertFalse((self.app.parent / "prokyon").is_symlink())

    def test_backup_conflict_stops_before_changes(self):
        self.put(self.app, b"previous")
        saved = self.installer.backup_path(self.installer.APP, self.exec_print(b"previous"))
        self.put(saved, b"other")
        with self.assertRaisesRegex(SystemExit, "backup conflict"):
            self.install()
        self.assertEqual(self.app.read_bytes(), b"previous")
        self.assertFalse(self.tool.exists())

    def test_known_inventory_upgrade_only(self):
        inst = self.installer
        record = inst.RELEASE / "RECORD"
        old_print = "file:" + hashlib.sha256(b"old metadata").hexdigest()
        self.known["old"][record.as_posix()] = old_print
        origin = inst.ROOT / "prefix" / record
        self.put(origin, b"new metadata")
        origin.chmod(0o600)
        self.save(inst)
        installed = inst.PREFIX / record
        self.put(installed, b"other metadata")
        installed.chmod(0o600)
        with self.assertRaisesRegex(SystemExit, "different installed file"):
            self.install()
        self.assertFalse(self.app.exists())
        installed.write_bytes(b"old metadata")
        self.install()
        self.assertEqual(installed.read_bytes(), b"new metadata")
        backup = inst.backup_path(record, old_print)
        self.assertEqual(backup.read_bytes(), b"old metadata")

    def test_dry_run_lists_changes_and_writes_nothing(self):
        with contextlib.redirect_stdout(io.StringIO()) as log:
            self.installer.main(["--dry-run"])
        self.assertIn(f"add    {self.app}", log.getvalue())
        self.assertFalse(self.installer.PREFIX.exists())
        self.upgradeable()
        extra = self.installer.PREFIX / self.installer.RELEASE / "mine"
        self.put(extra, b"mine")
        before = self.snapshot()
        with contextlib.redirect_stdout(io.StringIO()) as log:
            self.installer.main(["--dry-run"])
        self.assertIn(f"update {self.app}", log.getvalue())
        self.assertIn(f"leave alone {extra}", log.getvalue())
        self.assertEqual(self.snapshot(), before)
        self.assertFalse((self.installer.PREFIX / self.installer.STATE).exists())

    def test_every_unknown_edit_is_reported(self):
        self.put(self.app, b"custom")
        self.put(self.tool, b"custom too")
        before = self.snapshot()
        with self.assertRaises(SystemExit) as stopped:
            self.install()
        self.assertIn(str(self.app), str(stopped.exception))
        self.assertIn(str(self.tool), str(stopped.exception))
        self.assertEqual(self.snapshot(), before)

    def test_failure_restores_previous_files(self):
        self.upgradeable()
        before = self.snapshot()
        with self.interrupt(after=1), self.assertRaises(KeyboardInterrupt):
            self.install()
        self.assertEqual(self.snapshot(), before)
        self.assertFalse((self.installer.PREFIX / self.installer.JOURNAL).exists())
        self.install()
        self.assertEqual(self.app.read_bytes(), b"new")

    def killed_install(self):
        """Stop part way with no chance to clean up, as after a power loss."""
        self.upgradeable()
        before = self.snapshot()
        with (
            self.interrupt(after=1),
            mock.patch.object(self.installer, "restore", side_effect=OSError),
            self.assertRaises(OSError),
        ):
            self.install()
        self.assertEqual(self.tool.read_bytes(), b"runtime")
        self.assertEqual(self.app.read_bytes(), b"previous")
        return before

    def test_resume_then_rollback_reaches_original(self):
        before = self.killed_install()
        self.install()
        self.assertEqual(self.app.read_bytes(), b"new")
        self.assertIn("updated 0.", self.install())
        with contextlib.redirect_stdout(io.StringIO()):
            self.installer.rollback()
        self.assertEqual(self.snapshot(), before)

    def test_rollback_of_interrupted_install(self):
        before = self.killed_install()
        with contextlib.redirect_stdout(io.StringIO()):
            self.installer.rollback()
        self.assertEqual(self.snapshot(), before)

    def test_other_package_waits_for_interrupted_install(self):
        self.killed_install()
        self.put(self.origin, b"newer")
        self.save(self.installer)
        with self.assertRaisesRegex(SystemExit, "was interrupted"):
            self.install()
        self.assertEqual(self.app.read_bytes(), b"previous")

    def test_rollback_preserves_later_edits(self):
        self.upgradeable()
        self.install()
        self.app.write_bytes(b"edited")
        before = self.snapshot()
        with self.assertRaisesRegex(SystemExit, "different installed file"):
            self.installer.rollback()
        self.assertEqual(self.snapshot(), before)

    def test_missing_execute_bit_in_payload(self):
        self.origin.chmod(0o600)
        with self.assertRaisesRegex(SystemExit, "manifest"):
            self.install()
        self.assertFalse(self.installer.PREFIX.exists())

    def test_lab_hidden_after_upgrade_preserves_original_and_refuses_edits(self):
        inst = self.installer
        source = inst.ROOT / "prefix"
        icon = Path("share/icons/hicolor/scalable/apps/prokyon-pq.svg")
        for name in (inst.LAB_DESKTOP, icon):
            entry = source / name
            self.put(entry, Path(__file__).with_name(name.name).read_bytes())
            entry.chmod(0o600)
        self.save(inst)
        template = (source / inst.LAB_DESKTOP).read_bytes()
        new = template.replace(b"/__PROKYON_PREFIX__", str(inst.PREFIX).encode())
        self.assertIn(b"\nIcon=prokyon-pq\n", new)
        self.assertIn(b"\nNoDisplay=true\n", new)
        visible = template.replace(b'"/__PROKYON_PREFIX__/bin/prokyon-pq"', b"prokyon-pq")
        visible = visible.replace(b"NoDisplay=true\n", b"")
        old = visible.replace(b"Icon=prokyon-pq\n", b"Icon=prokyon-personal\n")
        self.known["old"][inst.LAB_DESKTOP.as_posix()] = (
            "file:" + hashlib.sha256(old).hexdigest()
        )
        inst.INTERIM = {
            inst.LAB_DESKTOP.as_posix(): {
                "file:" + hashlib.sha256(visible).hexdigest()
            }
        }
        self.save(inst)
        installed = inst.PREFIX / inst.LAB_DESKTOP
        self.put(installed, old + b"# local edit\n")
        installed.chmod(0o600)
        with self.assertRaisesRegex(SystemExit, "different installed file"):
            self.install()
        self.assertFalse((inst.PREFIX / icon).exists())
        for previous in (old, visible):
            installed.write_bytes(previous)
            prior = inst.fingerprint(installed)
            self.install()
            backup = inst.backup_path(inst.LAB_DESKTOP, prior)
            self.assertEqual(backup.read_bytes(), previous)
            self.assertEqual(installed.read_bytes(), new)
        self.assertEqual((inst.PREFIX / icon).read_bytes(), (source / icon).read_bytes())
        self.assertIn("updated 0.", self.install())

    def test_missing_execute_bit_in_existing_install(self):
        self.put(self.app, b"new")
        self.app.chmod(0o600)
        with self.assertRaisesRegex(SystemExit, "different installed file"):
            self.install()
        self.assertFalse(self.tool.exists())


if __name__ == "__main__":
    unittest.main()
