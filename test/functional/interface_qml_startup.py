#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Bridge, onboarding, configuration sources and GUI reset process boundaries."""

import json
import os
import sys
import tempfile
import threading
import time
from pathlib import Path
from qml_driver import QmlDriverError
from qml_process_checks import check_gui_exit, unexpected_gui_stderr
from qml_scenarios import (
    gui_process,
    run_scenarios,
    scenario,
)
from qml_test_harness import (
    QmlTestHarness,
    assert_node_shell_visible,
    click_onboarding_button,
    complete_preinit_onboarding,
    dump_qml_tree,
    setup_datadir,
    walk_onboarding_to_connection,
)


def bridge_smoke():
    with gui_process(extra_args=["-disablewallet"]) as harness:
        gui = harness.driver
        objects = gui.list_objects()
        assert isinstance(objects, list)
        assert "mainPageStack" in {obj["objectName"] for obj in objects}
        assert gui.get_current_page()
        assert gui.get_property("mainPageStack", "objectName") == "mainPageStack"
        for action, messages in (
            (lambda: gui.click("nonExistentObject12345"), ("not found",)),
            (lambda: gui.get_property("mainPageStack", "completelyFakeProperty999"), ("not found", "error")),
            (lambda: gui.wait_for_page("pageDoesNotExist999", timeout_ms=500), ("timed out",)),
        ):
            try:
                action()
            except QmlDriverError as error:
                assert any(message in str(error).lower() for message in messages), str(error)
            else:
                raise AssertionError("The bridge must report an invalid request")


def onboarding_smoke():
    with gui_process(reset_settings=True, start_onboarded=False,
                     use_datadir_arg=False, extra_args=["-regtest", "-disablewallet"]) as harness:
        walk_onboarding_to_connection(harness.driver)
        click_onboarding_button(harness.driver, "onboardingConnectionButton")
        gui = harness.wait_for_main_window_reconnect()
        assert_node_shell_visible(gui)


def boot_mode(extra_args, config_disabled=False, settings_disabled=False, wallet_enabled=False):
    with tempfile.TemporaryDirectory(prefix="qml_boot_mode_") as tmpdir:
        datadir = setup_datadir(tmpdir)
        if config_disabled:
            config = Path(datadir) / "bitcoin.conf"
            config.write_text("disablewallet=1\n" + config.read_text(encoding="utf8"), encoding="utf8")
        if settings_disabled:
            settings = Path(datadir) / "regtest/settings.json"
            settings.parent.mkdir(parents=True, exist_ok=True)
            settings.write_text(json.dumps({"disablewallet": True}), encoding="utf8")
        with gui_process(tmpdir=tmpdir, datadir=datadir, extra_args=extra_args, cleanup=False) as harness:
            gui = harness.driver
            if wallet_enabled:
                gui.wait_for_page("desktopWalletsPage", timeout_ms=30000)
                gui.wait_for_object("walletBadge", timeout_ms=30000)
                assert not gui.object_exists("nodeRunner")
            else:
                gui.wait_for_page("nodeRunner", timeout_ms=30000)
                gui.click("nodeSettingsButton")
                gui.wait_for_page("settingsView")
                assert not gui.object_exists("settingsSidebar_wallet")
                objects = {entry["objectName"] for entry in gui.list_objects()}
                unexpected = {
                    "createWalletWizard",
                    "createWalletIntroPage",
                    "walletBadge",
                    "desktopWalletsActivityTab",
                    "desktopWalletSettingsTabButton",
                } & objects
                assert not unexpected, f"Wallet UI should not be instantiated in -disablewallet mode: {sorted(unexpected)}"
            for context_property in ("walletManager", "walletListModel"):
                assert gui.get_context_property(context_property)["exists"] == wallet_enabled, context_property


