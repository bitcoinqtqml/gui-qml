// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_BUMPTRANSACTIONMODEL_H
#define BITCOIN_QML_MODELS_BUMPTRANSACTIONMODEL_H

#include <qml/asynctask.h>
#include <qml/walletsession.h>

#include <consensus/amount.h>
#include <primitives/transaction.h>
#include <psbt.h>
#include <support/allocators/secure.h>
#include <uint256.h>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QObject>
#include <QString>

class BumpTransactionModel : public QObject
{
    Q_OBJECT

public:
    enum State { Idle, Preparing, NeedsConfirmation, Committing, Succeeded, Failed };
    Q_ENUM(State)

    enum ActionType { SpeedUp /*, Cancel */ };
    Q_ENUM(ActionType)

    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(ActionType actionType READ actionType NOTIFY actionTypeChanged)
    Q_PROPERTY(QString oldFee READ oldFee NOTIFY resultChanged)
    Q_PROPERTY(QString newFee READ newFee NOTIFY resultChanged)
    Q_PROPERTY(QString feeIncrease READ feeIncrease NOTIFY resultChanged)
    Q_PROPERTY(QString oldTxid READ oldTxid NOTIFY resultChanged)
    Q_PROPERTY(QString newTxid READ newTxid NOTIFY resultChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY resultChanged)
    Q_PROPERTY(bool needsUnlock READ needsUnlock NOTIFY needsUnlockChanged)
    Q_PROPERTY(bool psbtMode READ psbtMode NOTIFY resultChanged)
    Q_PROPERTY(bool canSignWithExternalSigner READ canSignWithExternalSigner NOTIFY resultChanged)
    Q_PROPERTY(QString psbtBase64 READ psbtBase64 NOTIFY resultChanged)
    Q_PROPERTY(bool savingPsbt READ savingPsbt NOTIFY savingPsbtChanged)

    explicit BumpTransactionModel(std::shared_ptr<WalletSession> session = nullptr, QObject* parent = nullptr);
    ~BumpTransactionModel() override;

    void detachWallet();

    State state() const { return m_state; }
    ActionType actionType() const { return m_action_type; }
    QString oldFee() const;
    QString newFee() const;
    QString feeIncrease() const;
    QString oldTxid() const;
    QString newTxid() const { return m_new_txid; }
    QString errorText() const { return m_error; }
    bool needsUnlock() const { return m_needs_unlock; }
    bool psbtMode() const { return m_psbt_mode; }
    bool canSignWithExternalSigner() const { return m_can_sign_external; }
    QString psbtBase64() const { return m_psbt_base64; }
    bool savingPsbt() const { return m_saving_psbt; }

    Q_INVOKABLE void prepareFeeBump(const QString& txid, unsigned int targetBlocks);
    Q_INVOKABLE bool confirmFeeBump();
    Q_INVOKABLE bool confirmFeeBumpWithPassphrase(const QString& passphrase);
    Q_INVOKABLE bool saveBumpPsbt(const QString& path);
    Q_INVOKABLE void reset();
    void setDisplayUnit(int unit);
    void setSecurityStateChangedFn(std::function<void()> fn);

Q_SIGNALS:
    void stateChanged();
    void actionTypeChanged();
    void resultChanged();
    void needsUnlockChanged();
    void savingPsbtChanged();
    void psbtSaveFinished(const QString& error);

private:
    void setState(State state);
    void setActionType(ActionType type);
    void setError(const QString& error);
    void setNeedsUnlock(bool needs_unlock);
    void setUnlockRequired(const QString& error);
    void setSavingPsbt(bool saving);
    bool confirmFeeBumpInternal(std::optional<SecureString> passphrase);

    std::shared_ptr<WalletSession> m_session;
    std::unique_ptr<execution::AsyncTask> m_task;
    std::unique_ptr<execution::AsyncTask> m_psbt_save_task;
    std::function<void()> m_security_state_changed_fn;
    State m_state{Idle};
    ActionType m_action_type{SpeedUp};
    CAmount m_old_fee{0};
    CAmount m_new_fee{0};
    CMutableTransaction m_bump_mtx;
    std::optional<PartiallySignedTransaction> m_bump_psbt;
    QString m_psbt_base64;
    Txid m_original_txid;
    QString m_new_txid;
    QString m_error;
    int m_display_unit{0};
    bool m_needs_unlock{false};
    bool m_psbt_mode{false};
    bool m_can_sign_external{false};
    bool m_saving_psbt{false};
};

#endif // BITCOIN_QML_MODELS_BUMPTRANSACTIONMODEL_H
