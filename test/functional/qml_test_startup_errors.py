#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Exercise actual startup error windows and preserve a locked profile's choices."""

import fcntl
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def run_case(binary, case):
    with tempfile.TemporaryDirectory(prefix="qml-startup-errors-") as temporary:
        root = Path(temporary)
        data = root / "data"
        network = data / "regtest"
        network.mkdir(parents=True)
        settings = network / "settings.json"
        original = {"prune": 0, "qml_onboarded": False}
        settings.write_text(json.dumps(original), encoding="utf8")
        config = root / "bitcoin.conf"
        config.write_text("", encoding="utf8")
        args = [
            binary, "-regtest", "-disablewallet", "-listen=0", f"-conf={config}",
            f"-test-settings-dir={root / 'gui'}",
        ]
        expected = "Invalid combination"
        if case == "command-line-networks":
            args += [f"-datadir={data}", "-testnet"]
        elif case == "configured-network":
            args += [f"-datadir={data}"]
            config.write_text("testnet=1\n", encoding="utf8")
        elif case == "missing-configured-directory":
            config.write_text(f"datadir={root / 'missing'}\n", encoding="utf8")
            expected = "does not exist"
        elif case in ("missing-blocksdir", "file-blocksdir"):
            blocks = root / "blocks"
            if case == "file-blocksdir":
                blocks.touch()
            args += [f"-datadir={data}", f"-blocksdir={blocks}", "-qml_onboarded=0"]
            expected = "Specified blocks directory"
        else:
            args += [f"-datadir={data}", "-qml_onboarded=0"]
            expected = "Cannot obtain a lock"
        env = dict(
            os.environ, QT_QPA_PLATFORM="minimal", QT_QUICK_BACKEND="software",
            HOME=str(root), XDG_CONFIG_HOME=str(root / "config"),
        )
        with (network / ".lock").open("w") as lock:
            if case == "held-directory":
                fcntl.lockf(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            result = subprocess.run(args, cwd=root, env=env, capture_output=True, text=True, timeout=30)
        assert result.returncode == 0, (case, result.returncode, result.stderr)
        assert "STARTUP_ERROR:" in result.stderr and expected in result.stderr, result.stderr
        assert not (root / ".lock").exists(), "Startup locked the working directory"
        saved = json.loads(settings.read_text(encoding="utf8"))
        saved.pop("_warning_", None)
        assert saved == original, (case, saved)
        print(f"Passed: {case}")


def run_settings_recovery_case(binary, action, *, existing_backup=False, extra_args=()):
    label = f"settings-recovery-{action}"
    if existing_backup:
        label += "-existing-backup"
    if extra_args:
        label += "-" + "-".join(arg.lstrip("-") for arg in extra_args)
    with tempfile.TemporaryDirectory(prefix=f"qml-{label}-") as temporary:
        root = Path(temporary)
        data = root / "data"
        network = data / "regtest"
        network.mkdir(parents=True)
        settings = network / "settings.json"
        corrupt_bytes = b"{ not valid json !!!\n"
        settings.write_bytes(corrupt_bytes)
        prior_backup_bytes = b'{"good_backup": true}\n'
        prior_backup = network / "settings.json.bak"
        if existing_backup:
            prior_backup.write_bytes(prior_backup_bytes)
        config = root / "bitcoin.conf"
        config.write_text("", encoding="utf8")
        args = [
            binary, "-regtest", "-disablewallet", "-listen=0", f"-conf={config}",
            f"-datadir={data}", f"-test-settings-dir={root / 'gui'}",
            *extra_args,
        ]
        env = dict(
            os.environ,
            QT_QPA_PLATFORM="minimal",
            QT_QUICK_BACKEND="software",
            HOME=str(root),
            XDG_CONFIG_HOME=str(root / "config"),
            BITCOIN_QML_SETTINGS_RECOVERY_ACTION=action,
        )
        result = subprocess.run(args, cwd=root, env=env, capture_output=True, text=True, timeout=30)
        assert result.returncode == 0, (label, result.returncode, result.stderr)
        assert "SETTINGS_RECOVERY:" in result.stderr, result.stderr
        assert "settings.json" in result.stderr, result.stderr
        if action in ("quit", "close"):
            assert settings.read_bytes() == corrupt_bytes, "Quit/close must preserve unreadable settings.json bytes"
            backups = list(network.glob("settings.json*"))
            assert backups == [settings], f"Quit/close must not write backup files: {backups}"
        else:
            parsed = json.loads(settings.read_text(encoding="utf8"))
            assert isinstance(parsed, dict), parsed
            backups = sorted(p for p in network.glob("settings.json*") if p != settings)
            if existing_backup:
                expected_new_backup = network / "settings.json.bak.1"
                assert backups == [prior_backup, expected_new_backup], (
                    f"Expected prior backup and settings.json.bak.1, got {backups}"
                )
                assert prior_backup.read_bytes() == prior_backup_bytes, (
                    "Existing settings.json.bak must not be overwritten"
                )
                assert expected_new_backup.read_bytes() == corrupt_bytes, (
                    "New backup must preserve exact original corrupt bytes"
                )
            else:
                assert backups == [prior_backup], f"Expected settings.json.bak, got {backups}"
                assert prior_backup.read_bytes() == corrupt_bytes, (
                    "Backup must preserve exact original corrupt bytes"
                )
        print(f"Passed: {label}")


if __name__ == "__main__":
    for case in ("command-line-networks", "configured-network", "missing-configured-directory", "held-directory", "missing-blocksdir", "file-blocksdir"):
        run_case(sys.argv[1], case)
    for action in ("quit", "close", "reset"):
        run_settings_recovery_case(sys.argv[1], action)
    run_settings_recovery_case(sys.argv[1], "reset", existing_backup=True)
    run_settings_recovery_case(sys.argv[1], "reset", extra_args=("-test-motion=off",))