def run_case(action):
    if not hasattr(os, "mkfifo"):
        print("SKIPPED: blocking config-read scenarios require POSIX FIFOs")
        return 77
    harness = QmlTestHarness(extra_args=["-regtest", "-disablewallet", "-qml_onboarded=0"])
    release = threading.Event()
    reading = threading.Event()
    writer_errors = []
    writer = None
    try:
        harness.start()
        gui = harness.driver
        walk_onboarding_to_connection(gui)

        config = Path(harness.datadir) / "bitcoin.conf"
        contents = config.read_text(encoding="utf8")
        restored_config = config.with_suffix(".ready")
        restored_config.write_text(contents, encoding="utf8")
        config.unlink()
        os.mkfifo(config)

        def serve_config():
            try:
                with config.open("w", encoding="utf8") as stream:
                    reading.set()
                    if not release.wait(30):
                        raise TimeoutError("Startup did not release the blocked config read")
                    # The current read uses the FIFO; subsequent startup reads
                    # use the regular file again.
                    restored_config.replace(config)
                    stream.write(contents)
            except Exception as error:
                writer_errors.append(error)

        writer = threading.Thread(target=serve_config, daemon=True)
        writer.start()
        gui.click("onboardingConnectionButton")
        assert reading.wait(10), "Startup never read the selected data directory's config"
        gui.sock.settimeout(5)
        assert gui.get_property("preInitStartupOverlay", "visible")
        assert gui.get_property("preInitStartupBusyIndicator", "running")
        if action == "quit":
            gui.request_quit()
        elif action == "close":
            gui.close_window()
        assert harness.process.poll() is None, "GUI exited before its worker finished"

        release.set()
        writer.join(timeout=10)
        assert not writer.is_alive(), "Config writer did not finish"
        assert not writer_errors, writer_errors

        if action == "finish":
            gui = harness.wait_for_main_window_reconnect()
            assert_node_shell_visible(gui)
            gui.request_quit()
        harness.process.wait(timeout=30)
        _, stderr = harness.process.communicate(timeout=5)
        check_gui_exit(harness.process.returncode, stderr.decode("utf8", errors="replace"), socket_path=harness.socket_path)
    finally:
        release.set()
        if writer is not None:
            writer.join(timeout=5)
        harness.stop()


def run_startup_error_case(action):
    with tempfile.TemporaryDirectory(prefix="qml-startup-<b>-") as tmpdir:
        harness = QmlTestHarness(tmpdir=tmpdir, extra_args=["-regtest", "-disablewallet", "-qml_onboarded=0"])
        try:
            harness.start()
            gui = harness.driver
            walk_onboarding_to_connection(gui)
            # Trigger a post-onboarding InitConfig error whose message includes
            # the <b> directory path; mid-onboarding .lock conflicts are handled
            # inline on OnboardingConnection instead of opening this popup.
            missing_blocks = Path(harness.datadir) / "missing-<b>-blocks"
            with (Path(harness.datadir) / "bitcoin.conf").open("a", encoding="utf8") as conf:
                conf.write(f"\nblocksdir={missing_blocks}\n")
            gui.click("onboardingConnectionButton")
            gui.wait_for_property("preInitStartupErrorPopup", "visible", True)
            message = gui.get_text("preInitStartupErrorMessage")
            assert "blocks directory" in message, message
            assert "<b>" in message, message
            text_format = gui.get_property("preInitStartupErrorMessage", "textFormat")
            assert text_format in (0, "PlainText"), text_format
            if action == "acknowledge":
                gui.click("preInitStartupErrorCloseButton")
            else:
                gui.close_window()
            _, stderr = harness.process.communicate(timeout=30)
            assert harness.process.returncode == (1 if action == "acknowledge" else 0), stderr.decode("utf8", errors="replace")
        finally:
            harness.stop()


def click_to_storage_location(gui):
    gui.wait_for_page("onboardingCover", timeout_ms=10000)
    for button, expected_page in [
        ("onboardingCoverButton", "onboardingStrengthen"),
        ("onboardingStrengthenButton", "onboardingBlockchain"),
        ("onboardingBlockchainButton", "onboardingBlockclock"),
        ("onboardingBlockclockButton", "onboardingStorageLocation"),
    ]:
        gui.wait_for_property(button, "enabled", True, timeout_ms=5000)
        gui.click(button)
        gui.wait_for_page(expected_page, timeout_ms=5000)


def select_custom_datadir(gui, datadir):
    gui.wait_for_page("onboardingStorageLocation", timeout_ms=5000)
    assert gui.invoke_property_object(
        "onboardingStorageLocation",
        "settingsModel",
        "selectCustomDataDir",
        [datadir],
    )
    gui.wait_for_property(
        "onboardingStorageLocationButton",
        "enabled",
        True,
        timeout_ms=10000,
    )


