// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/receiveaddressmodel.h>

#include <qml/models/walletunlock.h>
#include <qml/util.h>

#include <interfaces/wallet.h>
#include <key_io.h>
#include <script/solver.h>
#include <util/result.h>
#include <wallet/types.h>

#include <QVariantMap>

#include <algorithm>
#include <exception>
#include <utility>

namespace {

QString OutputTypeDescription(OutputType type)
{
    switch (type) {
    case OutputType::BECH32M:
        return QObject::tr("Lower fees · Better privacy");
    case OutputType::BECH32:
        return QObject::tr("Lower fees · Widely supported");
    case OutputType::P2SH_SEGWIT:
        return QObject::tr("Higher fees · Backward compatible");
    case OutputType::LEGACY:
        return QObject::tr("Higher fees · Not recommended");
    case OutputType::UNKNOWN:
        return {};
    }
    return {};
}

} // namespace

ReceiveAddressModel::ReceiveAddressModel(std::shared_ptr<WalletSession> session,
                                         WalletPreferences preferences,
                                         WalletHistory* history,
                                         PaymentRequest* receiving_address,
                                         PaymentRequest* draft_request,
                                         std::function<void()> on_security_changed,
                                         QObject* parent)
    : QObject(parent)
    , m_session(std::move(session))
    , m_preferences(std::move(preferences))
    , m_history(history)
    , m_receiving_address(receiving_address)
    , m_draft_request(draft_request)
    , m_on_security_changed(std::move(on_security_changed))
{
    if (m_session) {
        m_supported_types = m_session->supportedReceiveAddressTypes();
        m_available = !m_session->isUnloaded() && !m_session->isClosing();
        m_reservation_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(),
            execution::TaskPolicy::RejectIfBusy);
        m_device_verification_task = std::make_unique<execution::AsyncTask>(
            m_session->strand(),
            execution::TaskPolicy::RejectIfBusy);
    } else {
        m_available = false;
    }

    connect(m_history, &WalletHistory::stateChanged, this, [this] {
        if (m_waiting && !m_history->loading()) resumeWaiting();
    });

    if (m_receiving_address) {
        connect(m_receiving_address, &PaymentRequest::addressChanged, this, &ReceiveAddressModel::addressChanged);
        connect(m_receiving_address, &PaymentRequest::addressTypeChanged, this, &ReceiveAddressModel::addressChanged);
        connect(m_receiving_address, &PaymentRequest::paymentReceivedChanged, this, [this] {
            Q_EMIT addressChanged();
            evaluate();
        });
    }

    if (m_draft_request) {
        connect(m_draft_request, &PaymentRequest::idChanged, this, &ReceiveAddressModel::evaluate);
        connect(m_draft_request, &PaymentRequest::addressChanged, this, &ReceiveAddressModel::evaluate);
        connect(m_draft_request, &PaymentRequest::addressTypeChanged, this, &ReceiveAddressModel::evaluate);
    }
}

ReceiveAddressModel::~ReceiveAddressModel()
{
    stop();
}

void ReceiveAddressModel::ClearPassphrase(std::optional<SecureString>& passphrase)
{
    if (passphrase.has_value()) {
        QmlUtil::ClearSecureString(*passphrase);
        passphrase.reset();
    }
}

void ReceiveAddressModel::MergeInto(PendingRequest& target, PendingRequest&& incoming)
{
    target.next = target.next || incoming.next;
    if (!incoming.address_type.isEmpty()) {
        target.address_type = incoming.address_type;
        target.persist_preferred_type = incoming.persist_preferred_type;
    } else if (incoming.persist_preferred_type) {
        target.persist_preferred_type = true;
    }
    target.is_explicit = target.is_explicit || incoming.is_explicit;
    if (incoming.passphrase.has_value()) {
        ClearPassphrase(target.passphrase);
        target.passphrase = std::move(incoming.passphrase);
    }
}

void ReceiveAddressModel::setActive(bool active)
{
    if (m_active == active) return;
    m_active = active;
    Q_EMIT activeChanged();

    if (m_stopping) return;

    if (m_active) {
        m_awaiting_user_action = false;
        if (m_status == Status::Error && hasUsableAddress()) {
            m_retry.reset();
            setState(Status::Ready, {}, {});
        }
        evaluate();
        return;
    }

    // A hidden page must not start a pending automatic reservation or keep an
    // unlock prompt active while hidden.
    if (m_waiting && !m_waiting->is_explicit) {
        ClearPassphrase(m_waiting->passphrase);
        m_waiting.reset();
        if (!m_task_running) {
            setState(hasUsableAddress() ? Status::Ready : Status::Idle, {}, {});
        }
    }
    if (m_status == Status::NeedsUnlock) {
        setState(hasUsableAddress() ? Status::Ready : Status::Idle, {}, {});
    }
}

