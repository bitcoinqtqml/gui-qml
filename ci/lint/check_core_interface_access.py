#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Static guard enforcing sole-owner gateways for Core interfaces and QSettings."""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
QML_DIR = ROOT / "qml"

# Files allowed to reference interfaces::Node / interfaces::Chain in session callbacks or startup helpers.
NODE_ALLOWED = {
    "qml/bitcoin.cpp",
    "qml/bitcoinqmlapplication.h",
    "qml/core_settings.h",
    "qml/core_settings.cpp",
    "qml/initexecutor.h",
    "qml/initexecutor.cpp",
    "qml/models/banlistmodel.cpp",
    "qml/models/blockclockhistory.h",
    "qml/models/blockclockhistory.cpp",
    "qml/models/core_settings_model.h",
    "qml/models/externalsignermodel.h",
    "qml/models/externalsignermodel.cpp",
    "qml/models/networktraffictower.cpp",
    "qml/models/nodemodel.cpp",
    "qml/models/peerlistmodel.cpp",
    "qml/models/rpccommandexecutor.h",
    "qml/models/rpccommandexecutor.cpp",
    "qml/models/rpcconsolemodel.cpp",
    "qml/models/runtimenodesettings.cpp",
    "qml/models/runtimenodesettings.h",
    "qml/models/walletlistmodel.cpp",
    "qml/models/walletpayment.cpp",
    "qml/models/walletqmlmodel.cpp",
    "qml/nodesession.h",
    "qml/nodesession.cpp",
    "qml/walletmanager.cpp",
}

# Files allowed to include <QSettings> or construct QSettings directly (startup / migration / PreferencesStore).
QSETTINGS_ALLOWED = {
    "qml/bitcoin.cpp",
    "qml/datadir.cpp",
    "qml/guiargs.cpp",
    "qml/legacy_settings_migration.cpp",
    "qml/models/preferencesstore.h",
    "qml/models/preferencesstore.cpp",
    # Pre-init onboarding runs synchronously before PreferencesStore and the thread pool start.
    "qml/onboarding_settings.h",
    "qml/onboarding_settings.cpp",
}

# Files allowed to reference interfaces::Wallet in session callbacks or wallet-strand helpers.
WALLET_ALLOWED = {
    "qml/walletcoins.h",
    "qml/walletcoins.cpp",
    "qml/wallethistory.h",
    "qml/wallethistory.cpp",
    "qml/walletmanager.h",
    "qml/walletmanager.cpp",
    "qml/walletsession.h",
    "qml/walletsession.cpp",
    "qml/models/addresslistmodel.h",
    "qml/models/addresslistmodel.cpp",
    "qml/models/bumptransactionmodel.cpp",
    "qml/models/coinslistmodel.cpp",
    # Wallet-strand PSBT helpers invoked inside WalletSession::run callbacks.
    "qml/psbtutil.h",
    "qml/psbtutil.cpp",
    "qml/models/receiveaddressmodel.cpp",
    "qml/models/signverifymessagemodel.cpp",
    "qml/models/transactionactivitymodel.h",
    "qml/models/transactionactivitymodel.cpp",
    "qml/models/walletbackupmodel.cpp",
    # Descriptor queries run inside WalletSession callbacks on the wallet strand.
    "qml/models/walletdescriptorsmodel.cpp",
    "qml/models/walletpayment.cpp",
    "qml/models/walletqmlmodel.h",
    "qml/models/walletqmlmodel.cpp",
    "qml/models/walletsecuritymodel.cpp",
    "qml/models/walletunlock.h",
    "qml/models/walletunlock.cpp",
    # Wallet-strand helpers that the fee preview and the payment share.
    "qml/walletspend.h",
    "qml/walletspend.cpp",
}

# Only sole-owner gateways, the startup application bootstrap, and the stack-scoped
# wallet-strand relock guard may hold interfaces::Node / Chain / Wallet / WalletLoader members.
RAW_INTERFACE_MEMBER_ALLOWED = {
    "qml/bitcoinqmlapplication.h",
    "qml/initexecutor.h",
    "qml/nodesession.h",
    "qml/walletsession.h",
    "qml/models/walletunlock.h",
}

