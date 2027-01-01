// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_WALLETDESCRIPTORSMODEL_H
#define BITCOIN_QML_MODELS_WALLETDESCRIPTORSMODEL_H

#include <qml/asynctask.h>
#include <qml/walletsession.h>

#include <uint256.h>

#include <memory>
#include <utility>
#include <vector>

#include <QAbstractListModel>
#include <QHash>
#include <QObject>
#include <QString>

namespace listdiff { struct ModelAccess; }

struct WalletDescriptorParts {
    QString opening;
    QString origin;
    QString key;
    QString path;
    QString closing;
    QString checksum;

    bool isValid() const { return !opening.isEmpty(); }
    bool operator==(const WalletDescriptorParts&) const = default;
};

struct WalletDescriptorExport {
    QString row_key;
    QString id;
    QString label;
    QString description;
    QString script_name;
    QString descriptor;
    WalletDescriptorParts parts;
    QString receive_chain;
    QString change_chain;
    bool covers_change{false};
    QString xpub;
    QString extended_key;
    QString fingerprint;
    QString derivation_path;

    bool operator==(const WalletDescriptorExport&) const = default;
};

class WalletDescriptorsModel;

class WalletDescriptorExportItem : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool valid READ valid NOTIFY changed)
    Q_PROPERTY(bool hasPreviousKeys READ hasPreviousKeys NOTIFY changed)
    Q_PROPERTY(QString id READ id NOTIFY changed)
    Q_PROPERTY(QString label READ label NOTIFY changed)
    Q_PROPERTY(QString description READ description NOTIFY changed)
    Q_PROPERTY(QString scriptName READ scriptName NOTIFY changed)
    Q_PROPERTY(QString descriptor READ descriptor NOTIFY changed)
    Q_PROPERTY(bool hasDescriptorParts READ hasDescriptorParts NOTIFY changed)
    Q_PROPERTY(QString partsOpening READ partsOpening NOTIFY changed)
    Q_PROPERTY(QString partsOrigin READ partsOrigin NOTIFY changed)
    Q_PROPERTY(QString partsKey READ partsKey NOTIFY changed)
    Q_PROPERTY(QString partsPath READ partsPath NOTIFY changed)
    Q_PROPERTY(QString partsClosing READ partsClosing NOTIFY changed)
    Q_PROPERTY(QString partsChecksum READ partsChecksum NOTIFY changed)
    Q_PROPERTY(QString receiveChain READ receiveChain NOTIFY changed)
    Q_PROPERTY(QString changeChain READ changeChain NOTIFY changed)
    Q_PROPERTY(bool coversChange READ coversChange NOTIFY changed)
    Q_PROPERTY(QString xpub READ xpub NOTIFY changed)
    Q_PROPERTY(QString extendedKey READ extendedKey NOTIFY changed)
    Q_PROPERTY(QString fingerprint READ fingerprint NOTIFY changed)
    Q_PROPERTY(QString derivationPath READ derivationPath NOTIFY changed)

public:
    WalletDescriptorExportItem(QString address_type, const WalletDescriptorsModel& model, QObject* parent = nullptr);

    bool valid() const;
    bool hasPreviousKeys() const;
    QString id() const;
    QString label() const;
    QString description() const;
    QString scriptName() const;
    QString descriptor() const;
    bool hasDescriptorParts() const;
    QString partsOpening() const;
    QString partsOrigin() const;
    QString partsKey() const;
    QString partsPath() const;
    QString partsClosing() const;
    QString partsChecksum() const;
    QString receiveChain() const;
    QString changeChain() const;
    bool coversChange() const;
    QString xpub() const;
    QString extendedKey() const;
    QString fingerprint() const;
    QString derivationPath() const;

Q_SIGNALS:
    void changed();

private:
    const WalletDescriptorExport* activeExport() const;

    QString m_address_type;
    const WalletDescriptorsModel& m_model;
};

class WalletDescriptorExportListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        LabelRole,
        DescriptionRole,
        ScriptNameRole,
        DescriptorRole,
        HasDescriptorPartsRole,
        PartsOpeningRole,
        PartsOriginRole,
        PartsKeyRole,
        PartsPathRole,
        PartsClosingRole,
        PartsChecksumRole,
        ReceiveChainRole,
        ChangeChainRole,
        CoversChangeRole,
        XpubRole,
        ExtendedKeyRole,
        FingerprintRole,
        DerivationPathRole,
    };

    explicit WalletDescriptorExportListModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return static_cast<int>(m_rows.size()); }
    bool isEmpty() const { return m_rows.empty(); }
    const std::vector<WalletDescriptorExport>& rows() const { return m_rows; }
    Q_INVOKABLE QString idAt(int index) const;

    void sync(std::vector<WalletDescriptorExport> next);

Q_SIGNALS:
    void countChanged();

private:
    friend struct listdiff::ModelAccess;
    std::vector<WalletDescriptorExport> m_rows;
};

class WalletDescriptorsModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool canShow READ canShow NOTIFY changed)
    Q_PROPERTY(bool coversChange READ coversChange NOTIFY changed)
    Q_PROPERTY(QString sharedFingerprint READ sharedFingerprint NOTIFY changed)
    Q_PROPERTY(WalletDescriptorExportListModel* activeExports READ activeExports CONSTANT)
    Q_PROPERTY(WalletDescriptorExportListModel* inactiveExports READ inactiveExports CONSTANT)
    Q_PROPERTY(int omittedImportCount READ omittedImportCount NOTIFY importDataChanged)
    Q_PROPERTY(QString importJson READ importJson NOTIFY importDataChanged)
    Q_PROPERTY(bool importDataLoading READ importDataLoading NOTIFY importDataChanged)

public:
    explicit WalletDescriptorsModel(std::shared_ptr<WalletSession> session = nullptr,
                                    QObject* parent = nullptr);
    ~WalletDescriptorsModel() override;

    bool canShow() const;
    bool coversChange() const;
    QString sharedFingerprint() const;
    WalletDescriptorExportListModel* activeExports() { return &m_active_exports; }
    WalletDescriptorExportListModel* inactiveExports() { return &m_inactive_exports; }
    int omittedImportCount() const { return m_omitted_import_count; }
    QString importJson() const { return m_import_json; }
    bool importDataLoading() const { return m_import_task && m_import_task->busy(); }

    void stop();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void ensureImportData();
    Q_INVOKABLE WalletDescriptorExportItem* exportForAddressType(const QString& address_type);
    Q_INVOKABLE bool hasPreviousKeysFor(const QString& address_type) const;

Q_SIGNALS:
    void changed();
    void importDataChanged();

private:
    struct StrandState {
        bool initialized{false};
        // Descriptor IDs, with whether each inactive one is used, as last seen on the strand.
        std::vector<std::pair<uint256, bool>> descriptor_state;
    };

    friend class WalletDescriptorExportItem;

    void onTransactionChanged();
    void refreshImportData();
    const WalletDescriptorExport* findActiveExport(const QString& address_type) const;

    std::shared_ptr<WalletSession> m_session;
    std::unique_ptr<execution::AsyncTask> m_refresh_task;
    std::unique_ptr<execution::AsyncTask> m_import_task;
    std::shared_ptr<StrandState> m_strand_state{std::make_shared<StrandState>()};
    bool m_stopping{false};
    bool m_initialized{false};
    bool m_has_unused_inactive{false};
    WalletDescriptorExportListModel m_active_exports;
    WalletDescriptorExportListModel m_inactive_exports;
    QHash<QString, WalletDescriptorExportItem*> m_active_items;
    bool m_import_data_requested{false};
    int m_omitted_import_count{0};
    QString m_import_json;
};

#endif // BITCOIN_QML_MODELS_WALLETDESCRIPTORSMODEL_H
