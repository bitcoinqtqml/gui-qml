// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_CONTROLLERS_POSTONBOARDINGWALLETROUTECONTROLLER_H
#define BITCOIN_QML_CONTROLLERS_POSTONBOARDINGWALLETROUTECONTROLLER_H

#include <QObject>

/** Window-scoped presentation policy for one-shot post-onboarding wallet routing. */
class PostOnboardingWalletRouteController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY inputsChanged)
    Q_PROPERTY(bool shellReady READ shellReady WRITE setShellReady NOTIFY inputsChanged)
    Q_PROPERTY(bool shutdownInProgress READ shutdownInProgress WRITE setShutdownInProgress NOTIFY inputsChanged)
    Q_PROPERTY(bool walletManagerInitialized READ walletManagerInitialized WRITE setWalletManagerInitialized NOTIFY inputsChanged)
    Q_PROPERTY(bool walletDirLoaded READ walletDirLoaded WRITE setWalletDirLoaded NOTIFY inputsChanged)
    Q_PROPERTY(bool noWalletsFound READ noWalletsFound WRITE setNoWalletsFound NOTIFY inputsChanged)
    Q_PROPERTY(bool walletCreationModalVisible READ walletCreationModalVisible WRITE setWalletCreationModalVisible NOTIFY inputsChanged)

    Q_PROPERTY(Outcome outcome READ outcome NOTIFY outcomeChanged)
    Q_PROPERTY(bool pending READ pending NOTIFY pendingChanged)
    Q_PROPERTY(bool resolved READ resolved NOTIFY outcomeChanged)
    Q_PROPERTY(bool pendingWalletCreation READ pendingWalletCreation NOTIFY pendingWalletCreationChanged)

public:
    enum Outcome {
        Pending,
        KeepWalletShell,
        OpenWalletCreation,
    };
    Q_ENUM(Outcome)

    explicit PostOnboardingWalletRouteController(QObject* parent = nullptr);

    bool enabled() const { return m_enabled; }
    void setEnabled(bool enabled);

    bool shellReady() const { return m_shell_ready; }
    void setShellReady(bool ready);

    bool shutdownInProgress() const { return m_shutdown_in_progress; }
    void setShutdownInProgress(bool shutting_down);

    bool walletManagerInitialized() const { return m_wallet_manager_initialized; }
    void setWalletManagerInitialized(bool initialized);

    bool walletDirLoaded() const { return m_wallet_dir_loaded; }
    void setWalletDirLoaded(bool loaded);

    bool noWalletsFound() const { return m_no_wallets_found; }
    void setNoWalletsFound(bool no_wallets);

    bool walletCreationModalVisible() const { return m_wallet_creation_modal_visible; }
    void setWalletCreationModalVisible(bool visible);

    Outcome outcome() const { return m_outcome; }
    bool pending() const { return m_enabled && m_outcome == Outcome::Pending; }
    bool resolved() const { return m_outcome != Outcome::Pending; }
    bool pendingWalletCreation() const { return m_pending_wallet_creation; }

Q_SIGNALS:
    void inputsChanged();
    void outcomeChanged();
    void pendingChanged();
    void pendingWalletCreationChanged();
    void openWalletCreation();

private:
    void schedule();
    void evaluate();

    bool m_enabled{false};
    bool m_shell_ready{false};
    bool m_shutdown_in_progress{false};
    bool m_wallet_manager_initialized{false};
    bool m_wallet_dir_loaded{false};
    bool m_no_wallets_found{false};
    bool m_wallet_creation_modal_visible{false};
    bool m_scheduled{false};
    bool m_pending_wallet_creation{false};
    Outcome m_outcome{Outcome::Pending};
};

#endif // BITCOIN_QML_CONTROLLERS_POSTONBOARDINGWALLETROUTECONTROLLER_H
