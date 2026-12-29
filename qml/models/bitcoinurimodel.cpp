// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/filepaths.h>
#include <qml/models/bitcoinurimodel.h>

#include <qml/models/bitcoinuri.h>

#include <QFile>
#include <QFileInfo>
#include <QVariantMap>

namespace {
QVariantMap BuildBitcoinUriResultMap(const BitcoinUriParseResult& r)
{
    return {
        {QStringLiteral("success"),    r.success},
        {QStringLiteral("error"),      r.error},
        {QStringLiteral("address"),    r.address},
        {QStringLiteral("amountSats"), static_cast<qlonglong>(r.amount_sats)},
        {QStringLiteral("hasAmount"),  r.has_amount},
        {QStringLiteral("label"),      r.label},
        {QStringLiteral("hasLabel"),   r.has_label},
        // Key is "uriMessage" (not "message") to avoid shadowing the JavaScript
        // built-in Error.message property when this map is used in QML.
        {QStringLiteral("uriMessage"), r.message},
        {QStringLiteral("hasMessage"), r.has_message},
    };
}

BitcoinUriParseResult FileError(const QString& message)
{
    BitcoinUriParseResult result;
    result.error = message;
    return result;
}

BitcoinUriParseResult ReadPaymentFile(const QString& path)
{
    constexpr qint64 MAX_FILE_SIZE = 1024 * 1024; // 1 MiB
    const QString local_path = FilePaths::LocalFilePath(path);
    const QFileInfo info{local_path};
    if (info.exists() && !info.isFile()) {
        return FileError(BitcoinUriModel::tr("Cannot read payment request: not a regular file."));
    }
    QFile file(local_path);
    if (!file.open(QIODevice::ReadOnly)) {
        return FileError(BitcoinUriModel::tr("Cannot open file: %1").arg(file.errorString()));
    }
    // Skip large files and also bound the read in case the file grows.
    const auto too_large = [] { return FileError(BitcoinUriModel::tr("File is too large to be a payment URI.")); };
    if (file.size() > MAX_FILE_SIZE) return too_large();
    const QByteArray data = file.read(MAX_FILE_SIZE + 1);
    if (file.error() != QFileDevice::NoError) {
        return FileError(BitcoinUriModel::tr("Cannot read file: %1").arg(file.errorString()));
    }
    if (data.size() > MAX_FILE_SIZE) return too_large();
    return BitcoinUri::Parse(QString::fromUtf8(data).trimmed());
}
} // namespace

BitcoinUriFileImport::BitcoinUriFileImport(execution::Executor& executor, QObject* parent)
    : QObject(parent),
      m_task(executor, execution::SingleFlightPolicy::CancelPrevious, [this] { Q_EMIT pendingChanged(); })
{
}

void BitcoinUriFileImport::load(const QString& path)
{
    const auto failed = [this](std::exception_ptr) {
        Q_EMIT finished(BuildBitcoinUriResultMap(FileError(tr("Could not read payment request file."))));
    };
    if (!m_task.run([path] { return ReadPaymentFile(path); },
                    [this](const BitcoinUriParseResult& result) { Q_EMIT finished(BuildBitcoinUriResultMap(result)); },
                    failed)) {
        failed(nullptr);
    }
}

BitcoinUriFileImport* BitcoinUriModel::createFileImport(QObject* owner)
{
    return m_executor ? new BitcoinUriFileImport(*m_executor, owner) : nullptr;
}

QVariantMap BitcoinUriModel::parseBitcoinUri(const QString& uri_text)
{
    return BuildBitcoinUriResultMap(BitcoinUri::Parse(uri_text));
}
