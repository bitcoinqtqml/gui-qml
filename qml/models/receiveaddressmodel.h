// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_RECEIVEADDRESSMODEL_H
#define BITCOIN_QML_MODELS_RECEIVEADDRESSMODEL_H

#include <qml/asynctask.h>
#include <qml/models/paymentrequest.h>
#include <qml/models/walletpreferences.h>
#include <qml/wallethistory.h>
#include <qml/walletsession.h>

#include <addresstype.h>
#include <outputtype.h>
#include <support/allocators/secure.h>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantList>

class ReceiveAddressModel : public QObject
{
    Q_OBJECT

public:
    enum class Status {
        Idle = 0,
        Pending,
        Ready,
        NeedsUnlock,
        Unlocking,
        Error,
    };
    Q_ENUM(Status)

    enum class DeviceVerificationStatus {
        DeviceVerificationIdle = 0,
        DeviceVerificationVerifying,
        DeviceVerificationVerified,
        DeviceVerificationFailed,
    };
    Q_ENUM(DeviceVerificationStatus)

private:
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(ReceiveAddressModel::Status status READ status NOTIFY stateChanged)
    Q_PROPERTY(QString address READ address NOTIFY addressChanged)
    Q_PROPERTY(QString addressType READ addressType NOTIFY addressChanged)
    Q_PROPERTY(bool paymentReceived READ paymentReceived NOTIFY addressChanged)
    Q_PROPERTY(bool hasUsableAddress READ hasUsableAddress NOTIFY addressChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool unlocking READ unlocking NOTIFY stateChanged)
    Q_PROPERTY(bool needsUnlock READ needsUnlock NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(QString unlockError READ unlockError NOTIFY stateChanged)
    Q_PROPERTY(bool canVerifyOnDevice READ canVerifyOnDevice CONSTANT)
    Q_PROPERTY(ReceiveAddressModel::DeviceVerificationStatus deviceVerificationStatus READ deviceVerificationStatus NOTIFY deviceVerificationChanged)
    Q_PROPERTY(QString deviceVerificationAddress READ deviceVerificationAddress NOTIFY deviceVerificationChanged)
    Q_PROPERTY(QString deviceVerificationError READ deviceVerificationError NOTIFY deviceVerificationChanged)
    Q_PROPERTY(bool verifyingOnDevice READ verifyingOnDevice NOTIFY deviceVerificationChanged)

public:
    explicit ReceiveAddressModel(std::shared_ptr<WalletSession> session,
                                 WalletPreferences preferences,
                                 WalletHistory* history,
                                 PaymentRequest* receiving_address,
                                 PaymentRequest* draft_request,
                                 std::function<void()> on_security_changed = {},
                                 QObject* parent = nullptr);
    ~ReceiveAddressModel() override;

    bool active() const { return m_active; }
    void setActive(bool active);

    Status status() const { return m_status; }
    QString address() const { return m_receiving_address ? m_receiving_address->address() : QString{}; }
    QString addressType() const { return m_receiving_address ? m_receiving_address->addressType() : QString{}; }
    bool paymentReceived() const { return m_receiving_address && m_receiving_address->paymentReceived(); }
    bool hasUsableAddress() const { return !address().isEmpty() && !paymentReceived(); }
    bool busy() const { return m_status == Status::Pending || m_status == Status::Unlocking; }
    bool unlocking() const { return m_status == Status::Unlocking; }
    bool needsUnlock() const { return m_status == Status::NeedsUnlock || m_status == Status::Unlocking; }
    QString error() const { return m_error; }
    QString unlockError() const { return m_unlock_error; }
    bool canVerifyOnDevice() const { return m_session && m_session->hasExternalSigner(); }
    DeviceVerificationStatus deviceVerificationStatus() const { return m_device_verification_status; }
    QString deviceVerificationAddress() const { return m_device_verification_address; }
    QString deviceVerificationError() const { return m_device_verification_error; }
    bool verifyingOnDevice() const { return m_device_verification_in_flight; }

    Q_INVOKABLE bool nextAddress(const QString& address_type = {});
    Q_INVOKABLE bool selectAddressType(const QString& address_type);
    Q_INVOKABLE bool ensureAddress(bool next = false, const QString& address_type = {});
    Q_INVOKABLE bool ensureAddressWithPassphrase(const QString& passphrase, bool next = false, const QString& address_type = {});
    Q_INVOKABLE bool retry();
    Q_INVOKABLE bool unlock(const QString& passphrase);
    Q_INVOKABLE void cancelUnlock();
    Q_INVOKABLE bool verifyAddressOnDevice(const QString& address);
    Q_INVOKABLE void clearDeviceVerification();

    void setSupportedAddressTypes(std::vector<OutputType> types);
    const std::vector<OutputType>& supportedAddressTypes() const { return m_supported_types; }
    QVariantList availableAddressTypes() const;
    QString defaultAddressType() const;
    void setDefaultAddressType(const QString& address_type);
    QString addressTypeLabel(const QString& address_type) const;
    bool isSupportedAddressType(const QString& address_type) const;

    void setAvailable(bool available);
    void setPaused(bool paused);
    void setPickedAddress(const CTxDestination& destination);
    void markAddressPaid(const QString& original_address);
    void resetForTemplate();
    void clearAfterCommit();
    void setSuppressEvaluation(bool suppress);
    void evaluate();
    void stop();

Q_SIGNALS:
    void activeChanged();
    void addressChanged();
    void stateChanged();
    void deviceVerificationChanged();
    void availableAddressTypesChanged();
    void finished(bool success, bool needsUnlock, const QString& error);

private:
    struct PendingRequest {
        std::optional<SecureString> passphrase;
        bool next{false};
        QString address_type;
        bool is_explicit{false};
        bool persist_preferred_type{false};
    };

    struct ActiveRun {
        quint64 generation{0};
        bool next{false};
        QString explicit_address_type;
        bool from_passphrase{false};
        bool is_explicit{false};
        bool persist_preferred_type{false};
        bool was_active{false};
        bool draft_used_receiving{false};
        QString original_address;
    };

    struct RetryIntent {
        bool next{false};
        QString address_type;
        bool persist_preferred_type{false};
    };

    struct EnsureResult {
        bool ok{false};
        bool generated{false};
        bool restored{false};
        bool paid{false};
        bool needs_unlock{false};
        bool security_changed{false};
        QString unlock_error;
        QString type;
        std::optional<CTxDestination> destination;
    };

    bool submitRequest(PendingRequest request);
    bool dispatchRequest(PendingRequest request);
    void wait(PendingRequest request);
    bool isCoveredByActiveRequest(const PendingRequest& incoming) const;
    bool isAvailable() const;
    bool isPickedAddressDraft() const;
    bool hasSavedDraft() const;
    QString desiredTemplateAddressType() const;
    bool needsAutomaticReservation() const;
    void armPreferencesCallback();
    void resumeWaiting();
    void applyEnsureResult(ActiveRun run, EnsureResult out);
    void handleEnsureFailure(ActiveRun run);
    bool failRequest(bool from_passphrase, bool suppress_unlock_prompt,
                     bool next, const QString& address_type, bool persist_preferred_type,
                     const QString& error_override = {});
    void setState(Status status, const QString& error, const QString& unlock_error);
    void setDeviceVerificationState(bool in_flight, DeviceVerificationStatus status,
                                    const QString& address, const QString& error);
    void clearPendingRequests();
    void invalidateReservation(Status status);
    void resetReservedAddress();

    static void ClearPassphrase(std::optional<SecureString>& passphrase);
    static void MergeInto(PendingRequest& target, PendingRequest&& incoming);

    std::shared_ptr<WalletSession> m_session;
    WalletPreferences m_preferences;
    WalletHistory* const m_history;
    QPointer<PaymentRequest> m_receiving_address;
    QPointer<PaymentRequest> m_draft_request;
    std::function<void()> m_on_security_changed;
    std::unique_ptr<execution::AsyncTask> m_reservation_task;
    std::unique_ptr<execution::AsyncTask> m_device_verification_task;
    std::vector<OutputType> m_supported_types;

    std::optional<PendingRequest> m_waiting; // for the preferences or the history
    std::optional<PendingRequest> m_queued;
    std::optional<ActiveRun> m_active_run;
    std::optional<RetryIntent> m_retry;
    quint64 m_generation{0};
    bool m_task_running{false};
    bool m_prefs_callback_armed{false};
    bool m_active{false};
    bool m_available{true};
    bool m_paused{false};
    bool m_needs_recheck{false};
    bool m_awaiting_user_action{false};
    bool m_suppress_evaluation{false};
    bool m_stopping{false};
    Status m_status{Status::Idle};
    QString m_error;
    QString m_unlock_error;
    quint64 m_device_verification_epoch{0};
    bool m_device_verification_in_flight{false};
    DeviceVerificationStatus m_device_verification_status{DeviceVerificationStatus::DeviceVerificationIdle};
    QString m_device_verification_address;
    QString m_device_verification_error;
};

#endif // BITCOIN_QML_MODELS_RECEIVEADDRESSMODEL_H