def click_to_connection(gui):
    gui.wait_for_property("onboardingStorageLocationButton", "enabled", True, timeout_ms=10000)
    gui.click("onboardingStorageLocationButton")
    gui.wait_for_page("onboardingStorageAmount", timeout_ms=5000)
    gui.wait_for_property("onboardingStorageAmountButton", "enabled", True, timeout_ms=10000)
    gui.click("onboardingStorageAmountButton")
    gui.wait_for_page("onboardingConnection", timeout_ms=5000)


def open_connection_settings(gui):
    gui.click("connectionSettingsButton")
    gui.wait_for_page("proxySettingsRow", timeout_ms=5000)


def open_proxy_settings(gui):
    gui.click("proxySettingsRow")
    gui.wait_for_page("proxySettingsPage", timeout_ms=5000)


def close_proxy_settings(gui):
    gui.wait_for_property("proxySettingsSaveButton", "enabled", True, timeout_ms=2000)
    gui.click("proxySettingsSaveButton")
    gui.wait_for_page("proxySettingsRow", timeout_ms=5000)


def close_connection_settings(gui):
    gui.click("onboardingConnectionSettingsCloseButton")
    gui.wait_for_property("onboardingConnectionSettingsPopup", "visible", False, timeout_ms=5000)
    gui.wait_for_page("onboardingConnectionButton", timeout_ms=5000)


def set_switch(gui, object_name, desired):
    if gui.get_property(object_name, "checked") != desired:
        gui.click(object_name)
        gui.wait_for_property(object_name, "checked", desired, timeout_ms=2000)


def load_settings(datadir):
    settings_path = os.path.join(datadir, "regtest", "settings.json")
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if os.path.exists(settings_path):
            with open(settings_path, encoding="utf8") as settings_file:
                return json.load(settings_file)
        time.sleep(0.1)
    raise AssertionError(f"Timed out waiting for {settings_path}")


def run_window_behavior_reset(hide_tray_icon):
    # Select regtest only through the harness's bitcoin.conf. An explicit
    # -regtest would let the early reset clear the right store and hide a
    # regression in the later reset after the configuration has been read.
    with tempfile.TemporaryDirectory(prefix="qml_reset_window_") as tmpdir:
        for phase in ("save", "reload", "reset"):
            with gui_process(
                tmpdir=tmpdir,
                reset_settings=phase == "reset",
                extra_args=["-disablewallet"],
                cleanup=False,
            ) as harness:
                gui = harness.driver
                if phase == "reset":
                    complete_preinit_onboarding(gui)
                    gui = harness.wait_for_main_window_reconnect()
                gui.wait_for_page("nodeSettingsButton", timeout_ms=30000)
                gui.click("nodeSettingsButton")
                # Pushing the settings view right after startup can take more
                # than 5 s on a slow CI runner.
                gui.wait_for_page("settingsSidebar_window-behavior", timeout_ms=30000)
                gui.click("settingsSidebar_window-behavior")
                gui.wait_for_page("windowBehaviorSettingsPage", timeout_ms=30000)

                # Write through the GUI so Qt chooses the platform's effective
                # organization and the redirected -test-settings-dir store.
                if phase == "save":
                    set_switch(gui, "showTrayIconSwitch", not hide_tray_icon)
                    set_switch(gui, "minimizeToTraySwitch", not hide_tray_icon)
                    set_switch(gui, "minimizeOnCloseSwitch", True)
                expected = {
                    "showTrayIconSwitch": phase == "reset" or not hide_tray_icon,
                    "minimizeToTraySwitch": phase != "reset" and not hide_tray_icon,
                    "minimizeOnCloseSwitch": phase != "reset",
                }
                for name, checked in expected.items():
                    actual = gui.get_property(name, "checked")
                    assert actual == checked, f"{phase}: {name} is {actual}, expected {checked}"

                gui.request_quit()
                harness.process.wait(timeout=30)


def complete_current_onboarding(harness):
    gui = harness.driver
    click_to_storage_location(gui)
    click_to_connection(gui)
    gui.click("onboardingConnectionButton")
    harness.wait_for_main_window_reconnect()


def qsettings_path(config_home, app_name="BitcoinCore-App-regtest"):
    org_dir = "bitcoincore.org" if sys.platform == "darwin" else "BitcoinCore"
    return os.path.join(config_home, org_dir, f"{app_name}.ini")


