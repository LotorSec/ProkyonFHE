"""Offline checks of the recovery worker's systemd-creds contract."""

import base64
import subprocess
from unittest.mock import Mock

import pytest

from prokyon import tpm
from prokyon.providers import Refused, encode

CONTEXT = bytes(range(48))
SEED = bytes(range(63)) + b"\n"
PAYLOAD = encode([b"PQT1", CONTEXT, SEED])
SCOPED = bytes.fromhex("2a1f877a4275431ab3f9ed1f5d8f6601")
SCOPED_WITH_PK = bytes.fromhex("16e492949f94400286758f94b7c52bc7")
BLOB = SCOPED + bytes(1000)


@pytest.fixture(autouse=True)
def cli(monkeypatch):
    run = Mock()
    monkeypatch.setattr(tpm.subprocess, "run", run)
    return run


@pytest.mark.parametrize("profile", [SCOPED, SCOPED_WITH_PK], ids=["plain", "with-pk"])
def test_user_scoped_pipe_contract(cli, profile):
    blob = profile + bytes(1000)
    cli.side_effect = [
        subprocess.CompletedProcess([], 0, base64.encodebytes(blob)),
        subprocess.CompletedProcess([], 0, PAYLOAD),
    ]
    assert tpm.seal(CONTEXT, SEED) == blob
    assert tpm.unseal(CONTEXT, blob) == SEED

    assert cli.call_count == 2
    for call, command, option, data in (
        (cli.call_args_list[0], "encrypt", "--with-key=host+tpm2", PAYLOAD),
        (cli.call_args_list[1], "decrypt", "--refuse-null", base64.b64encode(blob)),
    ):
        (argv,) = call.args
        assert argv[0] == "/usr/bin/systemd-creds"
        assert argv[-3:] == [command, "-", "-"]
        assert sorted(argv[1:-3]) == sorted(
            [
                "--user",
                "--no-ask-password",
                "--newline=no",
                "--name=prokyon-recovery-" + CONTEXT.hex(),
                option,
            ]
        )
        assert call.kwargs == {
            "input": data,
            "cwd": "/",
            "env": {"LC_ALL": "C"},
            "stdout": subprocess.PIPE,
            "stderr": subprocess.DEVNULL,
            "close_fds": True,
            "check": False,
            "timeout": 15,
        }


def test_context_mismatch_despite_successful_decryption(cli):
    other = CONTEXT[:-1] + b"X"
    cli.return_value = subprocess.CompletedProcess([], 0, PAYLOAD)
    with pytest.raises(Refused):
        tpm.unseal(other, BLOB)
    assert "--name=prokyon-recovery-" + other.hex() in cli.call_args.args[0]


@pytest.mark.parametrize(
    "blob",
    [
        pytest.param(b"", id="empty"),
        pytest.param(SCOPED, id="header-only"),
        pytest.param(SCOPED + bytes(tpm.LIMIT), id="oversize"),
        pytest.param(bytes(16) + BLOB, id="unknown"),
        pytest.param(
            bytes.fromhex("55b9ed1d38594d43a8319d2ebb332ac6") + bytes(1000),
            id="host-only",
        ),
        pytest.param(
            bytes.fromhex("058469daf6f54324800549da0f8ea2fb") + bytes(1000), id="null"
        ),
        pytest.param(
            bytes.fromhex("d4062dfb71ad4c86804b40ef1180f1fc") + bytes(1000),
            id="unscoped-tpm2",
        ),
        pytest.param(
            bytes.fromhex("1414258818a240cd900bce862db5c7b9") + bytes(1000),
            id="unscoped-host-tpm2",
        ),
    ],
)
def test_refuse_invalid_profile_in_both_directions(cli, blob):
    with pytest.raises(Refused):
        tpm.unseal(CONTEXT, blob)
    cli.assert_not_called()
    cli.return_value = subprocess.CompletedProcess([], 0, base64.b64encode(blob))
    with pytest.raises(Refused):
        tpm.seal(CONTEXT, SEED)
    cli.assert_called_once()


def test_invalid_inputs_never_reach_cli(cli):
    for context in (CONTEXT[:-1], CONTEXT + b"X", bytearray(CONTEXT)):
        with pytest.raises(Refused):
            tpm.seal(context, SEED)
        with pytest.raises(Refused):
            tpm.unseal(context, BLOB)
    for seed in (SEED[:-1], SEED + b"X", bytearray(SEED)):
        with pytest.raises(Refused):
            tpm.seal(CONTEXT, seed)
    with pytest.raises(Refused):
        tpm.unseal(CONTEXT, bytearray(BLOB))
    cli.assert_not_called()


@pytest.mark.parametrize(
    "result",
    [b"!" + base64.b64encode(BLOB), b" " * (2 * tpm.LIMIT) + base64.b64encode(BLOB)],
    ids=["invalid-character", "excessive-whitespace"],
)
def test_invalid_base64_or_excessive_output(cli, result):
    cli.return_value = subprocess.CompletedProcess([], 0, result)
    with pytest.raises(Refused):
        tpm.seal(CONTEXT, SEED)


@pytest.mark.parametrize(
    "result",
    [
        b"",
        PAYLOAD + b"X",
        encode([b"PQT2", CONTEXT, SEED]),
        encode([b"PQT1", CONTEXT, SEED[:-1]]),
        encode([b"PQT1", CONTEXT, SEED + b"X"]),
        encode([b"PQT1", CONTEXT, SEED, b"extra"]),
    ],
    ids=["empty", "trailing-data", "version", "short-seed", "long-seed", "extra-field"],
)
def test_invalid_decrypted_data(cli, result):
    cli.return_value = subprocess.CompletedProcess([], 0, result)
    with pytest.raises(Refused):
        tpm.unseal(CONTEXT, BLOB)


@pytest.mark.parametrize(
    "error",
    [OSError(), subprocess.TimeoutExpired("creds", 15), None],
    ids=["unavailable", "timeout", "nonzero-exit"],
)
@pytest.mark.parametrize(
    "operation,argument,output",
    [(tpm.seal, SEED, base64.b64encode(BLOB)), (tpm.unseal, BLOB, PAYLOAD)],
    ids=["seal", "unseal"],
)
def test_no_fallback_on_cli_failure(cli, operation, argument, output, error):
    cli.side_effect = error
    cli.return_value = subprocess.CompletedProcess([], 1, output)
    with pytest.raises(Refused):
        operation(CONTEXT, argument)
    cli.assert_called_once()
