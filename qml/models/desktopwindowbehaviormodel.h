// Copyright (c) 2021-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_DESKTOPWINDOWBEHAVIORMODEL_H
#define BITCOIN_QML_MODELS_DESKTOPWINDOWBEHAVIORMODEL_H

#include <qml/asynctask.h>
#include <qml/models/preferencesstore.h>

#include <QObject>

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
    Q_PROPERTY(double windowX READ windowX NOTIFY windowGeometryChanged)
    Q_PROPERTY(double windowY READ windowY NOTIFY windowGeometryChanged)
    Q_PROPERTY(double windowWidth READ windowWidth NOTIFY windowGeometryChanged)
    Q_PROPERTY(double windowHeight READ windowHeight NOTIFY windowGeometryChanged)

public:
    explicit DesktopWindowBehaviorModel(PreferencesStore& preferences, QObject* parent = nullptr);
    DesktopWindowBehaviorModel(bool desktop_platform, PreferencesStore& preferences, QObject* parent = nullptr);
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

    double windowX() const { return m_window_x; }
    double windowY() const { return m_window_y; }
    double windowWidth() const { return m_window_width; }
    double windowHeight() const { return m_window_height; }
    Q_INVOKABLE void saveWindowGeometry(double x, double y, double width, double height);

    Q_INVOKABLE bool shouldHideToTrayOnMinimize() const;
    Q_INVOKABLE bool shouldMinimizeWindowOnClose() const;

Q_SIGNALS:
    void loadedChanged();
    void showTrayIconChanged(bool show);
    void desktopNotificationsChanged();
    void minimizeToTrayChanged(bool minimize);
    void minimizeOnCloseChanged(bool minimize);
    void windowGeometryChanged();

private:
    static constexpr const char* KEY_DESKTOP_NOTIFICATIONS{"fDesktopNotifications"};
    static constexpr const char* KEY_HIDE_TRAY_ICON{"fHideTrayIcon"};
    static constexpr const char* KEY_MINIMIZE_TO_TRAY{"fMinimizeToTray"};
    static constexpr const char* KEY_MINIMIZE_ON_CLOSE{"fMinimizeOnClose"};
    static constexpr const char* KEY_WINDOW_X{"windowX"};
    static constexpr const char* KEY_WINDOW_Y{"windowY"};
    static constexpr const char* KEY_WINDOW_WIDTH{"windowWidth"};
    static constexpr const char* KEY_WINDOW_HEIGHT{"windowHeight"};

    struct LoadedState {
        bool show_tray_icon{true};
        bool desktop_notifications{false};
        bool minimize_to_tray{false};
        bool minimize_on_close{false};
    };

    void loadFromSettings();
    void applyLoadedState(const LoadedState& state);
    void persistValue(const char* key, bool value);

    PreferencesStore& m_preferences;
    std::shared_ptr<std::atomic<DesktopWindowBehaviorModel*>> m_alive;
    execution::AsyncTask m_geometry_task;
    bool m_desktop_platform{false};
    bool m_loaded{false};
    bool m_stopping{false};
    bool m_show_tray_icon{true};
    bool m_desktop_notifications{false};
    bool m_user_modified_notifications{false};
    bool m_minimize_to_tray{false};
    bool m_minimize_on_close{false};
    bool m_user_modified_show_tray{false};
    bool m_user_modified_minimize_to_tray{false};
    bool m_user_modified_minimize_on_close{false};
    double m_window_x{0.0};
    double m_window_y{0.0};
    double m_window_width{0.0};
    double m_window_height{0.0};
};

#endif // BITCOIN_QML_MODELS_DESKTOPWINDOWBEHAVIORMODEL_H