def read_qsettings(path):
    with open(path, encoding="utf8") as settings_file:
        return settings_file.read()


def qsettings_values(path):
    values = {}
    for line in read_qsettings(path).splitlines():
        if not line or line.startswith("["):
            continue
        key, value = line.split("=", 1)
        values[key] = value
    return values


def read_qsettings_for_datadir(config_home, datadir):
    settings_path = qsettings_path(config_home)
    settings_text = read_qsettings(settings_path)
    assert f"strDataDir={datadir}" in settings_text, settings_text
    return settings_text


def seed_qsettings(
    config_home,
    datadir,
    *,
    app_name="BitcoinCore-App-regtest",
    reset=True,
    sentinel=None,
):
    settings_path = qsettings_path(config_home, app_name)
    settings_dir = os.path.dirname(settings_path)
    os.makedirs(settings_dir, exist_ok=True)
    with open(settings_path, "w", encoding="utf8") as settings_file:
        settings_file.write("[General]\n")
        settings_file.write(f"strDataDir={datadir}\n")
        settings_file.write("language=es\n")
        settings_file.write(f"fReset={'true' if reset else 'false'}\n")
        settings_file.write("dark=true\n")
        settings_file.write("blockclocksize=0.4166666666666667\n")
        if sentinel is not None:
            settings_file.write(f"resetSentinel={sentinel}\n")
    return settings_path


def navigate_to_display_settings(gui):
    gui.wait_for_page("nodeSettingsButton", timeout_ms=30000)
    gui.click("nodeSettingsButton")
    gui.wait_for_property("settingsSidebar_display", "visible", True, timeout_ms=5000)
    gui.click("settingsSidebar_display")
    gui.wait_for_page("displaySettingsPage", timeout_ms=5000)
    gui.wait_for_page("displayLanguageRow", timeout_ms=5000)


def run_malformed_settings_reset_recovers():
    with tempfile.TemporaryDirectory(prefix="qml_malformed_reset_") as case_tmpdir:
        harness = QmlTestHarness(
            tmpdir=case_tmpdir,
            reset_settings=True,
            extra_args=["-regtest", "-disablewallet"],
        )
        network_dir = os.path.join(harness.datadir, "regtest")
        os.makedirs(network_dir, exist_ok=True)
        settings_path = os.path.join(network_dir, "settings.json")
        malformed_settings = "{not valid json"
        with open(settings_path, "w", encoding="utf8") as settings_file:
            settings_file.write(malformed_settings)

        gui = None
        try:
            harness.start()
            gui = harness.driver
            complete_current_onboarding(harness)
            settings = load_settings(harness.datadir)
            assert settings.get("qml_onboarded") is True, settings
            with open(settings_path + ".bak", encoding="utf8") as backup_file:
                assert backup_file.read() == malformed_settings
        except Exception:
            if gui is not None:
                dump_qml_tree(gui)
            raise
        finally:
            harness.stop(cleanup=False)