void ReceiveAddressModel::setSupportedAddressTypes(std::vector<OutputType> types)
{
    if (m_supported_types == types) return;
    m_supported_types = std::move(types);
    Q_EMIT availableAddressTypesChanged();
    evaluate();
}

QVariantList ReceiveAddressModel::availableAddressTypes() const
{
    if (!m_session) return {};
    QVariantList types;
    for (const OutputType type : m_supported_types) {
        QVariantMap item;
        item.insert(QStringLiteral("id"), QmlUtil::OutputTypeId(type));
        item.insert(QStringLiteral("label"), QmlUtil::OutputTypeLabel(type));
        item.insert(QStringLiteral("description"), OutputTypeDescription(type));
        types.append(item);
    }
    return types;
}

QString ReceiveAddressModel::defaultAddressType() const
{
    auto supports = [&](const QString& id) {
        return !id.isEmpty() && std::any_of(m_supported_types.begin(), m_supported_types.end(), [&](OutputType type) {
            return QmlUtil::OutputTypeId(type) == id;
        });
    };

    if (supports(m_preferences.preferredReceiveAddressType())) return m_preferences.preferredReceiveAddressType();
    if (supports(m_preferences.configuredAddressType())) return m_preferences.configuredAddressType();

    // The list starts with Taproot, falling back to the first supported type.
    return m_supported_types.empty() ? QString{} : QmlUtil::OutputTypeId(m_supported_types.front());
}

void ReceiveAddressModel::setDefaultAddressType(const QString& address_type)
{
    if (m_stopping) return;
    for (const OutputType type : m_supported_types) {
        if (QmlUtil::OutputTypeId(type) != address_type) continue;
        m_preferences.setPreferredReceiveAddressType(address_type);
        return;
    }
}

QString ReceiveAddressModel::addressTypeLabel(const QString& address_type) const
{
    for (const OutputType type : m_supported_types) {
        if (QmlUtil::OutputTypeId(type) == address_type) {
            return QmlUtil::OutputTypeLabel(type);
        }
    }
    return {};
}

bool ReceiveAddressModel::isSupportedAddressType(const QString& address_type) const
{
    if (address_type.isEmpty()) return false;
    return std::any_of(m_supported_types.begin(), m_supported_types.end(), [&](OutputType type) {
        return QmlUtil::OutputTypeId(type) == address_type;
    }) && ParseOutputType(address_type.toStdString()).has_value();
}

void ReceiveAddressModel::setAvailable(bool available)
{
    if (m_available == available) return;
    m_available = available;
    if (!m_available) {
        invalidateReservation(Status::Idle);
        clearDeviceVerification();
        return;
    }
    evaluate();
}

void ReceiveAddressModel::setPaused(bool paused)
{
    if (m_paused == paused) return;
    m_paused = paused;
    if (m_paused) {
        m_needs_recheck = true;
        invalidateReservation(Status::Idle);
        return;
    }
    m_awaiting_user_action = false;
    evaluate();
}

void ReceiveAddressModel::setPickedAddress(const CTxDestination& destination)
{
    if (m_stopping || !m_receiving_address) return;
    const bool prev_suppress = m_suppress_evaluation;
    m_suppress_evaluation = true;
    m_receiving_address->clear();
    m_receiving_address->setDestination(destination);
    m_preferences.setReservedReceiveAddress(m_receiving_address->address());
    m_needs_recheck = false;
    m_awaiting_user_action = false;
    invalidateReservation(Status::Ready);
    m_suppress_evaluation = prev_suppress;
}

void ReceiveAddressModel::markAddressPaid(const QString& original_address)
{
    if (m_stopping || original_address.isEmpty() || !m_receiving_address) return;
    if (m_receiving_address->address() != original_address) return;
    if (!m_receiving_address->paymentReceived()) {
        m_receiving_address->setPaymentReceived(true);
    } else {
        evaluate();
    }
}

