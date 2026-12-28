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

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

class WalletDescriptorsModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool canShow READ canShow NOTIFY changed)
    Q_PROPERTY(QVariantList activeExports READ activeExports NOTIFY changed)
    Q_PROPERTY(QVariantList inactiveExports READ inactiveExports NOTIFY changed)
    Q_PROPERTY(int omittedImportCount READ omittedImportCount NOTIFY importDataChanged)
    Q_PROPERTY(QString importJson READ importJson NOTIFY importDataChanged)
    Q_PROPERTY(bool importDataLoading READ importDataLoading NOTIFY importDataChanged)

public:
    explicit WalletDescriptorsModel(std::shared_ptr<WalletSession> session = nullptr,
                                    QObject* parent = nullptr);
    ~WalletDescriptorsModel() override;

    bool canShow() const { return m_can_show; }
    QVariantList activeExports() const { return m_active_exports; }
    QVariantList inactiveExports() const { return m_inactive_exports; }
    int omittedImportCount() const { return m_omitted_import_count; }
    QString importJson() const { return m_import_json; }
    bool importDataLoading() const { return m_import_task && m_import_task->busy(); }

    void stop();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void ensureImportData();
    Q_INVOKABLE QVariantMap exportForAddressType(const QString& address_type) const;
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

    void refreshImportData();

    std::shared_ptr<WalletSession> m_session;
    std::unique_ptr<execution::AsyncTask> m_refresh_task;
    std::unique_ptr<execution::AsyncTask> m_import_task;
    std::shared_ptr<StrandState> m_strand_state{std::make_shared<StrandState>()};
    bool m_stopping{false};
    bool m_can_show{false};
    QVariantList m_active_exports;
    QVariantList m_inactive_exports;
    bool m_import_data_requested{false};
    int m_omitted_import_count{0};
    QString m_import_json;
};

#endif // BITCOIN_QML_MODELS_WALLETDESCRIPTORSMODEL_H