def run_malformed_settings_recovery_dialog(action):
    with tempfile.TemporaryDirectory(prefix=f"qml_recovery_{action}_") as case_tmpdir:
        harness = QmlTestHarness(
            tmpdir=case_tmpdir,
            extra_args=["-regtest", "-disablewallet"],
        )
        network_dir = os.path.join(harness.datadir, "regtest")
        os.makedirs(network_dir, exist_ok=True)
        settings_path = os.path.join(network_dir, "settings.json")
        malformed_settings = "{not valid json\n"
        with open(settings_path, "w", encoding="utf8") as settings_file:
            settings_file.write(malformed_settings)
        existing_backup_path = settings_path + ".bak"
        existing_backup = '{"existing": true}\n'
        if action == "reset":
            with open(existing_backup_path, "w", encoding="utf8") as backup_file:
                backup_file.write(existing_backup)

        gui = None
        try:
            harness.start()
            gui = harness.driver
            gui.wait_for_property("settingsRecoveryPopup", "visible", True, timeout_ms=10000)
            if action == "quit":
                gui.click("settingsRecoveryQuitButton")
                _, stderr = harness.process.communicate(timeout=30)
                assert harness.process.returncode == 1, stderr.decode("utf8", errors="replace")
                with open(settings_path, encoding="utf8") as settings_file:
                    assert settings_file.read() == malformed_settings
                assert not os.path.exists(existing_backup_path)
            else:
                gui.click("settingsRecoveryResetButton")
                gui = harness.wait_for_main_window_reconnect()
                assert_node_shell_visible(gui)
                # Verify no leaked quit event from the recovery dialog shuts
                # down the running app after MainWindow starts.
                time.sleep(2.0)
                assert harness.process.poll() is None, harness.process_output()
                assert gui.object_exists("mainPageStack")
                with open(existing_backup_path, encoding="utf8") as backup_file:
                    assert backup_file.read() == existing_backup
                with open(settings_path + ".bak.1", encoding="utf8") as backup_file:
                    assert backup_file.read() == malformed_settings
                settings = load_settings(harness.datadir)
                assert isinstance(settings, dict), settings
                gui.request_quit()
                harness.process.wait(timeout=30)
                _, stderr = harness.process.communicate(timeout=5)
                stderr_text = stderr.decode("utf8", errors="replace")
                assert harness.process.returncode == 0, (
                    f"GUI exited with status {harness.process.returncode}:\n{stderr_text}"
                )
                unexpected = [
                    line
                    for line in unexpected_gui_stderr(stderr_text, socket_path=harness.socket_path)
                    if line != "Settings file could not be read"
                ]
                assert not unexpected, "Unexpected GUI stderr:\n" + "\n".join(unexpected)
        except Exception:
            if gui is not None and harness.process and harness.process.poll() is None:
                dump_qml_tree(gui)
            raise
        finally:
            harness.stop(cleanup=False)


def run_untouched_legacy_store_does_not_block():
    with tempfile.TemporaryDirectory(prefix="qml_untouched_legacy_") as case_tmpdir:
        harness = QmlTestHarness(
            tmpdir=case_tmpdir,
            extra_args=["-disablewallet"],
        )
        legacy_path = os.path.join(
            harness.config_home,
            "Bitcoin",
            "Bitcoin-Qt-regtest.ini",
        )
        os.makedirs(legacy_path, exist_ok=True)
        marker_path = os.path.join(legacy_path, "untouched")
        with open(marker_path, "w", encoding="utf8") as marker_file:
            marker_file.write("keep")

        gui = None
        try:
            harness.start()
            gui = harness.driver
            gui.wait_for_page("nodeSettingsButton", timeout_ms=30000)
            assert read_qsettings(marker_path) == "keep"
        except Exception:
            if gui is not None:
                dump_qml_tree(gui)
            raise
        finally:
            harness.stop(cleanup=False)


def run_explicit_false_reset_preserves_qsettings():
    name = "command-line-zero"
    with tempfile.TemporaryDirectory(prefix="qml_false_reset_") as case_tmpdir:
        harness = QmlTestHarness(
            tmpdir=case_tmpdir,
            extra_args=[
                "-regtest",
                "-disablewallet",
                "-qml_onboarded=1",
                "-resetguisettings=0",
            ],
        )
        settings_path = seed_qsettings(
            harness.config_home,
            harness.datadir,
            reset=False,
            sentinel=name,
        )
        gui = None
        try:
            harness.start()
            gui = harness.driver
            gui.wait_for_page("nodeSettingsButton", timeout_ms=30000)
            harness.stop(cleanup=False)
            settings_text = read_qsettings(settings_path)
            assert f"strDataDir={harness.datadir}" in settings_text, settings_text
            assert "language=es" in settings_text, settings_text
            assert "fReset=false" in settings_text, settings_text
            assert f"resetSentinel={name}" in settings_text, settings_text
        except Exception:
            if gui is not None:
                dump_qml_tree(gui)
            raise
        finally:
            harness.stop(cleanup=False)