void ReceiveAddressModel::resetReservedAddress()
{
    if (m_stopping || !m_receiving_address) return;
    const bool prev_suppress = m_suppress_evaluation;
    m_suppress_evaluation = true;
    m_preferences.setReservedReceiveAddress({});
    m_receiving_address->clear();
    m_awaiting_user_action = false;
    invalidateReservation(Status::Idle);
    m_suppress_evaluation = prev_suppress;
    evaluate();
}

void ReceiveAddressModel::resetForTemplate()
{
    resetReservedAddress();
}

void ReceiveAddressModel::clearAfterCommit()
{
    resetReservedAddress();
}

void ReceiveAddressModel::setSuppressEvaluation(bool suppress)
{
    if (m_suppress_evaluation == suppress) return;
    m_suppress_evaluation = suppress;
    if (!m_suppress_evaluation) {
        evaluate();
    }
}

void ReceiveAddressModel::stop()
{
    if (m_stopping) return;
    m_stopping = true;
    ++m_generation;
    m_prefs_callback_armed = false;
    m_task_running = false;
    m_active_run.reset();
    clearPendingRequests();
    m_retry.reset();
    if (m_reservation_task) {
        m_reservation_task->stop();
    }
    if (m_device_verification_task) {
        m_device_verification_task->stop();
    }
    ++m_device_verification_epoch;
    setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationIdle, {}, {});
    setState(Status::Idle, {}, {});
}

bool ReceiveAddressModel::nextAddress(const QString& address_type)
{
    return ensureAddress(/*next=*/true, address_type);
}

bool ReceiveAddressModel::selectAddressType(const QString& address_type)
{
    return ensureAddress(/*next=*/false, address_type);
}

bool ReceiveAddressModel::ensureAddress(bool next, const QString& address_type)
{
    m_awaiting_user_action = false;
    return submitRequest(PendingRequest{
        std::nullopt,
        next,
        address_type,
        /*is_explicit=*/true,
        /*persist_preferred_type=*/!address_type.isEmpty(),
    });
}

bool ReceiveAddressModel::ensureAddressWithPassphrase(const QString& passphrase, bool next, const QString& address_type)
{
    m_awaiting_user_action = false;
    return submitRequest(PendingRequest{
        std::optional<SecureString>{QmlUtil::SecureStringFromQString(passphrase)},
        next,
        address_type,
        /*is_explicit=*/true,
        /*persist_preferred_type=*/!address_type.isEmpty(),
    });
}

bool ReceiveAddressModel::retry()
{
    if (m_history->failed()) m_history->reload();
    m_awaiting_user_action = false;
    if (m_retry) {
        const RetryIntent intent = *m_retry;
        return submitRequest(PendingRequest{
            std::nullopt,
            intent.next,
            intent.address_type,
            /*is_explicit=*/true,
            intent.persist_preferred_type,
        });
    }
    return submitRequest(PendingRequest{
        std::nullopt,
        /*next=*/false,
        desiredTemplateAddressType(),
        /*is_explicit=*/true,
        /*persist_preferred_type=*/false,
    });
}

bool ReceiveAddressModel::unlock(const QString& passphrase)
{
    m_awaiting_user_action = false;
    if (m_retry) {
        const RetryIntent intent = *m_retry;
        return submitRequest(PendingRequest{
            std::optional<SecureString>{QmlUtil::SecureStringFromQString(passphrase)},
            intent.next,
            intent.address_type,
            /*is_explicit=*/true,
            intent.persist_preferred_type,
        });
    }
    return submitRequest(PendingRequest{
        std::optional<SecureString>{QmlUtil::SecureStringFromQString(passphrase)},
        /*next=*/false,
        desiredTemplateAddressType(),
        /*is_explicit=*/true,
        /*persist_preferred_type=*/false,
    });
}

void ReceiveAddressModel::cancelUnlock()
{
    if (m_status != Status::NeedsUnlock) return;
    clearPendingRequests();
    if (hasUsableAddress()) {
        m_retry.reset();
        m_awaiting_user_action = false;
        setState(Status::Ready, {}, {});
    } else {
        m_awaiting_user_action = true;
        setState(Status::Idle, {}, {});
    }
}

void ReceiveAddressModel::setDeviceVerificationState(bool in_flight,
                                                     DeviceVerificationStatus status,
                                                     const QString& address,
                                                     const QString& error)
{
    if (m_device_verification_in_flight == in_flight
        && m_device_verification_status == status
        && m_device_verification_address == address
        && m_device_verification_error == error) {
        return;
    }
    m_device_verification_in_flight = in_flight;
    m_device_verification_status = status;
    m_device_verification_address = address;
    m_device_verification_error = error;
    Q_EMIT deviceVerificationChanged();
}

