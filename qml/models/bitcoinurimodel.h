// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_BITCOINURIMODEL_H
#define BITCOIN_QML_MODELS_BITCOINURIMODEL_H

#include <qml/asynctask.h>

#include <QObject>
#include <QVariantMap>

/** One independent file import per Send form. */
class BitcoinUriFileImport : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool pending READ pending NOTIFY pendingChanged)

public:
    explicit BitcoinUriFileImport(execution::Executor& executor, QObject* parent = nullptr);
    bool pending() const { return m_task.busy(); }
    Q_INVOKABLE void load(const QString& path);
    Q_INVOKABLE void cancel() { m_task.cancel(); }

Q_SIGNALS:
    void pendingChanged();
    void finished(const QVariantMap& result);

private:
    execution::AsyncTask m_task;
};

/**
 * QML-accessible singleton that wraps the BitcoinUri static parser.
 * Registered as "BitcoinUri" in the org.bitcoincore.qt 1.0 module.
 *
 * URI parsing is wallet-agnostic; this class deliberately does not hold
 * a wallet reference so callers do not need a loaded wallet to parse URIs.
 */
class BitcoinUriModel : public QObject
{
    Q_OBJECT
public:
    BitcoinUriModel() = default; // Startup error UI has no executor.
    explicit BitcoinUriModel(execution::Executor& executor) : m_executor(&executor) {}

    /** Parse a bitcoin: URI string. Returns a QVariantMap with keys:
     *  success, error, address, amountSats, hasAmount,
     *  label, hasLabel, uriMessage, hasMessage. */
    Q_INVOKABLE QVariantMap parseBitcoinUri(const QString& uri_text);

    Q_INVOKABLE BitcoinUriFileImport* createFileImport(QObject* owner);

private:
    execution::Executor* const m_executor{nullptr};
};

#endif // BITCOIN_QML_MODELS_BITCOINURIMODEL_H