def run_resolved_network_reset_flag_shows_onboarding():
    with tempfile.TemporaryDirectory(prefix="qml_active_reset_") as case_tmpdir:
        seed_harness = QmlTestHarness(
            tmpdir=case_tmpdir,
            extra_args=["-disablewallet"],
        )
        active_qsettings_path = seed_qsettings(
            seed_harness.config_home,
            seed_harness.datadir,
            reset=True,
            sentinel="active-profile",
        )
        bootstrap_qsettings_path = seed_qsettings(
            seed_harness.config_home,
            seed_harness.datadir,
            app_name="BitcoinCore-App",
            reset=False,
            sentinel="bootstrap-profile",
        )
        original_active_qsettings = qsettings_values(active_qsettings_path)
        original_bootstrap_qsettings = qsettings_values(bootstrap_qsettings_path)

        harness = QmlTestHarness(
            datadir=seed_harness.datadir,
            use_datadir_arg=False,
            extra_args=["-disablewallet"],
        )
        gui = None
        try:
            harness.start()
            gui = harness.driver
            gui.wait_for_page("onboardingCover", timeout_ms=10000)
            gui.close_window()
            return_code = harness.process.wait(timeout=10)
            assert return_code == 0, harness.process_output()
            gui = None

            active_qsettings = qsettings_values(active_qsettings_path)
            assert active_qsettings == original_active_qsettings, active_qsettings
            bootstrap_qsettings = qsettings_values(bootstrap_qsettings_path)
            assert bootstrap_qsettings == original_bootstrap_qsettings, bootstrap_qsettings
        except Exception:
            if gui is not None:
                dump_qml_tree(gui)
            raise
        finally:
            harness.stop(cleanup=False)


def run_config_only_reset_resets_final_profile():
    with tempfile.TemporaryDirectory(prefix="qml_config_reset_") as case_tmpdir:
        harness = QmlTestHarness(
            tmpdir=case_tmpdir,
            extra_args=["-disablewallet"],
        )

        config_path = os.path.join(harness.datadir, "bitcoin.conf")
        with open(config_path, encoding="utf8") as config_file:
            config = config_file.read()
        with open(config_path, "w", encoding="utf8") as config_file:
            config_file.write("resetguisettings=1\n")
            config_file.write(config)

        network_dir = os.path.join(harness.datadir, "regtest")
        os.makedirs(network_dir, exist_ok=True)
        settings_path = os.path.join(network_dir, "settings.json")
        original_settings = {
            "qml_onboarded": True,
            "server": True,
            "proxy": "10.0.0.1:9050",
        }
        with open(settings_path, "w", encoding="utf8") as settings_file:
            json.dump(original_settings, settings_file)

        active_qsettings_path = seed_qsettings(
            harness.config_home,
            harness.datadir,
            reset=False,
            sentinel="active-profile",
        )
        bootstrap_qsettings_path = seed_qsettings(
            harness.config_home,
            harness.datadir,
            app_name="BitcoinCore-App",
            reset=False,
            sentinel="bootstrap-profile",
        )
        original_active_qsettings = qsettings_values(active_qsettings_path)
        original_bootstrap_qsettings = qsettings_values(bootstrap_qsettings_path)

        gui = None
        launched_harnesses = [harness]
        try:
            # Config-owned reset must be visible before InitConfig, and closing the
            # onboarding window must not mutate either settings store.
            harness.start()
            gui = harness.driver
            gui.wait_for_page("onboardingCover", timeout_ms=10000)
            assert gui.get_text("onboardingCoverButton") == "Iniciar"
            gui.close_window()
            return_code = harness.process.wait(timeout=10)
            assert return_code == 0, harness.process_output()
            harness.stop(cleanup=False)
            gui = None

            active_settings = qsettings_values(active_qsettings_path)
            assert active_settings == original_active_qsettings, active_settings

            bootstrap_settings = qsettings_values(bootstrap_qsettings_path)
            assert bootstrap_settings == original_bootstrap_qsettings, bootstrap_settings

            with open(settings_path, encoding="utf8") as settings_file:
                assert json.load(settings_file) == original_settings

            settings_backup_path = settings_path + ".bak"
            gui_backup_path = os.path.join(network_dir, "guisettings.ini.bak")
            assert not os.path.exists(settings_backup_path)
            assert not os.path.exists(gui_backup_path)

            # Completing onboarding applies the reset to the resolved regtest
            # profile, preserves the bootstrap datadir, and clears both fReset
            # buckets.
            first_completion = QmlTestHarness(
                datadir=harness.datadir,
                use_datadir_arg=False,
                extra_args=["-disablewallet"],
            )
            launched_harnesses.append(first_completion)
            first_completion.start()
            gui = first_completion.driver
            complete_current_onboarding(first_completion)
            first_completion.stop(cleanup=False)
            gui = None

            active_settings = read_qsettings(active_qsettings_path)
            assert f"strDataDir={harness.datadir}" in active_settings, active_settings
            assert "language=" not in active_settings, active_settings
            assert "resetSentinel=" not in active_settings, active_settings
            assert "fReset=false" in active_settings, active_settings

            bootstrap_settings = read_qsettings(bootstrap_qsettings_path)
            assert f"strDataDir={harness.datadir}" in bootstrap_settings, bootstrap_settings
            assert "language=es" in bootstrap_settings, bootstrap_settings
            assert "resetSentinel=bootstrap-profile" in bootstrap_settings, bootstrap_settings
            assert "fReset=false" in bootstrap_settings, bootstrap_settings

            with open(settings_path, encoding="utf8") as settings_file:
                reset_settings = json.load(settings_file)
            assert reset_settings.get("qml_onboarded") is True, reset_settings
            assert "server" not in reset_settings, reset_settings
            assert "proxy" not in reset_settings, reset_settings

            with open(settings_backup_path, encoding="utf8") as settings_backup_file:
                settings_backup = json.load(settings_backup_file)
            for key, value in original_settings.items():
                assert settings_backup.get(key) == value, settings_backup

            gui_backup = read_qsettings(gui_backup_path)
            assert "language=es" in gui_backup, gui_backup
            assert "resetSentinel=active-profile" in gui_backup, gui_backup
            assert "fReset=false" in gui_backup, gui_backup

            # A persistent config value must show onboarding on every launch, not
            # alternate with a silent reset. Cancelling that launch is still
            # non-mutating.
            settings_before_restart = load_settings(harness.datadir)
            active_before_restart = qsettings_values(active_qsettings_path)
            bootstrap_before_restart = qsettings_values(bootstrap_qsettings_path)
            restart = QmlTestHarness(
                datadir=harness.datadir,
                use_datadir_arg=False,
                extra_args=["-disablewallet"],
            )
            launched_harnesses.append(restart)
            restart.start()
            gui = restart.driver
            gui.wait_for_page("onboardingCover", timeout_ms=10000)
            gui.close_window()
            return_code = restart.process.wait(timeout=10)
            assert return_code == 0, restart.process_output()
            gui = None

            assert qsettings_values(active_qsettings_path) == active_before_restart
            assert qsettings_values(bootstrap_qsettings_path) == bootstrap_before_restart
            assert load_settings(harness.datadir) == settings_before_restart
        except Exception:
            if gui is not None:
                dump_qml_tree(gui)
            raise
        finally:
            for launched_harness in launched_harnesses:
                launched_harness.stop(cleanup=False)