void ReceiveAddressModel::clearDeviceVerification()
{
    // Advance the epoch so an already in-flight displayAddress() call clears
    // m_device_verification_in_flight on completion without publishing a stale
    // result or error, while keeping single-flight protection active.
    ++m_device_verification_epoch;
    setDeviceVerificationState(m_device_verification_in_flight,
                               DeviceVerificationStatus::DeviceVerificationIdle, {}, {});
}

bool ReceiveAddressModel::verifyAddressOnDevice(const QString& address)
{
    if (m_stopping || !isAvailable() || !m_device_verification_task || verifyingOnDevice()) {
        return false;
    }

    const QString trimmed = address.trimmed();
    if (!m_session->hasExternalSigner()) {
        //: Error shown if device address verification is requested for a wallet without an external signer.
        setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationFailed, trimmed,
                                   tr("This wallet does not use an external signer."));
        return false;
    }

    const CTxDestination destination = DecodeDestination(trimmed.toStdString());
    if (!IsValidDestination(destination)) {
        //: Error shown when an invalid Bitcoin address is passed for device verification.
        setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationFailed, trimmed,
                                   tr("The address is not valid."));
        return false;
    }

    const quint64 req_epoch = ++m_device_verification_epoch;
    setDeviceVerificationState(/*in_flight=*/true, DeviceVerificationStatus::DeviceVerificationVerifying, trimmed, {});

    struct VerifyResult {
        bool ok{false};
        QString error;
    };

    const bool accepted = m_session->run(
        *m_device_verification_task,
        [destination](interfaces::Wallet& wallet) -> VerifyResult {
            VerifyResult out;
            try {
                // Core's displayAddress() holds cs_wallet across external signer
                // I/O with no timeout, so wallet calls, block processing, and
                // shutdown wait until the device responds. Unlocking device I/O
                // requires an upstream Core interface change (see
                // architecture.md, "External signer I/O & cancellation").
                const util::Result<void> result = wallet.displayAddress(destination);
                if (result) {
                    out.ok = true;
                } else {
                    const bilingual_str err = util::ErrorString(result);
                    out.error = QString::fromStdString(err.translated.empty() ? err.original : err.translated);
                }
            } catch (const std::exception& e) {
                out.error = QString::fromUtf8(e.what());
            }
            if (!out.ok && out.error.trimmed().isEmpty()) {
                //: Fallback error shown when displaying an address on an external signing device fails.
                out.error = tr("Could not verify the address on the signing device.");
            }
            return out;
        },
        [this, trimmed, req_epoch](VerifyResult out) {
            if (m_stopping) return;
            if (!isAvailable() || req_epoch != m_device_verification_epoch) {
                setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationIdle, {}, {});
                return;
            }
            if (out.ok) {
                setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationVerified, trimmed, {});
            } else {
                setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationFailed, trimmed, out.error);
            }
        },
        [this, trimmed, req_epoch](std::exception_ptr) {
            if (m_stopping) return;
            if (!isAvailable() || req_epoch != m_device_verification_epoch) {
                setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationIdle, {}, {});
                return;
            }
            //: Fallback error shown when displaying an address on an external signing device fails.
            setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationFailed, trimmed,
                                       tr("Could not verify the address on the signing device."));
        });

    if (!accepted) {
        setDeviceVerificationState(/*in_flight=*/false, DeviceVerificationStatus::DeviceVerificationIdle, {}, {});
    }
    return accepted;
}

bool ReceiveAddressModel::isAvailable() const
{
    return m_available && m_session && !m_session->isUnloaded() && !m_session->isClosing();
}

bool ReceiveAddressModel::isPickedAddressDraft() const
{
    const QString current = address();
    return m_draft_request
        && m_draft_request->id().isEmpty()
        && !current.isEmpty()
        && m_draft_request->address() == current;
}

bool ReceiveAddressModel::hasSavedDraft() const
{
    return m_draft_request && !m_draft_request->id().isEmpty();
}

QString ReceiveAddressModel::desiredTemplateAddressType() const
{
    if (m_draft_request && m_draft_request->id().isEmpty() && address().isEmpty()) {
        const QString template_type = m_draft_request->addressType().toLower();
        if (isSupportedAddressType(template_type)) {
            return template_type;
        }
    }
    return {};
}

