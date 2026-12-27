// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_FILEPATHS_H
#define BITCOIN_QML_FILEPATHS_H

#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QUrl>

// Pure path conversions for AppFileDialog. Callers own validation and file I/O.
class FilePaths : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QUrl homeFolderUrl READ homeFolderUrl CONSTANT)

public:
    explicit FilePaths(const QString& home = QDir::homePath())
        : m_home{QUrl::fromLocalFile(home)} {}

    QUrl homeFolderUrl() const { return m_home; }

    Q_INVOKABLE QUrl fileUrlInFolder(const QUrl& folder, const QString& file_name) const
    {
        if (!folder.isLocalFile() || folder.path().isEmpty()) return {};
        // Join only the path component. The authority of a network share
        // stays on the URL even on platforms that collapse leading slashes.
        QUrl file{folder};
        file.setPath(QDir(folder.path()).filePath(file_name));
        return file;
    }

    Q_INVOKABLE QUrl folderUrlOfFile(const QUrl& file) const
    {
        if (!file.isLocalFile() || file.path().isEmpty()) return {};
        if (file.host().isEmpty()) return QUrl::fromLocalFile(QFileInfo(file.toLocalFile()).path());
        QUrl folder{file};
        folder.setPath(QFileInfo(file.path()).path());
        return folder;
    }

    Q_INVOKABLE QUrl fileUrlFromPath(const QString& path) const
    {
        const QString trimmed{path.trimmed()};
        if (trimmed.isEmpty()) return {};
        if (trimmed.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive)) {
            const QUrl url{trimmed};
            return url.isValid() && url.isLocalFile() ? url : QUrl{};
        }
        return QUrl::fromLocalFile(trimmed);
    }

    Q_INVOKABLE QUrl folderUrlFromPath(const QString& path) const
    {
        const QUrl file{fileUrlFromPath(path)};
        const QUrl folder{folderUrlOfFile(file)};
        return folder.isEmpty() ? m_home : folder;
    }

    Q_INVOKABLE QString localFilePath(const QString& input) const
    {
        return LocalFilePath(input);
    }

    // Automation and command-line callers can supply native paths. Decode
    // only file URLs, once, so literal percent escapes in paths survive.
    static QString LocalFilePath(const QString& input)
    {
        if (!input.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive)) return input;
        const QUrl url{input};
        return url.isValid() && url.isLocalFile() ? url.toLocalFile() : QString{};
    }

private:
    const QUrl m_home;
};

#endif // BITCOIN_QML_FILEPATHS_H