def run_first_reset_onboarding(tmpdir, custom_datadir):
    harness = QmlTestHarness(
        use_datadir_arg=False,
        reset_settings=True,
        tmpdir=tmpdir,
        no_listen_arg=False,
        extra_args=["-regtest", "-disablewallet"],
    )
    seed_qsettings(harness.config_home, custom_datadir, reset=False)
    gui = None
    try:
        harness.start()
        gui = harness.driver
        gui.wait_for_page("onboardingCover", timeout_ms=10000)
        assert gui.get_text("onboardingCoverButton") == "Iniciar"
        click_to_storage_location(gui)
        select_custom_datadir(gui, custom_datadir)
        click_to_connection(gui)
        open_connection_settings(gui)

        set_switch(gui, "listenSwitch", False)
        set_switch(gui, "natpmpSwitch", True)
        set_switch(gui, "serverSwitch", True)
        open_proxy_settings(gui)
        set_switch(gui, "proxyEnableSwitch", True)
        gui.set_text("proxyAddressInput", "10.0.0.1:9050")
        gui.wait_for_property("proxySettingsPage", "draftProxyAddress", "10.0.0.1:9050", timeout_ms=2000)
        gui.wait_for_property("proxySettingsPage", "draftProxyValidationError", "", timeout_ms=2000)
        set_switch(gui, "torEnableSwitch", True)
        gui.set_text("torAddressInput", "127.0.0.1:9150")
        gui.wait_for_property("proxySettingsPage", "draftTorAddress", "127.0.0.1:9150", timeout_ms=2000)
        gui.wait_for_property("proxySettingsPage", "draftTorValidationError", "", timeout_ms=2000)
        close_proxy_settings(gui)
        close_connection_settings(gui)

        gui.click("onboardingConnectionButton")
        gui = harness.wait_for_main_window_reconnect()
        navigate_to_display_settings(gui)
        gui.wait_for_property("displayLanguageRow", "title", "Language", timeout_ms=5000)

        settings_text = read_qsettings_for_datadir(harness.config_home, custom_datadir)
        assert "language=es" not in settings_text, settings_text
        assert "language=" not in settings_text, settings_text
        assert "fReset=false" in settings_text, settings_text

        settings = load_settings(custom_datadir)
        # Turning listening off before enabling the proxy is an explicit
        # choice that must survive removing the proxy on a later launch.
        assert settings.get("listen") is False, settings
        assert "natpmp" not in settings, settings
        assert settings.get("server") is True, settings
        assert settings.get("proxy") == "10.0.0.1:9050", settings
        assert settings.get("onion") == "127.0.0.1:9150", settings
    except Exception:
        if gui is not None:
            dump_qml_tree(gui)
        raise
    finally:
        harness.stop(cleanup=False)


