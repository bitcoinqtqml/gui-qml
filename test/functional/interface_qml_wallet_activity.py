#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Sign, browse addresses, receive a payment and reopen its receipt after restart."""

from datetime import datetime
from pathlib import Path
import sys
from urllib.parse import urlparse

from qml_scenarios import run_scenarios
from qml_smoke_lib import (
    create_request,
    open_receive,
    open_wallet_settings,
    request_qr_payload,
    stop_gui_checked,
    wait_until,
    wallet_scenario,
)
from qml_wallet_test_lib import (
    open_wallet_selector,
    rpc_call,
)


def receive_smoke(harness, checkpoint):
    """Exercise a real payment request and its persisted receipt."""
    harness.start_gui()
    gui = harness.driver
    gui.wait_for_property("walletBadge", "loading", False, timeout_ms=30000)
    rpc_call(harness.gui_rpc_port, "createwallet", {"wallet_name": "payer"})
    mining_address = rpc_call(harness.gui_rpc_port, "getnewaddress", wallet="payer")
    rpc_call(harness.gui_rpc_port, "generatetoaddress", [101, mining_address])
    rpc_call(harness.gui_rpc_port, "createwallet", {"wallet_name": "receiver", "passphrase": "activity password"})
    open_wallet_selector(gui)
    gui.wait_for_property("walletSelectItem_receiver", "visible", True, timeout_ms=30000)
    gui.click("walletSelectItem_receiver")
    gui.wait_for_property("walletBadge", "text", "receiver", timeout_ms=30000)
    address = rpc_call(harness.gui_rpc_port, "getnewaddress", ["Smoke signing address", "legacy"], wallet="receiver")
    open_wallet_settings(gui)
    gui.click("walletSignVerifyMessageRow")
    gui.wait_for_page("signVerifyMessagePage")
    gui.set_text("signMessageAddressField", address)
    gui.set_text("signMessageMessageField", "Smoke test message")
    gui.click("signMessageButton")
    gui.wait_for_property("signMessagePassphrasePopup", "opened", True)
    gui.set_text("signMessagePassphraseField", "activity password")
    gui.click("signMessagePassphraseConfirmButton")
    gui.wait_for_property("signMessageSignatureOutput", "visible", True)
    signature = gui.get_text("signMessageSignatureText")
    assert signature
    gui.click("verifyMessageTab")
    gui.set_text("verifyMessageAddressField", address)
    gui.set_text("verifyMessageMessageField", "Smoke test message")
    gui.set_text("verifyMessageSignatureField", signature)
    gui.click("verifyMessageButton")
    gui.wait_for_property("verifyMessageResultText", "text", "Message verified successfully.")
    checkpoint("message signed and verified")

    gui.click("signVerifyMessageBackButton")
    gui.wait_for_page("walletSettingsPage")
    gui.click("walletAddressesRow")
    gui.wait_for_page("addressListPage")
    gui.wait_for_property("addressListView", "count", lambda count: count > 0)
    gui.click_list_item("addressListView", 0, "addressRowDetailsButton")
    gui.wait_for_property("addressDetailsPopup", "opened", True)
    assert gui.get_property("addressDetails", "address") == address
    gui.invoke("addressDetailsPopup", "close")
    gui.wait_for_property("addressDetailsPopup", "visible", False)
    checkpoint("wallet address opened")

    open_receive(gui)
    create_request(gui, "0.0001", "Alice", "pizza", note_self="Private lunch note")
    address = urlparse(request_qr_payload(gui)).path
    assert rpc_call(harness.gui_rpc_port, "getaddressinfo", [address], wallet="receiver")["ismine"]
    checkpoint("payment request created")

    qr_path = Path(harness.tmpdir) / "payment-qr.png"
    gui.click("paymentRequestMoreButton")
    gui.wait_for_property("paymentRequestMoreMenu", "opened", True)
    gui.click("requestPaymentSaveQRMenuButton")
    gui.wait_for_property("requestPaymentSaveQRDialog", "visible", True)
    gui.set_property("requestPaymentSaveQRDialog", "selectedFile", qr_path.as_uri())
    gui.invoke("requestPaymentSaveQRDialog", "accepted")
    gui.invoke("requestPaymentSaveQRDialog", "close")
    wait_until(lambda: qr_path.is_file() and qr_path.read_bytes().startswith(bytes.fromhex("89504e470d0a1a0a")),
               "the payment QR to be saved as PNG")
    checkpoint("payment QR exported")

    txid = rpc_call(harness.gui_rpc_port, "sendtoaddress", {
        "address": address, "amount": 0.00001, "fee_rate": 1,
    }, wallet="payer")
    gui.wait_for_property("paymentRequestStatus", "text", "Payment received", timeout_ms=30000)
    gui.set_text("requestPaymentNoteSelfInput", "Lunch paid")
    gui.click("paymentRequestModalClose")
    gui.wait_for_property("paymentRequestClosePrompt", "opened", True)
    gui.wait_for_property("paymentRequestSaveCloseButton", "enabled", True)
    gui.click("paymentRequestSaveCloseButton")
    gui.wait_for_property("paymentRequestModal", "visible", False)
    checkpoint("request received a payment")

    gui.click("activityTabButton")
    gui.wait_for_property("activityMoreButton", "visible", True)
    assert gui.get_property("activityExportPathField", "text") == ""
    gui.click("activityMoreButton")
    gui.wait_for_property("activityMoreMenu", "opened", True)
    gui.click("activityExportButton")
    gui.wait_for_property("activityExportDialog", "visible", True, timeout_ms=20000)
    gui.invoke("activityExportDialog", "close")
    gui.wait_for_property("activityExportDialog", "visible", False)
    assert harness.gui_process.poll() is None
    checkpoint("native or fallback export dialog opened and closed")

    stop_gui_checked(harness)
    harness.start_gui()
    gui = harness.driver
    gui.wait_for_property("walletBadge", "loading", False, timeout_ms=30000)
    open_wallet_selector(gui)
    # The list creates its rows after the popup opens.
    gui.wait_for_property("walletSelectItem_receiver", "visible", True)
    gui.click("walletSelectItem_receiver")
    gui.wait_for_property("walletBadge", "text", "receiver", timeout_ms=30000)
    gui.click("activityTabButton")
    gui.set_text("activitySearchField", txid)
    gui.wait_for_property(f"activityItem_{txid}", "visible", True, timeout_ms=30000)
    gui.click_list_item("activityListView", 0, "activityRowOpenButton")
    gui.wait_for_page("activityDetailsPage")
    gui.wait_for_property("activityDetailsPage", "detailsLoading", False, timeout_ms=30000)
    gui.wait_for_property("transactionFlowRequest_1", "visible", True)
    gui.click("transactionFlowRequest_1")
    gui.wait_for_property("transactionPaymentRequestModal", "opened", True)
    gui.wait_for_property("paymentRequestStatus", "text", "Payment received")
    gui.wait_for_property("requestPaymentNoteRow", "value", "Lunch paid")
    checkpoint("receipt reopened from Activity after restart")