bool ReceiveAddressModel::needsAutomaticReservation() const
{
    if (m_stopping || !m_active || !isAvailable() || m_paused || !m_receiving_address) {
        return false;
    }
    if (m_awaiting_user_action) return false;
    if (hasSavedDraft()) return false;
    if (isPickedAddressDraft()) return false;
    return !hasUsableAddress() || m_needs_recheck;
}

void ReceiveAddressModel::evaluate()
{
    if (m_suppress_evaluation || !needsAutomaticReservation()) return;
    if (m_task_running || m_waiting) return;
    submitRequest(PendingRequest{
        std::nullopt,
        /*next=*/false,
        desiredTemplateAddressType(),
        /*is_explicit=*/false,
        /*persist_preferred_type=*/false,
    });
}

void ReceiveAddressModel::clearPendingRequests()
{
    if (m_waiting) {
        ClearPassphrase(m_waiting->passphrase);
        m_waiting.reset();
    }
    if (m_queued) {
        ClearPassphrase(m_queued->passphrase);
        m_queued.reset();
    }
}

void ReceiveAddressModel::invalidateReservation(Status status)
{
    ++m_generation;
    m_prefs_callback_armed = false;
    clearPendingRequests();
    m_retry.reset();
    setState(status, {}, {});
}

void ReceiveAddressModel::setState(Status status, const QString& error, const QString& unlock_error)
{
    const bool needs_unlock = status == Status::NeedsUnlock || status == Status::Unlocking;
    const bool changed = m_status != status || m_error != error || m_unlock_error != unlock_error;
    m_status = status;
    m_error = error;
    m_unlock_error = unlock_error;
    if (m_receiving_address) {
        m_receiving_address->setNeedsUnlock(needs_unlock);
        m_receiving_address->setUnlockError(unlock_error);
    }
    if (changed) {
        Q_EMIT stateChanged();
    }
}

bool ReceiveAddressModel::isCoveredByActiveRequest(const PendingRequest& incoming) const
{
    if (!m_task_running || !m_active_run || m_queued) return false;
    if (m_active_run->generation != m_generation) return false;
    if (incoming.passphrase.has_value()) return false;
    if (incoming.next) return false;
    if (incoming.persist_preferred_type && !m_active_run->persist_preferred_type) {
        return false;
    }
    if (!incoming.address_type.isEmpty() && incoming.address_type != m_active_run->explicit_address_type) {
        return false;
    }
    return true;
}

bool ReceiveAddressModel::failRequest(bool from_passphrase, bool suppress_unlock_prompt,
                                      bool next, const QString& address_type,
                                      bool persist_preferred_type,
                                      const QString& error_override)
{
    m_retry = RetryIntent{next, address_type, persist_preferred_type};
    if (from_passphrase) {
        const QString err = error_override.isEmpty()
            //: Error shown when an address cannot be generated after unlocking the wallet.
            ? tr("The receiving address could not be created.")
            : error_override;
        if (suppress_unlock_prompt) {
            m_awaiting_user_action = false;
            setState(hasUsableAddress() ? Status::Ready : Status::Idle, {}, {});
        } else {
            m_awaiting_user_action = true;
            setState(Status::NeedsUnlock, {}, err);
        }
        Q_EMIT finished(false, true, err);
    } else {
        const QString err = error_override.isEmpty()
            //: Error shown in Receive when preparing an address for a payment request fails.
            ? tr("A receiving address could not be generated. Please try again.")
            : error_override;
        m_awaiting_user_action = true;
        setState(Status::Error, err, {});
        Q_EMIT finished(false, false, err);
    }
    return false;
}

bool ReceiveAddressModel::submitRequest(PendingRequest request)
{
    const bool from_passphrase = request.passphrase.has_value();
    if (m_stopping || !isAvailable() || !m_receiving_address || m_paused) {
        ClearPassphrase(request.passphrase);
        return false;
    }
    if (m_supported_types.empty() || (!request.address_type.isEmpty() && !isSupportedAddressType(request.address_type))) {
        const bool next = request.next;
        const QString type = request.address_type;
        const bool persist_type = request.persist_preferred_type;
        ClearPassphrase(request.passphrase);
        return failRequest(from_passphrase, /*suppress_unlock_prompt=*/false, next, type, persist_type);
    }

    if (m_task_running) {
        if (isCoveredByActiveRequest(request)) {
            ClearPassphrase(request.passphrase);
            return true;
        }
        if (m_queued) {
            MergeInto(*m_queued, std::move(request));
        } else {
            m_queued = std::move(request);
        }
        setState(m_queued->passphrase.has_value() ? Status::Unlocking : Status::Pending, {}, {});
        return true;
    }

    if (m_waiting) {
        MergeInto(*m_waiting, std::move(request));
        PendingRequest merged = std::move(*m_waiting);
        m_waiting.reset();
        return dispatchRequest(std::move(merged));
    }

    return dispatchRequest(std::move(request));
}

