// Copyright (c) 2022-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_RPCCONSOLEMODEL_H
#define BITCOIN_QML_MODELS_RPCCONSOLEMODEL_H

#include <qml/asynctask.h>
#include <qml/nodesession.h>

#include <QAbstractListModel>
#include <QColor>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

#include <atomic>
#include <memory>
#include <optional>

/**
 * List model exposing the console output rows.
 *
 * Owned by RpcConsoleModel and exposed to QML via the outputModel property;
 * the MonospaceOutputView in CommandConsole.qml binds to it directly. One row
 * holds one *line* of output, never a whole reply, so the view can virtualize.
 * Rows are capped at kMaxRows; the oldest entries are dropped whole when the
 * cap is hit.
 *
 * Each row carries the content twice: contentHtml for rendering and
 * contentPlain for search offsets, accessibility and copying. Rows appended in
 * one batch share an entry id, so a whole reply can be selected and copied.
 * The rows echoing a submitted command also carry it in the command role, and
 * whether secrets were redacted from it, so the view can offer to run it again.
 */
class RpcOutputListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    enum Role {
        TimestampRole = Qt::UserRole + 1,
        ContentRole,
        PlainContentRole,
        CategoryRole,
        EntryRole,
        CommandRole,
        RedactedRole,
        WalletNameRole,
    };

    /** Counts lines, not characters: one line can hold a whole long reply. */
    static constexpr int kMaxRows = 50000;

    struct OutputLine {
        QString html;
        QString plain;
    };

    struct Row {
        QString timestamp;
        QString contentHtml;
        QString contentPlain;
        int category;
        int entry;
        QString command;
        bool redacted;
        QString walletName;
    };

    explicit RpcOutputListModel(execution::Executor* drop_executor = nullptr, QObject* parent = nullptr);
    ~RpcOutputListModel() override;

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    /** Role values of @p row keyed by role name, as QML's ListModel::get(). */
    Q_INVOKABLE QVariantMap get(int row) const;
    /** The plainContent role of @p row, without building the whole get() map. */
    Q_INVOKABLE QString plainTextAt(int row) const;

    const Row* rowAt(int row) const;

    /** Append a block of lines as one batch; only its first row is stamped. */
    void appendLines(const QString& timestamp, const QVector<OutputLine>& lines, int category,
                     const QString& command = {}, bool redacted = false, const QString& wallet_name = {});
    void resetAll();

Q_SIGNALS:
    void countChanged();

private:
    execution::Executor* m_drop_executor{nullptr};
    QVector<Row> m_rows;
    int m_next_entry{0};
};

class RpcConsoleModel : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool executing READ executing NOTIFY executingChanged)
    Q_PROPERTY(QStringList availableCommands READ availableCommands NOTIFY availableCommandsChanged)
    Q_PROPERTY(RpcOutputListModel* outputModel READ outputModel CONSTANT)
    Q_PROPERTY(QString recallWarning READ recallWarning NOTIFY recallWarningChanged)
    Q_PROPERTY(QColor keyColor MEMBER m_key_color)

public:
    enum MessageCategory {
        CMD_REQUEST = 0,
        CMD_REPLY   = 1,
        CMD_ERROR   = 2
    };
    Q_ENUM(MessageCategory)

    explicit RpcConsoleModel(NodeSession& session, QObject* parent = nullptr);
    ~RpcConsoleModel() override;
    void beginShutdown();

    bool executing() const { return m_executing; }
    QStringList availableCommands() const { return m_available_commands; }
    RpcOutputListModel* outputModel() { return &m_output_model; }
    QString recallWarning() const { return m_recall_warning; }

    Q_INVOKABLE bool submitCommand(const QString& command, const QString& wallet_name = {});
    Q_INVOKABLE bool rerunCommandRow(int row, const QString& wallet_name = {});
    Q_INVOKABLE QString recallCommandRow(int row);
    Q_INVOKABLE QString browseHistory(int direction, const QString& currentText);
    Q_INVOKABLE void resetHistoryNavigation();
    Q_INVOKABLE void clear();

public Q_SLOTS:
    void onNodeInitialized();

Q_SIGNALS:
    void drained();
    void executingChanged();
    void availableCommandsChanged();
    void recallWarningChanged();

private:
    struct HistoryEntry {
        QString command;
        QString wallet_name;
    };

    struct PendingWalletConfirmation {
        QString command;
        QString original_wallet;
        std::optional<QString> warned_target_wallet;
    };

    void appendFormattedRow(const QString& time, int category, const QString& rawText,
                            const QString& command = {}, bool redacted = false,
                            const QString& wallet_name = {});
    bool submitCommandInternal(const QString& command, const QString& wallet_name, bool clear_draft_confirmation);
    void setExecuting(bool executing);
    void setRecallWarning(const QString& warning);

    NodeSession& m_session;
    execution::Strand m_strand;
    std::shared_ptr<std::atomic<RpcConsoleModel*>> m_drain_target;
    execution::AsyncTask m_command_task;
    execution::AsyncTask m_commands_list_task;
    RpcOutputListModel m_output_model;
    QStringList m_available_commands;
    QVector<HistoryEntry> m_history;
    int m_history_idx{-1};
    QString m_pending_text;
    std::optional<PendingWalletConfirmation> m_pending_wallet_confirmation;
    QString m_recall_warning;
    QString m_last_wallet_name;
    bool m_executing{false};
    bool m_stopping{false};
    QColor m_key_color{QStringLiteral("#93C5FD")};
};

#endif // BITCOIN_QML_MODELS_RPCCONSOLEMODEL_H