NODE_MEMBER_RE = re.compile(
    r"\b(?:const\s+)?interfaces::(?:Node|Chain|WalletLoader)(?:\s+const)?\s*[&*]"
    r"|\bstd::(?:unique_ptr|shared_ptr)<\s*(?:const\s+)?interfaces::(?:Node|Chain|WalletLoader)(?:\s+const)?\s*>"
)
WALLET_MEMBER_RE = re.compile(
    r"\b(?:const\s+)?interfaces::Wallet(?:\s+const)?\s*[&*]"
    r"|\bstd::(?:unique_ptr|shared_ptr)<\s*(?:const\s+)?interfaces::Wallet(?:\s+const)?\s*>"
)
QSETTINGS_RE = re.compile(r"#include\s*<QSettings>|(?<!class\s)\bQSettings\s*(?!&|::)")
RAW_INTERFACE_MEMBER_RE = re.compile(
    r"^\s*(?:std::(?:unique_ptr|shared_ptr)<\s*(?:const\s+)?interfaces::(?:Wallet|Node|Chain|WalletLoader)(?:\s+const)?\s*>|"
    r"(?:const\s+)?interfaces::(?:Wallet|Node|Chain|WalletLoader)(?:\s+const)?\s*[*&])\s+[A-Za-z_]\w*\s*(?:[;{=])",
    re.MULTILINE,
)
RAW_INTERFACE_M_MEMBER_RE = re.compile(
    r"^\s*(?:std::(?:unique_ptr|shared_ptr)<\s*(?:const\s+)?interfaces::(?:Wallet|Node|Chain|WalletLoader)(?:\s+const)?\s*>|"
    r"(?:const\s+)?interfaces::(?:Wallet|Node|Chain|WalletLoader)(?:\s+const)?\s*[*&])\s+m_\w*\s*(?:[;{=])",
    re.MULTILINE,
)
FORBIDDEN_ACCESSORS_RE = re.compile(r"\b(?:transitionalWallet|unsafeNodeForStrand|unsafeWalletForCoreStrand)\b")
QML_SETTINGS_RE = re.compile(
    r"^\s*import\s+Qt\.labs\.settings\b"
    r"|\b(?:AppSettings|Settings)\s*\{",
    re.MULTILINE,
)

COMMENTS_OR_LITERALS_RE = re.compile(
    r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*[\s\S]*?\*/'
)


def mask_literals_and_strip_comments(text: str) -> str:
    def replace(match: re.Match[str]) -> str:
        token = match.group(0)
        if token.startswith('"'):
            return '"' + "\n" * token.count("\n") + '"'
        if token.startswith("'"):
            return "'" + "\n" * token.count("\n") + "'"
        if token.startswith("//"):
            return ""
        if token.startswith("/*"):
            newlines = token.count("\n")
            return "\n" * newlines if newlines else " "
        return token

    return COMMENTS_OR_LITERALS_RE.sub(replace, text)


def main() -> int:
    errors: list[str] = []
    for path in sorted(QML_DIR.rglob("*")):
        rel = path.relative_to(ROOT).as_posix()
        if path.suffix == ".qml":
            text = mask_literals_and_strip_comments(path.read_text(encoding="utf-8", errors="ignore"))
            if QML_SETTINGS_RE.search(text):
                errors.append(f"{rel}: direct QML Settings usage outside PreferencesStore")
            continue
        if path.suffix not in {".h", ".cpp"}:
            continue
        text = mask_literals_and_strip_comments(path.read_text(encoding="utf-8", errors="ignore"))
        if rel not in NODE_ALLOWED and NODE_MEMBER_RE.search(text):
            errors.append(f"{rel}: direct interfaces::Node/Chain reference outside allowed gateways")
        if rel not in WALLET_ALLOWED and WALLET_MEMBER_RE.search(text):
            errors.append(f"{rel}: direct interfaces::Wallet reference outside WalletSession")
        if rel not in QSETTINGS_ALLOWED and QSETTINGS_RE.search(text):
            errors.append(f"{rel}: direct QSettings usage outside PreferencesStore")
        raw_member_re = RAW_INTERFACE_MEMBER_RE if path.suffix == ".h" else RAW_INTERFACE_M_MEMBER_RE
        if rel not in RAW_INTERFACE_MEMBER_ALLOWED and raw_member_re.search(text):
            errors.append(f"{rel}: raw Core interface member field outside sole-owner gateways")
        if FORBIDDEN_ACCESSORS_RE.search(text):
            errors.append(f"{rel}: forbidden transitional/unsafe raw interface accessor")

    test_dir = ROOT / "test"
    if test_dir.exists():
        for path in sorted(test_dir.rglob("*")):
            if path.suffix not in {".h", ".cpp", ".qml"}:
                continue
            text = path.read_text(encoding="utf-8", errors="ignore")
            if FORBIDDEN_ACCESSORS_RE.search(text):
                rel = path.relative_to(ROOT).as_posix()
                errors.append(f"{rel}: forbidden transitional/unsafe raw interface accessor")

    if errors:
        print("Core interface ownership check failed:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1
    print("Core interface ownership check passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
