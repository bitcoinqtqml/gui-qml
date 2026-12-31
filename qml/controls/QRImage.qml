// Copyright (c) 2025 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

import QtQuick 2.15

Image {
    id: root

    property string code: ""
    property color backgroundColor: Theme.color.qrBackground
    property color foregroundColor: Theme.color.qrForeground

    fillMode: Image.PreserveAspectFit
    smooth: false
    Accessible.role: Accessible.Graphic
    Accessible.name: code.length > 0 ? qsTr("QR code") : ""
    Accessible.ignored: code.length === 0
    source: code.length === 0 ? "" : `image://qr/${encodeURIComponent(root.code)}?&fg=${encodeURIComponent(root.foregroundColor)}&bg=${encodeURIComponent(root.backgroundColor)}`
}
