// Copyright (c) 2021-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_DESKTOPWINDOWBEHAVIORMODEL_H
#define BITCOIN_QML_MODELS_DESKTOPWINDOWBEHAVIORMODEL_H

#include <qml/models/preferencesstore.h>

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class DesktopWindowBehaviorModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool desktopPlatform READ desktopPlatform CONSTANT)
    Q_PROPERTY(bool loaded READ loaded NOTIFY loadedChanged)
    Q_PROPERTY(bool showTrayIcon READ showTrayIcon WRITE setShowTrayIcon NOTIFY showTrayIconChanged)
    Q_PROPERTY(bool desktopNotifications READ desktopNotifications WRITE setDesktopNotifications NOTIFY desktopNotificationsChanged)
    Q_PROPERTY(bool minimizeToTray READ minimizeToTray WRITE setMinimizeToTray NOTIFY minimizeToTrayChanged)
    Q_PROPERTY(bool minimizeOnClose READ minimizeOnClose WRITE setMinimizeOnClose NOTIFY minimizeOnCloseChanged)
    Q_PROPERTY(bool startOnLoginSupported READ startOnLoginSupported CONSTANT)
    Q_PROPERTY(bool startOnLogin READ startOnLogin WRITE setStartOnLogin NOTIFY startOnLoginChanged)
    Q_PROPERTY(QString startOnLoginError READ startOnLoginError NOTIFY startOnLoginErrorChanged)

public:
    explicit DesktopWindowBehaviorModel(PreferencesStore& preferences, QString chain_name = QStringLiteral("main"), QObject* parent = nullptr);
    DesktopWindowBehaviorModel(bool desktop_platform, PreferencesStore& preferences, QString chain_name = QStringLiteral("main"), QObject* parent = nullptr);
    ~DesktopWindowBehaviorModel() override;

    bool desktopPlatform() const;
    bool loaded() const { return m_loaded; }
    void beginShutdown();

    bool showTrayIcon() const;
    void setShowTrayIcon(bool show);

    bool desktopNotifications() const { return m_desktop_notifications; }
    void setDesktopNotifications(bool enabled);

    bool minimizeToTray() const;
    void setMinimizeToTray(bool minimize);

    bool minimizeOnClose() const;
    void setMinimizeOnClose(bool minimize);

    bool startOnLoginSupported() const;
    bool startOnLogin() const { return m_start_on_login; }
    void setStartOnLogin(bool enabled);
    QString startOnLoginError() const { return m_start_on_login_error; }

    Q_INVOKABLE bool shouldHideToTrayOnMinimize() const;
    Q_INVOKABLE bool shouldMinimizeWindowOnClose() const;

Q_SIGNALS:
    void loadedChanged();
    void showTrayIconChanged(bool show);
    void desktopNotificationsChanged();
    void minimizeToTrayChanged(bool minimize);
    void minimizeOnCloseChanged(bool minimize);
    void startOnLoginChanged(bool enabled);
    void startOnLoginErrorChanged();

private:
    static constexpr const char* KEY_DESKTOP_NOTIFICATIONS{"fDesktopNotifications"};
    static constexpr const char* KEY_HIDE_TRAY_ICON{"fHideTrayIcon"};
    static constexpr const char* KEY_MINIMIZE_TO_TRAY{"fMinimizeToTray"};
    static constexpr const char* KEY_MINIMIZE_ON_CLOSE{"fMinimizeOnClose"};

    struct LoadedState {
        bool show_tray_icon{true};
        bool desktop_notifications{false};
        bool minimize_to_tray{false};
        bool minimize_on_close{false};
        bool start_on_login{false};
    };

    void loadFromSettings();
    void applyLoadedState(const LoadedState& state);
    void persistValue(const char* key, bool value);

    PreferencesStore& m_preferences;
    QString m_chain_name;
    std::shared_ptr<std::atomic<DesktopWindowBehaviorModel*>> m_alive;
    bool m_desktop_platform{false};
    bool m_loaded{false};
    bool m_stopping{false};
    bool m_show_tray_icon{true};
    bool m_desktop_notifications{false};
    bool m_user_modified_notifications{false};
    bool m_minimize_to_tray{false};
    bool m_minimize_on_close{false};
    bool m_start_on_login{false};
    QString m_start_on_login_error;
    bool m_user_modified_show_tray{false};
    bool m_user_modified_minimize_to_tray{false};
    bool m_user_modified_minimize_on_close{false};
    bool m_user_modified_start_on_login{false};
    quint64 m_start_on_login_request_id{0};
};

#endif // BITCOIN_QML_MODELS_DESKTOPWINDOWBEHAVIORMODEL_H
