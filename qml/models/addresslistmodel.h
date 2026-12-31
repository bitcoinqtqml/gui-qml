// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_ADDRESSLISTMODEL_H
#define BITCOIN_QML_MODELS_ADDRESSLISTMODEL_H

#include <qml/asynctask.h>
#include <qml/walletcoins.h>
#include <qml/walletsession.h>

#include <consensus/amount.h>

#include <QAbstractListModel>
#include <QHash>
#include <QString>
#include <QVariantMap>

#include <cstdint>
#include <memory>
#include <vector>

class WalletQmlModel;

namespace listdiff { struct ModelAccess; }
struct HistoryRecord;

class AddressListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(Category category READ category WRITE setCategory NOTIFY categoryChanged)
    Q_PROPERTY(bool showUsed READ showUsed WRITE setShowUsed NOTIFY showUsedChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedAddress READ selectedAddress NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedLabel READ selectedLabel NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedAmount READ selectedAmount NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedHasAmount READ selectedHasAmount NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedCategory READ selectedCategory NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedScriptType READ selectedScriptType NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedUsed READ selectedUsed NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedCanEditLabel READ selectedCanEditLabel NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedCanCreatePaymentRequest READ selectedCanCreatePaymentRequest NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedHasPaymentRequest READ selectedHasPaymentRequest NOTIFY selectionChanged)

public:
    enum Category {
        SingleUse,
        Change
    };
    Q_ENUM(Category)

    enum AddressRoles {
        AddressRole = Qt::UserRole + 1,
        FormattedAddressRole,
        EllipsesAddressRole,
        LabelRole,
        PendingLabelRole,
        CategoryRole,
        UsedRole,
        CurrentBalanceRole,
        DisplayAmountRole,
        HasAmountRole,
        ScriptTypeRole,
        CanEditLabelRole,
        CanCreatePaymentRequestRole
    };

    explicit AddressListModel(WalletQmlModel* parent = nullptr);
    ~AddressListModel() override;

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int count() const;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    Category category() const;
    void setCategory(Category category);
    bool showUsed() const;
    void setShowUsed(bool show_used);
    bool hasSelection() const { return m_selected.has_selection; }
    QString selectedAddress() const { return m_selected.address; }
    QString selectedLabel() const { return m_selected.label; }
    QString selectedAmount() const { return m_selected.amount; }
    bool selectedHasAmount() const { return m_selected.has_amount; }
    QString selectedCategory() const { return m_selected.category; }
    QString selectedScriptType() const { return m_selected.script_type; }
    bool selectedUsed() const { return m_selected.used; }
    bool selectedCanEditLabel() const { return m_selected.can_edit_label; }
    bool selectedCanCreatePaymentRequest() const { return m_selected.can_create_payment_request; }
    bool selectedHasPaymentRequest() const { return m_selected.has_payment_request; }
    void setDisplayUnit(int unit);
    void stop();

    Q_INVOKABLE void refresh();
    Q_INVOKABLE bool setAddressLabel(const QString& address, const QString& label);
    Q_INVOKABLE bool selectAddress(const QString& address);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE QString pendingNote(const QString& address, const QString& fallback = {}) const;
    Q_INVOKABLE void setPendingNote(const QString& address, const QString& note);
    Q_INVOKABLE void clearPendingNote(const QString& address);
    Q_INVOKABLE QString addressAt(int row) const;
    //! Current used status and amount of one address in the selected category,
    //! including a used address hidden from the list. Empty when not found.
    Q_INVOKABLE QVariantMap entryForAddress(const QString& address) const;

Q_SIGNALS:
    void categoryChanged();
    void showUsedChanged();
    void countChanged();
    void selectionChanged();
    void pendingNotesChanged();
    void labelSaveFailed(const QString& address);

private:
    friend struct listdiff::ModelAccess;
    struct AddressEntry {
        QString address;
        QString label;
        Category category{SingleUse};
        bool used{false};
        CAmount current_balance{0};
        QString script_type;
        bool can_edit_label{false};
        bool can_create_payment_request{false};

        bool operator==(const AddressEntry&) const = default;
    };

    struct SelectedState {
        bool has_selection{false};
        QString address;
        QString label;
        QString amount;
        bool has_amount{false};
        QString category;
        QString script_type;
        bool used{false};
        bool can_edit_label{false};
        bool can_create_payment_request{false};
        bool has_payment_request{false};

        bool operator==(const SelectedState&) const = default;
    };

    struct PendingNote {
        QString text;
        uint64_t revision{0};
    };

    struct InFlightLabelSave {
        QString label;
        uint64_t request_id{0};
        uint64_t pending_revision{0};
    };

    struct Snapshot {
        std::vector<AddressEntry> receive_entries;
        std::vector<AddressEntry> change_entries;
    };

    const AddressEntry* findEntry(const QString& address) const;
    QString submittedOrSavedLabel(const AddressEntry& entry) const;
    uint64_t ensurePendingNoteForCommit(const QString& address, const QString& label);
    bool hasPaymentRequestForAddress(const QString& address) const;
    void notifyLabelRolesChanged(const QString& address, const QList<int>& roles);
    void reconcileSelection();
    void rebuildVisible();
    static Snapshot CollectSnapshot(interfaces::Wallet& wallet,
                                    const std::vector<WalletCoins::CoinPtr>& coins,
                                    const QHash<QString, QStringList>& paid,
                                    const QHash<QString, std::shared_ptr<const HistoryRecord>>& transactions);

    WalletQmlModel* m_wallet_model{nullptr};
    std::shared_ptr<WalletSession> m_session;
    std::unique_ptr<execution::AsyncTask> m_refresh_task;
    std::vector<AddressEntry> m_all_receive;
    std::vector<AddressEntry> m_all_change;
    std::vector<AddressEntry> m_entries;
    //! Used receive addresses left out of m_entries while used ones are hidden.
    std::vector<AddressEntry> m_hidden_entries;
    QString m_selected_address;
    SelectedState m_selected;
    QHash<QString, PendingNote> m_pending_notes;
    QHash<QString, InFlightLabelSave> m_in_flight_labels;
    uint64_t m_next_note_revision{1};
    uint64_t m_next_label_save_id{1};
    Category m_category{SingleUse};
    bool m_show_used{false};
    bool m_stopped{false};
    int m_display_unit{0};
};

#endif // BITCOIN_QML_MODELS_ADDRESSLISTMODEL_H
