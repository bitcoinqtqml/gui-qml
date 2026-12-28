// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15

QtObject {
    property bool pending: false
    signal finished(var result)

    function load(path) { pending = true }
    function cancel() { pending = false }
    function complete(result) {
        if (!pending) return
        pending = false
        finished(result)
    }
}