def _assert_no_rendered_sentinel(gui, needles, context):
    """Fail if any visibly rendered text item contains any sentinel substring."""
    leaks = []
    for needle in needles:
        for loc in gui.text_locations(needle, rendered_only=True):
            leaks.append((needle, loc))
    assert not leaks, f"Unmasked sentinel amount visible on {context}: {leaks}"


def _toggle_hide_amounts(gui, expected_checked):
    gui.click("desktopWalletSettingsTabButton")
    gui.wait_for_property("desktopWalletSettingsTabButton", "checked", True)
    gui.click("settingsSidebar_display")
    gui.wait_for_page("displaySettingsPage")
    gui.settle()
    gui.wait_for_property("displayHideAmountsRowSwitch", "visible", True, timeout_ms=15000)
    if gui.get_property("displayHideAmountsRow", "checked") != expected_checked:
        gui.invoke("displayHideAmountsRowSwitch", "toggle")
        gui.invoke("displayHideAmountsRowSwitch", "toggled")
        gui.wait_for_property("displayHideAmountsRow", "checked", expected_checked, timeout_ms=10000)


def hide_amounts_privacy_mask(harness, checkpoint):
    """Verify Hide amounts masks balances, activity, details, saved requests, coins, and addresses while Send Review stays unmasked."""
    mask_text = "\u2217" * 10
    sentinel_btc = "0.12345678"
    sentinel_sat = "12345678"
    send_sentinel_btc = "0.02345678"
    sentinels = (sentinel_btc, sentinel_sat)

    harness.start_gui()
    gui = harness.driver
    gui.wait_for_property("walletBadge", "loading", False, timeout_ms=30000)

    rpc_call(harness.gui_rpc_port, "createwallet", {"wallet_name": "payer"})
    mining_address = rpc_call(harness.gui_rpc_port, "getnewaddress", wallet="payer")
    rpc_call(harness.gui_rpc_port, "generatetoaddress", [101, mining_address])
    rpc_call(harness.gui_rpc_port, "createwallet", {"wallet_name": "privacy"})
    open_wallet_selector(gui)
    gui.wait_for_property("walletSelectItem_privacy", "visible", True, timeout_ms=30000)
    gui.click("walletSelectItem_privacy")
    gui.wait_for_property("walletBadge", "text", "privacy", timeout_ms=30000)

    # Create a payment request with a unique sentinel amount and pay it.
    open_receive(gui)
    create_request(gui, sentinel_btc, "Privacy Alice", "Sentinel invoice", note_self="Private sentinel note")
    address = urlparse(request_qr_payload(gui)).path
    txid = rpc_call(harness.gui_rpc_port, "sendtoaddress", {
        "address": address, "amount": float(sentinel_btc), "fee_rate": 1,
    }, wallet="payer")
    rpc_call(harness.gui_rpc_port, "generatetoaddress", [1, mining_address])
    gui.wait_for_property("paymentRequestStatus", "text", "Payment received", timeout_ms=30000)
    gui.click("paymentRequestModalClose")
    gui.wait_for_property("paymentRequestModal", "visible", False)
    checkpoint("sentinel payment request funded and confirmed")

    # Enable Hide amounts via Display settings.
    _toggle_hide_amounts(gui, True)
    checkpoint("Hide amounts enabled in Display settings")

    # 1. WalletBadge balance and WalletSelect popup balances.
    gui.wait_for_property("walletBadgeBalanceText", "displayText", mask_text, timeout_ms=10000)
    assert gui.get_property("walletBadgeBalanceText", "amountHidden") is True
    open_wallet_selector(gui)
    gui.wait_for_property("walletSelectStatus_privacy", "displayText", mask_text, timeout_ms=10000)
    assert gui.get_property("walletSelectStatus_privacy", "amountHidden") is True
    _assert_no_rendered_sentinel(gui, sentinels, "WalletSelect popup")
    gui.invoke("walletSelectPopup", "close")
    gui.wait_for_property("walletSelectPopup", "visible", False)
    checkpoint("WalletBadge and WalletSelect masked")

    # 2. Activity list page and Activity row.
    gui.click("activityTabButton")
    gui.wait_for_property(f"activityItem_{txid}", "visible", True, timeout_ms=30000)
    gui.settle()
    _assert_no_rendered_sentinel(gui, sentinels, "ActivityListPage")
    checkpoint("ActivityListPage masked")

    # 3. TransactionDetail: header, flow diagram, expanded Details section, and reopened saved paid request modal.
    gui.click_list_item("activityListView", 0, "activityRowOpenButton")
    gui.wait_for_page("activityDetailsPage")
    gui.wait_for_property("activityDetailsPage", "detailsLoading", False, timeout_ms=30000)
    gui.wait_for_property("transactionSummaryAmount", "displayText", mask_text, timeout_ms=10000)
    _assert_no_rendered_sentinel(gui, sentinels, "TransactionDetail collapsed")

    gui.click("transactionDetailsToggle")
    gui.settle()
    _assert_no_rendered_sentinel(gui, sentinels, "TransactionDetail expanded")

    gui.wait_for_property("transactionFlowRequest_1", "visible", True, timeout_ms=15000)
    gui.click("transactionFlowRequest_1")
    gui.wait_for_property("transactionPaymentRequestModal", "opened", True, timeout_ms=15000)
    gui.wait_for_property("paymentRequestStatus", "text", "Payment received", timeout_ms=15000)
    assert gui.get_property("requestPaymentAmountField", "concealAmount") is True
    assert gui.get_property("requestPaymentAmountInputMask", "visible") is True
    gui.settle()
    _assert_no_rendered_sentinel(gui, sentinels, "PaymentRequestModal (saved paid request)")
    gui.click("paymentRequestModalClose")
    gui.wait_for_property("transactionPaymentRequestModal", "visible", False)
    checkpoint("TransactionDetail and saved payment request masked")

    # 4. WalletCoins page.
    open_wallet_settings(gui)
    gui.click("walletCoinsRow")
    gui.wait_for_page("walletCoinsPage")
    gui.wait_for_property("coinSelectionListView", "count", lambda count: count > 0, timeout_ms=20000)
    gui.settle()
    _assert_no_rendered_sentinel(gui, sentinels, "WalletCoins")
    gui.click("walletCoinsBackButton")
    gui.wait_for_page("walletSettingsPage")
    checkpoint("WalletCoins masked")

    # 5. AddressBook and AddressDetails popup (enable "Show used addresses" so the funded address is listed).
    gui.click("walletAddressesRow")
    gui.wait_for_page("addressListPage")
    gui.click("addressesMenuButton")
    gui.wait_for_property("addressesShowUsedToggle", "visible", True, timeout_ms=10000)
    gui.click("addressesShowUsedToggle")
    gui.invoke("addressesPageMenu", "close")
    gui.wait_for_property("addressesPageMenu", "visible", False, timeout_ms=10000)
    gui.wait_for_property("addressListView", "count", lambda count: count > 0, timeout_ms=20000)
    gui.settle()
    _assert_no_rendered_sentinel(gui, sentinels, "AddressListPage")
    gui.click_list_item("addressListView", 0, "addressRowDetailsButton")
    gui.wait_for_property("addressDetailsPopup", "opened", True, timeout_ms=15000)
    gui.wait_for_property("addressDetailsAmountRow", "visible", True, timeout_ms=10000)
    gui.settle()
    _assert_no_rendered_sentinel(gui, sentinels, "AddressDetails popup")
    gui.invoke("addressDetailsPopup", "close")
    gui.wait_for_property("addressDetailsPopup", "visible", False)
    checkpoint("AddressListPage and AddressDetails masked")

    # 6. Send Review MUST remain unmasked so the user can verify exact outgoing amounts before signing.
    dest_address = rpc_call(harness.gui_rpc_port, "getnewaddress", wallet="payer")
    gui.click("sendTabButton")
    gui.wait_for_page("sendPage")
    gui.set_text("sendAddressInput", dest_address)
    gui.set_text("sendAmountInput", send_sentinel_btc)
    gui.wait_for_property("sendReviewButton", "enabled", True, timeout_ms=15000)
    gui.click("sendReviewButton")
    gui.wait_for_property("transactionReviewPopup", "opened", True, timeout_ms=20000)
    gui.wait_for_page("sendTransactionReviewPage")
    gui.wait_for_property("sendTransactionReviewRecipient0Amount", "visible", True, timeout_ms=10000)
    gui.settle()
    review_amount_text = gui.get_property("sendTransactionReviewRecipient0Amount", "displayText")
    assert send_sentinel_btc in review_amount_text, \
        f"Expected sendTransactionReviewRecipient0Amount.displayText to include {send_sentinel_btc}, got {review_amount_text!r}"
    assert gui.get_property("sendTransactionReviewRecipient0Amount", "amountHidden") is False
    gui.click("sendTransactionReviewCloseButton")
    gui.wait_for_property("transactionReviewPopup", "visible", False)
    checkpoint("SendTransactionReview remains unmasked")

    # 7. Disabling Hide amounts unmasks WalletBadge and TransactionDetail live.
    _toggle_hide_amounts(gui, False)
    gui.wait_for_property("walletBadgeBalanceText", "amountHidden", False, timeout_ms=10000)
    gui.wait_for_property("walletBadgeBalanceText", "displayText", lambda text: sentinel_btc in text, timeout_ms=10000)
    gui.click("activityTabButton")
    gui.wait_for_page("activityDetailsPage")
    gui.settle()
    rendered_detail = gui.text_locations(sentinel_btc, rendered_only=True)
    assert rendered_detail, \
        f"Expected TransactionDetail amounts to unmask when Hide amounts is disabled; rendered_locations={rendered_detail}"
    checkpoint("disabling Hide amounts unmasks values live")
    stop_gui_checked(harness)


