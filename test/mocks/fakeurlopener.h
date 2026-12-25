// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_TEST_MOCKS_FAKEURLOPENER_H
#define BITCOIN_QML_TEST_MOCKS_FAKEURLOPENER_H

#include <qml/urlopener.h>

#include <QList>
#include <QUrl>

//! Test double for UrlOpener that intercepts the OS handoff while still
//! exercising the production validation and file:// conversion logic.
class FakeUrlOpener : public UrlOpener
{
public:
    explicit FakeUrlOpener(bool open_result = true, QObject* parent = nullptr)
        : UrlOpener(parent)
        , m_open_result(open_result)
    {
    }

    void setOpenResult(bool ok) { m_open_result = ok; }
    const QList<QUrl>& openedUrls() const { return m_opened_urls; }
    QUrl lastOpenedUrl() const { return m_opened_urls.isEmpty() ? QUrl{} : m_opened_urls.last(); }
    void clear() { m_opened_urls.clear(); }

protected:
    bool openExternal(const QUrl& url) const override
    {
        m_opened_urls.append(url);
        return m_open_result;
    }

private:
    bool m_open_result{true};
    mutable QList<QUrl> m_opened_urls;
};

#endif // BITCOIN_QML_TEST_MOCKS_FAKEURLOPENER_H