void ReceiveAddressModel::armPreferencesCallback()
{
    if (m_prefs_callback_armed) return;
    m_prefs_callback_armed = true;
    const quint64 wait_gen = m_generation;
    const QPointer<ReceiveAddressModel> guard{this};
    m_preferences.whenReady([guard, wait_gen] {
        if (!guard || wait_gen != guard->m_generation) return;
        guard->m_prefs_callback_armed = false;
        guard->resumeWaiting();
    });
}

void ReceiveAddressModel::resumeWaiting()
{
    if (m_stopping || !isAvailable() || m_paused) {
        return;
    }
    if (m_waiting) {
        PendingRequest pending = std::move(*m_waiting);
        m_waiting.reset();
        if (!pending.is_explicit && !needsAutomaticReservation()) {
            ClearPassphrase(pending.passphrase);
            if (!m_task_running) {
                setState(hasUsableAddress() ? Status::Ready : Status::Idle, {}, {});
            }
            return;
        }
        dispatchRequest(std::move(pending));
        return;
    }
    evaluate();
}

void ReceiveAddressModel::wait(PendingRequest request)
{
    m_waiting = std::move(request);
    m_retry = RetryIntent{m_waiting->next, m_waiting->address_type, m_waiting->persist_preferred_type};
    setState(m_waiting->passphrase.has_value() ? Status::Unlocking : Status::Pending, {}, {});
}

