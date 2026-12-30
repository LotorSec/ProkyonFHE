"""OpenSSH over private pipes, never a listening port. Temporary test identities only."""
from pathlib import Path
import json
import shlex
import subprocess
import sys
import tempfile

owner, worker, example = (Path(a).resolve() for a in sys.argv[1:4])
gpu = sys.argv[4:] == ["--gpu"]
with tempfile.TemporaryDirectory(prefix=".prokyon-ssh-test-", dir=Path.home()) as directory:
    d = Path(directory)
    for name in ("server", "client"):
        subprocess.run(["/usr/bin/ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-f", d / name], check=True)
    (d / "known_hosts").write_text("prokyon-test " + (d / "server.pub").read_text())
    # The server permits exactly one command. No interactive shell, network
    # listener, user environment, forwarding, or user configuration changes.
    command = ".local/bin/prokyon-worker" + (" --gpu" if gpu else "")
    (d / "dispatch").write_text(
        "#!/bin/sh\nset -eu\n" +
        f'test "$SSH_ORIGINAL_COMMAND" = {shlex.quote(command)}\n' +
        f"exec {shlex.quote(str(worker))}" + (" --gpu" if gpu else "") + "\n")
    (d / "dispatch").chmod(0o700)
    (d / "server.conf").write_text(f"""HostKey {d}/server
AuthorizedKeysFile {d}/client.pub
AuthenticationMethods publickey
PasswordAuthentication no
KbdInteractiveAuthentication no
UsePAM no
PermitTTY no
PermitUserRC no
DisableForwarding yes
ForceCommand {d}/dispatch
""")
    (d / "client.conf").write_text(f"""Host prokyon-test
    Hostname prokyon-test
    ProxyCommand /usr/bin/sshd -i -e -f {d}/server.conf 2>{d}/server.log
    UserKnownHostsFile {d}/known_hosts
    GlobalKnownHostsFile /dev/null
    IdentitiesOnly yes
    IdentityAgent none
    IdentityFile {d}/client
    LogLevel ERROR
""")
    (d / "client.conf").chmod(0o600)
    (d / "linked config").symlink_to(d / "client.conf")
    invocation = [owner, "--ssh-config", d / "linked config", "--ssh", "prokyon-test"]
    if gpu:
        invocation.append("--gpu")
    invocation.extend(["--", example])
    result = subprocess.run(invocation, capture_output=True, timeout=30)
    if result.returncode:
        print(result.stdout, result.stderr)
        if (d / "server.log").exists():
            print((d / "server.log").read_text()[:600])
        raise SystemExit(1)
    report = json.loads(result.stdout)
    assert report["verified"] and report["remote"] and report["gpu"] == gpu
    assert len(report["values"]) == 4 and all(abs(x-y) < 1e-6 for x,y in zip(report["values"], [33,17,33,117]))
    print("Verified SSH round trip on private pipes", report)
    (d / "known_hosts").write_text("")
    result = subprocess.run(invocation, capture_output=True, timeout=30)
    assert result.returncode != 0 and json.loads(result.stdout) == {"error": "worker"}
    print("Unrecognized host refused")