def mixed_locale_activity_headers(harness, checkpoint):
    """Verify mixed LANG=en_US + LC_TIME=es_ES keeps English headers without Spanish literals."""
    mixed_env = {
        "LC_ALL": None,
        "LANGUAGE": None,
        "LANG": "en_US.UTF-8",
        "LC_TIME": "es_ES.UTF-8",
    }
    target_timestamp = int(datetime(2026, 1, 15, 12, 0).timestamp())
    expected_day_header = "Thursday, 15 January 2026" if sys.platform.startswith("linux") else "January"

    def stop_gui_allowing_missing_locale_notice():
        from qml_process_checks import check_gui_exit
        import re

        process = harness.gui_process
        harness.stop_gui()
        stderr = harness.process_output(process)
        # Hosts without es_ES.UTF-8 generated in glibc emit Qt's C-locale fallback notice.
        stderr = re.sub(
            r'Detected locale "C" with character encoding "[^"]+", which is not UTF-8\.\n'
            r'Qt depends on a UTF-8 locale, and has switched to "C\.UTF-8" instead\.\n'
            r'If this causes problems, reconfigure your locale\. See the locale\(1\) manual\n'
            r'for more information\.\n?',
            "",
            stderr,
        )
        check_gui_exit(process.returncode, stderr, socket_path=harness.socket_path)

    def set_activity_grouping(gui, object_name):
        gui.click("activityMoreButton")
        gui.wait_for_property("activityMoreMenu", "opened", True, timeout_ms=10000)
        gui.click(object_name)
        gui.wait_for_property("activityMoreMenu", "visible", False, timeout_ms=10000)

    def assert_english_headers(gui, mode_label):
        gui.click("activityTabButton")
        gui.wait_for_property("activityMoreButton", "visible", True, timeout_ms=15000)
        gui.wait_for_property("activityListView", "count", lambda count: count > 0, timeout_ms=30000)
        set_activity_grouping(gui, "activityGroupMonth")
        gui.wait_for_property("activitySectionTitle", "text", "January 2026", timeout_ms=15000)
        assert not gui.text_locations("enero", rendered_only=True), f"Unexpected Spanish month under {mode_label}"

        set_activity_grouping(gui, "activityGroupDay")
        gui.wait_for_property(
            "activitySectionTitle",
            "text",
            lambda text: expected_day_header in text,
            timeout_ms=15000,
        )
        day_header = gui.get_property("activitySectionTitle", "text")
        if sys.platform.startswith("linux"):
            assert day_header == expected_day_header, f"Expected {expected_day_header!r} under {mode_label}, got {day_header!r}"
        for forbidden in ("enero", "jueves", " de "):
            assert forbidden not in day_header, f"Unexpected Spanish literal {forbidden!r} in {day_header!r} under {mode_label}"

    harness.start_gui(extra_env=mixed_env)
    gui = harness.driver
    gui.wait_for_property("walletBadge", "loading", False, timeout_ms=30000)
    rpc_call(harness.gui_rpc_port, "setmocktime", [target_timestamp])
    rpc_call(harness.gui_rpc_port, "createwallet", {"wallet_name": "locale_wallet", "load_on_startup": True})
    gui.wait_for_property("walletBadge", "text", "locale_wallet", timeout_ms=30000)
    mining_address = rpc_call(harness.gui_rpc_port, "getnewaddress", wallet="locale_wallet")
    rpc_call(harness.gui_rpc_port, "generatetoaddress", [1, mining_address])

    assert_english_headers(gui, "System default")
    checkpoint("System default kept English headers under mixed LC_TIME")

    stop_gui_allowing_missing_locale_notice()
    harness.start_gui(extra_args=["-lang=en"], extra_env=mixed_env)
    gui = harness.driver
    gui.wait_for_property("walletBadge", "text", "locale_wallet", timeout_ms=30000)

    assert_english_headers(gui, "explicit -lang=en")
    checkpoint("explicit English kept English headers under mixed LC_TIME")
    stop_gui_allowing_missing_locale_notice()


if __name__ == "__main__":
    raise SystemExit(run_scenarios('Wallet Activity and native export process journey', [
        wallet_scenario("request-receipt-restart-and-dialog", 5, receive_smoke),
        wallet_scenario("hide-amounts-privacy-mask", 5, hide_amounts_privacy_mask),
        wallet_scenario("mixed-locale-activity-headers", 5, mixed_locale_activity_headers),
    ]))
