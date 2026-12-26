// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_URLOPENER_H
#define BITCOIN_QML_URLOPENER_H

#include <QDesktopServices>
#include <QObject>
#include <QString>
#include <QUrl>

//! Hands an external URL or local path to the operating system's default handler.
//!
//! This is the single point where the app leaves for an external application:
//! - QML callers go through openUrl(), which enforces an http/https allowlist
//!   so a future caller cannot inherit an unchecked handoff to the OS handler
//!   registry.
//! - C++ callers with validated paths (such as debug.log or a wallet folder)
//!   go through the non-invokable openLocalPath().
//!
//! Test doubles subclass UrlOpener and override openExternal() so the real
//! scheme validation and file:// conversion still run without launching an
//! external application.
class UrlOpener : public QObject
{
    Q_OBJECT

public:
    explicit UrlOpener(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

    ~UrlOpener() override = default;

    //! Returns false when the URL is malformed, uses a scheme other than
    //! http/https, or no handler could be launched for it.
    //!
    //! Note that a launched handler that later fails still reports success:
    //! the platform only tells us whether a handler was started.
    Q_INVOKABLE bool openUrl(const QString& url) const
    {
        const QUrl parsed(url, QUrl::StrictMode);
        if (!parsed.isValid() || parsed.host().isEmpty()) return false;
        const QString scheme = parsed.scheme().toLower();
        if (scheme != QStringLiteral("http") && scheme != QStringLiteral("https")) return false;
        return openExternal(parsed);
    }

    //! Hands a local file or directory path to the OS handler.
    //! Intentionally not Q_INVOKABLE: only C++ callers with validated paths
    //! may open local files or directories.
    bool openLocalPath(const QString& path) const
    {
        if (path.isEmpty()) return false;
        return openExternal(QUrl::fromLocalFile(path));
    }

protected:
    virtual bool openExternal(const QUrl& url) const
    {
        return QDesktopServices::openUrl(url);
    }
};

#endif // BITCOIN_QML_URLOPENER_H
