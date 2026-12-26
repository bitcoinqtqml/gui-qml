#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Payment import happy paths, command-line URI delivery, and argument security.

Desktop URI handlers pass the URI to the application as a command line
argument, so a crafted bitcoin: URI can append further arguments, and Qt parses
the command line before Bitcoin Core does. See
https://achow101.com/2021/02/0.18-uri-vuln.

Each command-line security case appends a Qt option to an otherwise valid
command line and asserts that the application rejects it, which it can only do
if Qt left the option alone. -platformpluginpath, the option used by the
original attack, is not usable as a probe because an unreachable plugin path
stalls startup whether or not Qt read it.

Two rejection paths are covered. Without a URI in front, the option reaches
ArgsManager and is reported as an invalid parameter. Behind a URI it never
gets that far: ArgsManager stops option parsing at the first loose token and
moves the remainder into m_command, so the option is reported by the loose
token check instead. Both paths must hold, because a desktop URI handler puts
the crafted URI ahead of everything an attacker appends to it.
"""

from http.server import BaseHTTPRequestHandler, HTTPServer
import os
import signal
import subprocess
import tempfile
import threading
import time
from pathlib import Path
from urllib.parse import quote
from qml_scenarios import (
    run_scenarios,
    scenario,
)
from qml_smoke_lib import wallet_scenario
from qml_test_harness import (
    TEST_MOTION_ARGS,
    QmlTestHarness,
    find_gui_binary,
    qml_qpa_platform,
    qsettings_sandbox_args,
    setup_datadir,
)
from qml_wallet_test_lib import (
    rpc_call,
    wait_for_rpc,
)


# Minimum time to wait for the parser error of a run that must be rejected.
MIN_STARTUP_BUDGET = 15.0

# Multiple of a healthy startup used as the budget for runs that must be rejected.
STARTUP_BUDGET_FACTOR = 3.0

# A syntactically valid URI, used only as the token that precedes an injected
# option. It is never applied: startup stops at the command line check.
PROBE_URI = "bitcoin:bcrt1qw508d6qejxtdg4y5r3zarvary0c5xw7kygt080?amount=0.1"

# Valid on mainnet, rejected by the address decoder under regtest.
MAINNET_ADDRESS = "bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4"
REVIEW_POPUP = "sendPaymentRequestReviewPopup"


def launch(tmpdir, injected_args):
    """Launch the app with injected_args appended to a valid command line.

    Output goes to a file rather than a pipe so that it can be read while the
    process is still running.
    """
    datadir = setup_datadir(tmpdir)
    socket_path = os.path.join(tmpdir, "test_bridge.sock")
    home_dir = os.path.join(tmpdir, "home")
    os.makedirs(home_dir, exist_ok=True)

    env = dict(os.environ)
    env["QT_QPA_PLATFORM"] = qml_qpa_platform()
    env["HOME"] = home_dir
    settings_args = qsettings_sandbox_args(env, os.path.join(tmpdir, "config"))

    args = [
        find_gui_binary(),
        f"-datadir={datadir}",
        f"-test-automation={socket_path}",
        *TEST_MOTION_ARGS,
        *settings_args,
        "-qml_onboarded=1",
        "-nolisten",
        *injected_args,
    ]
    print(f"Starting GUI: {' '.join(args)}")
    output_path = os.path.join(tmpdir, "output.txt")
    with open(output_path, "wb") as output_file:
        process = subprocess.Popen(args, env=env, stdout=output_file, stderr=subprocess.STDOUT)
    return process, socket_path, output_path


def read_output(output_path):
    """Return what the process has written so far."""
    with open(output_path, "rb") as output_file:
        return output_file.read().decode("utf-8", errors="replace")


def wait_for_output(output_path, process, needle, budget):
    """Return the output once needle appears, the process exits or time runs out."""
    deadline = time.monotonic() + budget
    while True:
        output = read_output(output_path)
        if needle in output or process.poll() is not None:
            return read_output(output_path)
        if time.monotonic() >= deadline:
            return output
        time.sleep(0.1)


def terminate(process):
    if process.poll() is not None:
        return
    process.send_signal(signal.SIGTERM)
    try:
        process.wait(timeout=10)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


def measure_healthy_startup():
    """Start the app unmodified and return how long the bridge took to appear."""
    harness = QmlTestHarness()
    started = time.monotonic()
    try:
        harness.start()
        elapsed = time.monotonic() - started
        assert harness.driver.get_property("appWindow", "objectName") == "appWindow"
        return elapsed
    finally:
        harness.stop()


def check_command_line_rejected(injected_args, expected_error, budget):
    """The application must refuse to start and report expected_error."""
    with tempfile.TemporaryDirectory(prefix="interface_qml_payment_import_") as tmpdir:
        process, socket_path, output_path = launch(tmpdir, injected_args)
        try:
            output = wait_for_output(output_path, process, expected_error, budget)
            assert expected_error in output, (
                f"The expected rejection was not reported: {expected_error}\n{output}"
            )
            assert not os.path.exists(socket_path), (
                f"The application started with {injected_args} on the command line\n{output}"
            )
            return output
        finally:
            terminate(process)


def check_argument_reaches_core(injected_args, budget):
    """A Qt option on the command line must be rejected by Bitcoin Core.

    Qt applies the options it recognizes as it parses the command line, so the
    parser error proves the option was left for Bitcoin Core instead.
    """
    option = injected_args[0]
    check_command_line_rejected(
        injected_args,
        f"Cannot parse command line arguments: Invalid parameter {option}",
        budget,
    )


def check_option_behind_uri_rejected(option_args, budget):
    """A Qt option smuggled behind a bitcoin: URI must be rejected too."""
    option = option_args[0]
    check_command_line_rejected(
        [PROBE_URI, *option_args],
        f"Options ('{option}') cannot follow a BIP-21 payment URI",
        budget,
    )


def command_line_security():
    elapsed = measure_healthy_startup()
    budget = max(MIN_STARTUP_BUDGET, elapsed * STARTUP_BUDGET_FACTOR)
    check_argument_reaches_core(["-qwindowtitle", "injected"], budget)
    check_argument_reaches_core(["-platform", "nosuchplatform"], budget)
    check_option_behind_uri_rejected(["-qwindowtitle", "injected"], budget)
    check_option_behind_uri_rejected(["-platform", "nosuchplatform"], budget)
    check_command_line_rejected(
        ["notaurinoroption"],
        "Command line contains unexpected token 'notaurinoroption'",
        budget,
    )
    output = check_command_line_rejected(
        [PROBE_URI, "-rpcpassword=probesecret"],
        "Options ('-rpcpassword') cannot follow a BIP-21 payment URI",
        budget,
    )
    assert "probesecret" not in output, f"The option value was reported\n{output}"


def _wait_for_wallet(gui, wallet_name):
    gui.wait_for_property("walletBadge", "loading", False, timeout_ms=30000)
    gui.wait_for_property("walletBadge", "text", wallet_name, timeout_ms=30000)
    gui.wait_for_property("walletBadge", "noWalletLoaded", False, timeout_ms=10000)


def _apply_review(gui):
    gui.wait_for_property(REVIEW_POPUP, "opened", True, timeout_ms=20000)
    gui.click("paymentRequestReviewApplyButton")


def _discard_review(gui):
    gui.wait_for_property(REVIEW_POPUP, "opened", True, timeout_ms=20000)
    gui.click("paymentRequestReviewDiscardButton")


class _ImageRequestRecorder(BaseHTTPRequestHandler):
    requests: list[str] = []

    def do_GET(self):
        _ImageRequestRecorder.requests.append(self.path)
        self.send_response(404)
        self.end_headers()

    def log_message(self, format, *args):
        pass


def command_line_uri_startup(harness, checkpoint):
    """Exercise end-to-end command-line bitcoin: URI delivery and review."""
    wallet_name = "uri_cli"
    harness.start_gui()
    gui = harness.driver
    gui.wait_for_property("walletBadge", "loading", False, timeout_ms=30000)
    rpc_call(
        harness.gui_rpc_port,
        "createwallet",
        {"wallet_name": wallet_name, "load_on_startup": True},
    )
    _wait_for_wallet(gui, wallet_name)
    first_address = rpc_call(harness.gui_rpc_port, "getnewaddress", ["uri-cli-1", "bech32"], wallet=wallet_name)
    second_address = rpc_call(harness.gui_rpc_port, "getnewaddress", ["uri-cli-2", "bech32"], wallet=wallet_name)

    # Valid URI with '=' query params, plus a second queued URI that warns before overwriting.
    harness.restart_gui(extra_args=[
        f"bitcoin:{first_address}?amount=0.01234567&label=startup-label&message=startup-note",
        f"BITCOIN:{second_address}?label=second-label",
    ])
    wait_for_rpc(harness.gui_rpc_port)
    gui = harness.driver
    _wait_for_wallet(gui, wallet_name)
    gui.wait_for_page("sendPage", timeout_ms=20000)
    gui.wait_for_property(REVIEW_POPUP, "opened", True, timeout_ms=20000)
    assert first_address in str(gui.get_property("paymentRequestReviewAddress", "address"))
    assert "0.01234567" in str(gui.get_property("paymentRequestReviewAmount", "text"))
    assert "startup-label" in str(gui.get_property("paymentRequestReviewLabel", "text"))
    assert "startup-note" in str(gui.get_property("paymentRequestReviewMessage", "text"))
    assert gui.get_property(REVIEW_POPUP, "replacesValues") is False
    _apply_review(gui)
    gui.wait_for_property(
        "sendPaymentRequestStatusText", "text",
        lambda v: "command line" in str(v), timeout_ms=20000,
    )
    gui.wait_for_property(
        "sendPaymentRequestPayToValue", "text",
        lambda v: "startup-label" in str(v), timeout_ms=10000,
    )
    gui.wait_for_property(REVIEW_POPUP, "replacesValues", True, timeout_ms=20000)
    _discard_review(gui)
    gui.wait_for_property(REVIEW_POPUP, "opened", False, timeout_ms=10000)
    assert "startup-label" in str(gui.get_property("sendPaymentRequestPayToValue", "text"))
    checkpoint("queued command-line URIs reviewed in order")

    # Malformed URI and wrong-network address are rejected without blocking a valid follow-up URI.
    harness.restart_gui(extra_args=[
        f"bitcoin://{first_address}?amount=0.1",
        f"bitcoin:{MAINNET_ADDRESS}?amount=0.1",
        f"BITCOIN:{second_address}?label=upper-label",
    ])
    wait_for_rpc(harness.gui_rpc_port)
    gui = harness.driver
    _wait_for_wallet(gui, wallet_name)
    gui.wait_for_page("sendPage", timeout_ms=20000)
    gui.wait_for_property(
        "sendPaymentRequestStatusText", "text",
        lambda v: "valid Bitcoin address" in str(v), timeout_ms=20000,
    )
    _apply_review(gui)
    gui.wait_for_property(
        "sendPaymentRequestPayToValue", "text",
        lambda v: "upper-label" in str(v), timeout_ms=20000,
    )
    checkpoint("rejected URIs did not block uppercase follow-up URI")

    # Markup in a CLI payment request renders literally and triggers no network fetches.
    _ImageRequestRecorder.requests = []
    image_server = HTTPServer(("127.0.0.1", 0), _ImageRequestRecorder)
    threading.Thread(target=image_server.serve_forever, daemon=True).start()
    try:
        image_url = f"http://127.0.0.1:{image_server.server_port}"
        markup_label = f'<b>markup</b><img src="{image_url}/label.png">'
        markup_message = f'<img src="{image_url}/message.png">'
        harness.restart_gui(extra_args=[
            f"bitcoin:{first_address}?label={quote(markup_label, safe='')}&message={quote(markup_message, safe='')}"
        ])
        wait_for_rpc(harness.gui_rpc_port)
        gui = harness.driver
        _wait_for_wallet(gui, wallet_name)
        gui.wait_for_page("sendPage", timeout_ms=20000)
        gui.wait_for_property(REVIEW_POPUP, "opened", True, timeout_ms=20000)
        assert gui.get_property("paymentRequestReviewLabel", "text") == markup_label
        assert gui.get_property("paymentRequestReviewMessage", "text") == markup_message
        _apply_review(gui)
        gui.wait_for_property("sendPaymentRequestMessageTextValue", "text", markup_message, timeout_ms=10000)
        time.sleep(1.0)
        assert not _ImageRequestRecorder.requests, f"Markup triggered network requests: {_ImageRequestRecorder.requests}"
    finally:
        image_server.shutdown()
        image_server.server_close()
    checkpoint("markup rendered literally with no image fetch")

    # With no wallet open, the notice offers to open/create a wallet and delivers once one loads.
    rpc_call(
        harness.gui_rpc_port,
        "unloadwallet",
        {"wallet_name": wallet_name, "load_on_startup": False},
    )
    harness.restart_gui(extra_args=[f"bitcoin:{first_address}?label=late-label"])
    wait_for_rpc(harness.gui_rpc_port)
    gui = harness.driver
    gui.wait_for_property("walletBadge", "noWalletLoaded", True, timeout_ms=30000)
    gui.wait_for_property("paymentUriNoWalletPopup", "opened", True, timeout_ms=20000)
    rpc_call(
        harness.gui_rpc_port,
        "loadwallet",
        {"filename": wallet_name, "load_on_startup": True},
    )
    _wait_for_wallet(gui, wallet_name)
    gui.wait_for_page("sendPage", timeout_ms=20000)
    _apply_review(gui)
    gui.wait_for_property(
        "sendPaymentRequestPayToValue", "text",
        lambda v: "late-label" in str(v), timeout_ms=30000,
    )
    checkpoint("waiting request delivered after wallet loaded")

    # Started with -disablewallet, the request is reported instead of waiting forever.
    harness.restart_gui(extra_args=[
        "-disablewallet",
        f"bitcoin:{first_address}?label=disabled-label",
    ])
    wait_for_rpc(harness.gui_rpc_port)
    gui = harness.driver
    gui.wait_for_property("paymentUriWalletDisabledPopup", "opened", True, timeout_ms=30000)
    gui.click("paymentUriWalletDisabledOkButton")
    gui.wait_for_property("paymentUriWalletDisabledPopup", "opened", False, timeout_ms=10000)
    checkpoint("node-only mode reported ignored payment request")


def uri_smoke(harness, checkpoint):
    """Exercise the user-facing payment-request import happy paths."""
    harness.start_gui()
    gui = harness.driver
    gui.wait_for_property("walletBadge", "loading", False, timeout_ms=30000)
    rpc_call(harness.gui_rpc_port, "createwallet", {"wallet_name": "uri_smoke"})
    gui.wait_for_property("walletBadge", "text", "uri_smoke", timeout_ms=30000)
    address = rpc_call(harness.gui_rpc_port, "getnewaddress", wallet="uri_smoke")
    gui.click("sendTabButton")
    gui.wait_for_page("sendPage")

    gui.set_clipboard_text(f"bitcoin:{address}?amount=0.01&label=Clipboard")
    gui.wait_for_property("clipboardUriPasteButton", "visible", True)
    gui.click("clipboardUriPasteButton")
    gui.wait_for_property("sendPaymentRequestPayTo", "value", "Clipboard")
    checkpoint("clipboard payment request imported")

    gui.click("sendOptionsButton")
    gui.wait_for_property("sendOptionsPopup", "opened", True)
    gui.click("sendOptionsOpenPaymentRequestButton")
    gui.wait_for_property("sendUriImportPopup", "opened", True)
    gui.set_text("sendUriImportInput", f"bitcoin:{address}?amount=0.02&label=Manual")
    gui.click("sendUriImportApplyButton")
    gui.wait_for_property("sendPaymentRequestPayTo", "value", "Manual")
    checkpoint("manual payment request imported")

    path = Path(harness.tmpdir) / "payment request.txt"
    path.write_text(f"bitcoin:{address}?amount=0.03&label=File", encoding="utf8")
    gui.invoke("walletSendPage", "applyPaymentRequestFromFile", [str(path)])
    gui.wait_for_property("sendPaymentRequestPayTo", "value", "File")
    checkpoint("payment request file imported")

if __name__ == "__main__":
    raise SystemExit(run_scenarios('Payment import process entry points', [
        wallet_scenario("clipboard-manual-file", 9, uri_smoke),
        scenario("command-line-security", 9, command_line_security),
        wallet_scenario("command-line-uri-startup", 9, command_line_uri_startup),
    ]))
