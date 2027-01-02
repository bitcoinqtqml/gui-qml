#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Self-tests for ci/lint/check_core_interface_access.py."""

import contextlib
import importlib.util
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

MODULE_PATH = Path(__file__).resolve().parent / "check_core_interface_access.py"
SPEC = importlib.util.spec_from_file_location("check_core_interface_access", MODULE_PATH)
assert SPEC and SPEC.loader
checker = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = checker
SPEC.loader.exec_module(checker)


class CheckCoreInterfaceAccessTests(unittest.TestCase):
    def test_node_member_patterns(self):
        positives = [
            "interfaces::Node& node",
            "interfaces::Node* node",
            "const interfaces::Node& node",
            "interfaces::Chain const& chain",
            "interfaces::WalletLoader* loader",
            "std::unique_ptr<interfaces::Node> node",
            "std::shared_ptr<const interfaces::Chain> chain",
        ]
        for snippet in positives:
            with self.subTest(snippet=snippet):
                self.assertTrue(checker.NODE_MEMBER_RE.search(snippet), snippet)

        negatives = [
            "interfaces::NodeInfo info;",
            "std::string node_name;",
            "interfaces::Wallet* wallet;",
        ]
        for snippet in negatives:
            with self.subTest(snippet=snippet):
                self.assertFalse(checker.NODE_MEMBER_RE.search(snippet), snippet)

    def test_wallet_member_patterns(self):
        positives = [
            "interfaces::Wallet& wallet",
            "const interfaces::Wallet* wallet",
            "interfaces::Wallet const& wallet",
            "std::unique_ptr<interfaces::Wallet> wallet",
            "std::shared_ptr<interfaces::Wallet> wallet",
        ]
        for snippet in positives:
            with self.subTest(snippet=snippet):
                self.assertTrue(checker.WALLET_MEMBER_RE.search(snippet), snippet)

        negatives = [
            "interfaces::WalletLoader& loader",
            "interfaces::WalletBalances balances;",
            "WalletQmlModel* wallet;",
        ]
        for snippet in negatives:
            with self.subTest(snippet=snippet):
                self.assertFalse(checker.WALLET_MEMBER_RE.search(snippet), snippet)

    def test_header_member_vs_function_parameter(self):
        header_member = "    interfaces::Wallet* m_wallet{nullptr};"
        self.assertTrue(checker.RAW_INTERFACE_MEMBER_RE.search(header_member))
        const_smart_member = "    std::unique_ptr<const interfaces::Node> node;"
        self.assertTrue(checker.RAW_INTERFACE_MEMBER_RE.search(const_smart_member))
        raw_cpp_member = "    interfaces::Node& m_node;"
        self.assertTrue(checker.RAW_INTERFACE_M_MEMBER_RE.search(raw_cpp_member))

        param_only = "void refresh(interfaces::Node& node);"
        self.assertFalse(checker.RAW_INTERFACE_MEMBER_RE.search(param_only))
        callback_param = "m_session.run(task, [](interfaces::Wallet& wallet) { return wallet.getBalance(); });"
        self.assertFalse(checker.RAW_INTERFACE_M_MEMBER_RE.search(callback_param))

    def test_mask_literals_and_strip_comments(self):
        code = (
            "// interfaces::Node* m_node;\n"
            "/* interfaces::Wallet& m_wallet;\n"
            "   std::unique_ptr<interfaces::Chain> chain; */\n"
            'const char* s = "interfaces::Node* // not a comment";\n'
            "char c = 'x';\n"
            "interfaces::Node/*foo*/const* node;\n"
            "int ok = 1;\n"
        )
        stripped = checker.mask_literals_and_strip_comments(code)
        self.assertNotIn("interfaces::Node*", stripped)
        self.assertNotIn("interfaces::Wallet&", stripped)
        self.assertNotIn("interfaces::Chain", stripped)
        self.assertIn('const char* s = "";', stripped)
        self.assertIn("char c = '';", stripped)
        self.assertIn("interfaces::Node const* node;", stripped)
        self.assertIn("int ok = 1;", stripped)

    def _run_checker(self, files: dict[str, str]) -> tuple[int, str, str]:
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            qml_dir = root / "qml"
            qml_dir.mkdir()
            for rel, content in files.items():
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(content, encoding="utf-8")
            stdout = io.StringIO()
            stderr = io.StringIO()
            with (
                mock.patch.object(checker, "ROOT", root),
                mock.patch.object(checker, "QML_DIR", qml_dir),
                contextlib.redirect_stdout(stdout),
                contextlib.redirect_stderr(stderr),
            ):
                code = checker.main()
            return code, stdout.getvalue(), stderr.getvalue()

    def test_file_string_literal_is_ignored(self):
        code, _, stderr = self._run_checker({
            "qml/models/example.cpp": 'const char* doc = "interfaces::Node* node;";\n',
        })
        self.assertEqual(code, 0, stderr)

    def test_file_single_line_block_comment_is_caught(self):
        code, _, stderr = self._run_checker({
            "qml/models/example.cpp": "interfaces::Node/*foo*/const* node;\n",
        })
        self.assertEqual(code, 1)
        self.assertIn("qml/models/example.cpp", stderr)

    def test_file_allowed_gateway_function_parameter_passes(self):
        code, _, stderr = self._run_checker({
            "qml/core_settings.h": "void helper(interfaces::Node& node);\n",
        })
        self.assertEqual(code, 0, stderr)

    def test_forbidden_accessors(self):
        for name in ("transitionalWallet", "unsafeNodeForStrand", "unsafeWalletForCoreStrand"):
            with self.subTest(name=name):
                self.assertTrue(checker.FORBIDDEN_ACCESSORS_RE.search(f"auto* w = session.{name}();"))

    def test_qml_settings_rejected(self):
        for label, content in (
            ("labs_import", "import Qt.labs.settings 1.0\nItem {}\n"),
            ("qtcore_settings", "import QtCore\nItem { Settings { id: s } }\n"),
            ("appsettings", "Item { AppSettings { id: s } }\n"),
        ):
            with self.subTest(label=label):
                code, _, stderr = self._run_checker({"qml/pages/Example.qml": content})
                self.assertEqual(code, 1)
                self.assertIn("direct QML Settings usage outside PreferencesStore", stderr)

    def test_qml_settings_comments_and_other_types_allowed(self):
        code, _, stderr = self._run_checker({
            "qml/pages/Example.qml": (
                "// Settings { id: ignored }\n"
                '/* import Qt.labs.settings 1.0 */\n'
                'Item { property string label: "AppSettings {}" }\n'
                "SettingsPage { id: page }\n"
            ),
        })
        self.assertEqual(code, 0, stderr)


if __name__ == "__main__":
    unittest.main()