bool ReceiveAddressModel::dispatchRequest(PendingRequest request)
{
    const bool from_passphrase = request.passphrase.has_value();
    if (m_stopping || !isAvailable() || !m_reservation_task || !m_receiving_address || m_paused) {
        ClearPassphrase(request.passphrase);
        return false;
    }

    if (m_supported_types.empty() || (!request.address_type.isEmpty() && !isSupportedAddressType(request.address_type))) {
        const bool next = request.next;
        const QString type = request.address_type;
        const bool persist_type = request.persist_preferred_type;
        ClearPassphrase(request.passphrase);
        return failRequest(from_passphrase, /*suppress_unlock_prompt=*/false, next, type, persist_type);
    }

    const QString current_address = address();
    const CTxDestination current_dest = m_receiving_address->destination();
    const bool current_paid = paymentReceived();
    const bool draft_uses_receiving = isPickedAddressDraft();

    const bool needs_preferences = !m_preferences.isReady()
        && (request.address_type.isEmpty() || (current_address.isEmpty() && !request.next));
    if (needs_preferences) {
        wait(std::move(request));
        armPreferencesCallback();
        return true;
    }

    // An address that was paid is never shown again (#1042).
    const QString kept_address = request.next ? QString{} : current_address.isEmpty() ? m_preferences.reservedReceiveAddress() : current_address;
    // A saved one is only shown again when no announced payment is left to read.
    const bool payments_known = current_address.isEmpty() ? m_history->settled() : m_history->loaded();
    if (!kept_address.isEmpty() && !current_paid && !payments_known) {
        if (!m_history->failed()) {
            wait(std::move(request));
            return true;
        }
        const RetryIntent retry{request.next, request.address_type, request.persist_preferred_type};
        ClearPassphrase(request.passphrase);
        return failRequest(from_passphrase, /*suppress_unlock_prompt=*/false, retry.next, retry.address_type, retry.persist_preferred_type);
    }

    const QString type = request.address_type.isEmpty() ? defaultAddressType() : request.address_type;
    const auto parsed = isSupportedAddressType(type) ? ParseOutputType(type.toStdString()) : std::nullopt;
    if (!parsed) {
        const bool next = request.next;
        const QString explicit_type = request.address_type;
        const bool persist_type = request.persist_preferred_type;
        ClearPassphrase(request.passphrase);
        return failRequest(from_passphrase, /*suppress_unlock_prompt=*/false, next, explicit_type, persist_type);
    }

    const QString persisted_address = m_preferences.reservedReceiveAddress();
    const bool current_was_paid = current_paid || m_history->paid(current_address);
    const bool persisted_was_paid = m_history->paid(persisted_address);
    const bool explicit_type = !request.address_type.isEmpty();
    const bool next = request.next;
    auto secure_pass = request.passphrase
        ? std::make_shared<SecureString>(std::move(*request.passphrase))
        : std::shared_ptr<SecureString>{};
    request.passphrase.reset();

    const ActiveRun run{
        m_generation,
        next,
        request.address_type,
        from_passphrase,
        request.is_explicit,
        request.persist_preferred_type,
        m_active,
        draft_uses_receiving,
        current_address,
    };

    m_task_running = true;
    m_active_run = run;
    m_retry = RetryIntent{next, request.address_type, request.persist_preferred_type};
    setState(from_passphrase ? Status::Unlocking : Status::Pending, {}, {});

    const QPointer<ReceiveAddressModel> guard{this};
    const bool started = m_session->run(
        *m_reservation_task,
        [secure_pass, next, type, explicit_type, output_type = *parsed,
         current_address, current_dest, current_was_paid, draft_uses_receiving,
         persisted_address, persisted_was_paid](interfaces::Wallet& wallet) mutable -> EnsureResult {
            EnsureResult out;
            out.type = type;
            bool relock{false};
            if (secure_pass) {
                const auto unlock_res = TryUnlockWithPassphrase(wallet, *secure_pass);
                QmlUtil::ClearSecureString(*secure_pass);
                if (unlock_res == WalletUnlockResult::IncorrectPassphrase) {
                    out.needs_unlock = true;
                    out.unlock_error = ReceiveAddressModel::tr("The wallet password you entered was incorrect.");
                } else {
                    relock = unlock_res == WalletUnlockResult::UnlockedNowRelockRequired;
                    out.security_changed = relock;
                }
            }
            if (!out.needs_unlock) {
                WalletRelockGuard relock_guard{wallet, [&] { out.security_changed = true; }, relock};

                QString active_address = current_address;
                CTxDestination active_dest = current_dest;
                if (active_address.isEmpty() && !next && !persisted_address.isEmpty()) {
                    const auto destination = DecodeDestination(persisted_address.toStdString());
                    wallet::AddressPurpose purpose{};
                    if (IsValidDestination(destination) && wallet.getAddress(destination, nullptr, &purpose)
                        && purpose == wallet::AddressPurpose::RECEIVE) {
                        active_dest = destination;
                        active_address = persisted_address;
                        out.restored = true;
                    }
                }
                const bool paid = out.restored ? persisted_was_paid : current_was_paid;
                if (!active_address.isEmpty()) {
                    const bool same_type = !explicit_type || QmlUtil::OutputTypeIdFromDestination(active_dest) == type;
                    if ((!next && !paid && same_type) || (!next && !explicit_type && draft_uses_receiving)) {
                        out.ok = true;
                        out.paid = paid;
                        out.destination = active_dest;
                    }
                }
                if (!out.ok) {
                    out.paid = paid;
                    const auto destination = wallet.getNewDestination(output_type, "");
                    if (!destination || !IsValidDestination(*destination)) {
                        out.needs_unlock = wallet.isCrypted() && wallet.isLocked();
                    } else {
                        out.ok = true;
                        out.generated = true;
                        out.destination = *destination;
                    }
                }
                relock_guard.relock();
            }
            return out;
        },
        [guard, run](EnsureResult out) mutable {
            if (!guard) return;
            guard->applyEnsureResult(run, std::move(out));
        },
        [guard, run](std::exception_ptr) {
            if (!guard) return;
            guard->handleEnsureFailure(run);
        });

    if (!started) {
        if (secure_pass) QmlUtil::ClearSecureString(*secure_pass);
        m_task_running = false;
        m_active_run.reset();
        if (!m_stopping && isAvailable() && !m_paused) {
            return failRequest(from_passphrase, run.was_active && !m_active, run.next,
                               run.explicit_address_type, run.persist_preferred_type);
        }
        setState(Status::Idle, {}, {});
    }
    return started;
}