def run_second_reset_onboarding(tmpdir, custom_datadir):
    harness = QmlTestHarness(
        use_datadir_arg=False,
        reset_settings=True,
        tmpdir=tmpdir,
        no_listen_arg=False,
        extra_args=["-regtest", "-disablewallet"],
    )
    gui = None
    try:
        harness.start()
        gui = harness.driver
        click_to_storage_location(gui)
        select_custom_datadir(gui, custom_datadir)
        click_to_connection(gui)
        open_connection_settings(gui)

        assert gui.get_property("listenSwitch", "checked") is True
        assert gui.get_property("natpmpSwitch", "checked") is True
        assert gui.get_property("serverSwitch", "checked") is False
        open_proxy_settings(gui)
        assert gui.get_property("proxyEnableSwitch", "checked") is False
        assert gui.get_property("torEnableSwitch", "checked") is False
    except Exception:
        if gui is not None:
            dump_qml_tree(gui)
        raise
    finally:
        harness.stop(cleanup=False)


def reset_onboarding_connection():
    with tempfile.TemporaryDirectory(prefix="qml_reset_") as directory:
        datadir = os.path.join(directory, "custom-data-dir")
        os.makedirs(datadir)
        run_first_reset_onboarding(directory, datadir)
        run_second_reset_onboarding(directory, datadir)


if __name__ == "__main__":
    raise SystemExit(run_scenarios('GUI startup and configuration process scenarios', [
        scenario("bridge-protocol", 1, bridge_smoke, attachable=True),
        scenario("onboarding", 2, onboarding_smoke),
        scenario("blocked-startup-finish", 2, run_case, "finish"),
        scenario("blocked-startup-quit", 2, run_case, "quit"),
        scenario("blocked-startup-close", 2, run_case, "close"),
        scenario("startup-error-acknowledge", 2, run_startup_error_case, "acknowledge"),
        scenario("startup-error-close", 2, run_startup_error_case, "close"),
        scenario("disablewallet-cli", 2, boot_mode, ["-disablewallet"]),
        scenario("disablewallet-config", 2, boot_mode, [], config_disabled=True),
        scenario("disablewallet-settings", 2, boot_mode, [], settings_disabled=True),
        scenario("reset-window-with-tray", 2, run_window_behavior_reset, hide_tray_icon=False),
        scenario("reset-window-without-tray", 2, run_window_behavior_reset, hide_tray_icon=True),
        scenario("malformed-settings-reset", 2, run_malformed_settings_reset_recovers),
        scenario("settings-recovery-quit", 2, run_malformed_settings_recovery_dialog, "quit"),
        scenario("settings-recovery-reset", 2, run_malformed_settings_recovery_dialog, "reset"),
        scenario("untouched-legacy-store", 2, run_untouched_legacy_store_does_not_block),
        scenario("explicit-false-reset", 2, run_explicit_false_reset_preserves_qsettings),
        scenario("resolved-network-reset", 2, run_resolved_network_reset_flag_shows_onboarding),
        scenario("config-only-reset", 2, run_config_only_reset_resets_final_profile),
        scenario("reset-onboarding-connection", 2, reset_onboarding_connection),
        scenario("wallet-cli-override", 4, boot_mode, ["-disablewallet=0"], config_disabled=True, wallet_enabled=True),
    ]))
