#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test QML shutdown during pre-init onboarding and wallet startup loading."""

import os
import signal
import subprocess
import time
from qml_process_checks import (
    check_gui_exit,
    report_gui_failure,
)
from qml_scenarios import (
    run_scenarios,
    scenario,
)
from qml_test_harness import (
    QmlTestHarness,
    TEST_MOTION_ARGS,
    qml_qpa_platform,
    qsettings_sandbox_args,
)
from qml_wallet_test_lib import (
    WalletFlowHarness,
    find_bitcoind,
    rpc_call,
    wait_for_rpc,
)


STARTUP_WALLET_COUNT = 8
STARTUP_KEYPOOL_SIZE = 100
SHUTDOWN_TIMEOUT_SECS = 30


def start_node(datadir):
    process = subprocess.Popen(
        [find_bitcoind(), f"-datadir={datadir}"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    return process


def stop_node(process, rpc_port):
    if process.poll() is not None:
        return
    try:
        rpc_call(rpc_port, "stop")
    except Exception:
        process.send_signal(signal.SIGTERM)
    try:
        process.wait(timeout=SHUTDOWN_TIMEOUT_SECS)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


def create_load_on_startup_wallets(harness, prefix):
    # Keep eight real startup loads, without deriving the default 8,000 keys
    # per wallet. Under sanitizers that work can exceed the shutdown timeout.
    with open(os.path.join(harness.gui_datadir, "bitcoin.conf"), "a", encoding="utf8") as conf:
        conf.write(f"keypool={STARTUP_KEYPOOL_SIZE}\n")
    process = start_node(harness.gui_datadir)
    try:
        wait_for_rpc(harness.gui_rpc_port)
        for index in range(STARTUP_WALLET_COUNT):
            rpc_call(
                harness.gui_rpc_port,
                "createwallet",
                {
                    "wallet_name": f"{prefix}_{index}",
                    "load_on_startup": True,
                },
            )
    finally:
        stop_node(process, harness.gui_rpc_port)


def wait_for_process_exit(process, description, socket_path):
    deadline = time.time() + SHUTDOWN_TIMEOUT_SECS
    while time.time() < deadline:
        if process.poll() is not None:
            _, stderr = process.communicate()
            check_gui_exit(process.returncode, stderr.decode("utf-8", errors="replace"), socket_path=socket_path)
            return process.returncode
        time.sleep(0.25)
    raise TimeoutError(f"GUI did not exit after {description}")


def debug_log_path(harness):
    return os.path.join(harness.gui_datadir, "regtest", "debug.log")


def debug_log_size(harness):
    path = debug_log_path(harness)
    if not os.path.isfile(path):
        return 0
    return os.path.getsize(path)


def read_debug_log(harness, offset=0):
    path = debug_log_path(harness)
    if not os.path.isfile(path):
        return ""
    with open(path, "r", encoding="utf8", errors="replace") as log_file:
        if offset > 0:
            log_file.seek(offset)
        return log_file.read()


def wait_for_startup_initialization(harness, process, baseline_log_offset):
    # Poll promptly so close/quit/SIGINT usually interrupts wallet loading in
    # flight without adding a production pause hook. Deterministic mid-init
    # interruption ordering is covered by test_qmlinitexecutor_api.cpp; this
    # functional test covers the whole-process startup/shutdown lifecycle,
    # real SIGINT delivery, clean stderr, and sanitizer exit.
    deadline = time.time() + SHUTDOWN_TIMEOUT_SECS
    while time.time() < deadline:
        if process.poll() is not None:
            raise RuntimeError(
                f"GUI exited before startup could be interrupted, return code {process.returncode}"
            )

        debug_log = read_debug_log(harness, baseline_log_offset)
        if (
            "init message: Loading wallet" in debug_log
            or "Wallet completed loading" in debug_log
        ):
            return

        time.sleep(0.01)

    raise TimeoutError("Timed out waiting for GUI startup initialization")


def start_gui_without_driver(harness):
    env = dict(os.environ)
    env["QT_QPA_PLATFORM"] = qml_qpa_platform()
    settings_args = qsettings_sandbox_args(env, harness.config_home)
    args = [
        harness.gui_binary,
        f"-datadir={harness.gui_datadir}",
        f"-test-automation={harness.socket_path}",
    ] + TEST_MOTION_ARGS + settings_args + [
        "-qml_onboarded=1",
        "-logtimemicros",
        "-debug",
        "-debugexclude=leveldb",
        "-nolisten",
    ]
    harness.gui_process = subprocess.Popen(
        args,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )


def case_close_preinit_onboarding(native_quit=False):
    harness = QmlTestHarness(
        use_datadir_arg=False,
        reset_settings=True,
        start_onboarded=False,
        extra_args=["-regtest"],
    )
    try:
        harness.start()
        harness.driver.wait_for_page("onboardingCover", timeout_ms=5000)
        if native_quit:
            harness.driver.request_quit()
        else:
            harness.driver.close_window()
        wait_for_process_exit(harness.process, "closing pre-init onboarding", harness.socket_path)
    except BaseException:
        report_gui_failure(harness.process, "closing pre-init onboarding")
        raise
    finally:
        harness.stop()


def case_close_window_during_load_on_startup(native_quit=False):
    harness = WalletFlowHarness("qml_shutdown_close")
    try:
        create_load_on_startup_wallets(harness, "shutdown_close")
        baseline_log_offset = debug_log_size(harness)
        harness.start_gui()
        wait_for_startup_initialization(harness, harness.gui_process, baseline_log_offset)

        gui = harness.driver
        if native_quit:
            gui.request_quit()
        else:
            gui.close_window()
        gui.wait_for_page("shutdownPage", timeout_ms=5000)

        return_code = wait_for_process_exit(harness.gui_process, "closing during load_on_startup", harness.socket_path)
        assert return_code == 0, f"Expected GUI exit code 0, got {return_code}"
    except BaseException:
        report_gui_failure(harness.gui_process, "closing during load_on_startup")
        raise
    finally:
        harness.stop()


def case_sigint_during_load_on_startup():
    harness = WalletFlowHarness("qml_shutdown_sigint")
    try:
        create_load_on_startup_wallets(harness, "shutdown_sigint")
        baseline_log_offset = debug_log_size(harness)
        start_gui_without_driver(harness)

        wait_for_startup_initialization(harness, harness.gui_process, baseline_log_offset)
        harness.gui_process.send_signal(signal.SIGINT)

        return_code = wait_for_process_exit(harness.gui_process, "SIGINT during load_on_startup", harness.socket_path)
        assert return_code == 0, f"Expected GUI exit code 0 after SIGINT, got {return_code}"
    except BaseException:
        report_gui_failure(harness.gui_process, "SIGINT during load_on_startup")
        raise
    finally:
        harness.stop()


if __name__ == "__main__":
    raise SystemExit(run_scenarios('GUI normal and interrupted startup shutdowns', [
        scenario("onboarding-close", 2, case_close_preinit_onboarding),
        scenario("onboarding-quit", 2, case_close_preinit_onboarding, native_quit=True),
        scenario("wallet-loading-close", 4, case_close_window_during_load_on_startup),
        scenario("wallet-loading-quit", 4, case_close_window_during_load_on_startup, native_quit=True),
        scenario("wallet-loading-sigint", 4, case_sigint_during_load_on_startup),
    ]))