void ReceiveAddressModel::applyEnsureResult(ActiveRun run, EnsureResult out)
{
    m_task_running = false;
    m_active_run.reset();

    if (out.security_changed && !m_stopping && m_on_security_changed) {
        m_on_security_changed();
    }
    if (m_stopping || !isAvailable() || !m_receiving_address || m_paused) {
        return;
    }

    const bool stale = (run.generation != m_generation);
    if (!stale && out.ok && out.restored && !out.generated
        && (!m_history->settled() || m_history->paid(QString::fromStdString(EncodeDestination(*out.destination))))) {
        // The saved address may have been paid while it was being restored. It
        // isn't shown, and what asked for it starts over.
        PendingRequest again{std::nullopt, run.next, run.explicit_address_type, run.is_explicit, run.persist_preferred_type};
        if (m_queued) MergeInto(again, std::move(*m_queued));
        m_queued.reset();
        m_waiting = std::move(again);
        resumeWaiting();
        return;
    }
    if (!stale) {
        const bool protect_picked = !run.is_explicit && isPickedAddressDraft();
        if (out.ok && out.generated && !protect_picked) {
            m_suppress_evaluation = true;
            if (run.draft_used_receiving && m_draft_request
                && m_draft_request->id().isEmpty()
                && m_draft_request->address() == run.original_address) {
                m_draft_request->setDestination(CNoDestination{});
            }
            m_receiving_address->clear();
            m_receiving_address->setDestination(*out.destination);
            m_suppress_evaluation = false;
            m_preferences.setReservedReceiveAddress(m_receiving_address->address());
            if (run.persist_preferred_type) setDefaultAddressType(out.type);
        } else if (out.ok) {
            m_suppress_evaluation = true;
            if (out.restored && out.destination && !protect_picked) {
                m_receiving_address->setDestination(*out.destination);
            }
            if (out.paid && !run.original_address.isEmpty()
                && m_receiving_address->address() == run.original_address) {
                m_receiving_address->setPaymentReceived(true);
            }
            m_suppress_evaluation = false;
            if (run.persist_preferred_type) setDefaultAddressType(out.type);
        } else if (out.paid && !run.original_address.isEmpty()
                   && m_receiving_address->address() == run.original_address) {
            m_suppress_evaluation = true;
            m_receiving_address->setPaymentReceived(true);
            m_suppress_evaluation = false;
        }
    }

    if (m_queued) {
        PendingRequest follow_up = std::move(*m_queued);
        m_queued.reset();
        dispatchRequest(std::move(follow_up));
        return;
    }

    if (stale) {
        evaluate();
        return;
    }

    if (out.ok) {
        m_needs_recheck = false;
        if (needsAutomaticReservation()) {
            // Current state still requires a fresh address (for example, a
            // payment arrived for the reused address while the read was in flight).
            evaluate();
            return;
        }
        m_retry.reset();
        m_awaiting_user_action = false;
        setState(Status::Ready, {}, {});
        Q_EMIT finished(true, false, QString{});
        return;
    }

    const bool suppress_unlock_prompt = run.was_active && !m_active;
    if (out.needs_unlock || run.from_passphrase) {
        const QString unlock_err = run.from_passphrase
            ? (out.unlock_error.isEmpty()
                   //: Error shown when an address cannot be generated after unlocking the wallet.
                   ? tr("The receiving address could not be created.")
                   : out.unlock_error)
            : QString{};
        if (suppress_unlock_prompt) {
            m_awaiting_user_action = false;
            setState(hasUsableAddress() ? Status::Ready : Status::Idle, {}, {});
            Q_EMIT finished(false, true, unlock_err);
        } else {
            m_awaiting_user_action = true;
            setState(Status::NeedsUnlock, {}, unlock_err);
            Q_EMIT finished(false, true, unlock_err);
        }
        return;
    }

    failRequest(/*from_passphrase=*/false, /*suppress_unlock_prompt=*/false,
                run.next, run.explicit_address_type, run.persist_preferred_type, out.unlock_error);
}

void ReceiveAddressModel::handleEnsureFailure(ActiveRun run)
{
    m_task_running = false;
    m_active_run.reset();

    if (m_stopping || !isAvailable() || m_paused) {
        return;
    }

    const bool stale = (run.generation != m_generation);
    if (m_queued) {
        PendingRequest follow_up = std::move(*m_queued);
        m_queued.reset();
        dispatchRequest(std::move(follow_up));
        return;
    }

    if (stale) {
        evaluate();
        return;
    }

    failRequest(run.from_passphrase, run.was_active && !m_active,
                run.next, run.explicit_address_type, run.persist_preferred_type);
}
