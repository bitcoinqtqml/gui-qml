// Copyright (c) 2021-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/desktopwindowbehaviormodel.h>

#include <qml/guithread.h>

#include <util/log.h>

namespace {
bool DefaultDesktopPlatform()
{
#ifdef Q_OS_ANDROID
    return false;
#else
    return true;
#endif
}
} // namespace

DesktopWindowBehaviorModel::DesktopWindowBehaviorModel(PreferencesStore& preferences, QObject* parent)
    : DesktopWindowBehaviorModel(DefaultDesktopPlatform(), preferences, parent)
{
}

DesktopWindowBehaviorModel::DesktopWindowBehaviorModel(bool desktop_platform, PreferencesStore& preferences, QObject* parent)
    : QObject(parent),
      m_preferences(preferences),
      m_alive(std::make_shared<std::atomic<DesktopWindowBehaviorModel*>>(this)),
      m_desktop_platform(desktop_platform)
{
    if (!m_desktop_platform) {
        m_show_tray_icon = false;
        m_minimize_to_tray = false;
        m_minimize_on_close = false;
        m_loaded = true;
        return;
    }
    loadFromSettings();
}

DesktopWindowBehaviorModel::~DesktopWindowBehaviorModel()
{
    beginShutdown();
}

void DesktopWindowBehaviorModel::beginShutdown()
{
    if (m_stopping) return;
    m_stopping = true;
    m_alive->store(nullptr, std::memory_order_release);
}

void DesktopWindowBehaviorModel::loadFromSettings()
{
    const bool posted = m_preferences.post([alive = m_alive](QSettings& settings) {
        LoadedState loaded;
        loaded.desktop_notifications = settings.value(KEY_DESKTOP_NOTIFICATIONS, false).toBool();
        loaded.show_tray_icon = !settings.value(KEY_HIDE_TRAY_ICON, false).toBool();
        const bool raw_minimize_to_tray = settings.value(KEY_MINIMIZE_TO_TRAY, false).toBool();
        loaded.minimize_to_tray = raw_minimize_to_tray && loaded.show_tray_icon;
        if (raw_minimize_to_tray && !loaded.show_tray_icon) {
            settings.setValue(KEY_MINIMIZE_TO_TRAY, false);
            settings.sync();
            if (settings.status() != QSettings::NoError) {
                LogWarning("Failed to save desktop window behavior setting '%s'", KEY_MINIMIZE_TO_TRAY);
            }
        }
        loaded.minimize_on_close = settings.value(KEY_MINIMIZE_ON_CLOSE, false).toBool();
        guithread::PostToGui([alive, loaded] {
            if (auto* self = alive->load(std::memory_order_acquire)) {
                self->applyLoadedState(loaded);
            }
        });
    });
    if (!posted) {
        m_loaded = true;
    }
}

void DesktopWindowBehaviorModel::applyLoadedState(const LoadedState& state)
{
    if (!m_desktop_platform || m_stopping) return;
    if (!m_user_modified_show_tray && m_show_tray_icon != state.show_tray_icon) {
        m_show_tray_icon = state.show_tray_icon;
        Q_EMIT showTrayIconChanged(m_show_tray_icon);
    }
    if (!m_user_modified_notifications && m_desktop_notifications != state.desktop_notifications) {
        m_desktop_notifications = state.desktop_notifications;
        Q_EMIT desktopNotificationsChanged();
    }
    const bool effective_minimize = state.minimize_to_tray && m_show_tray_icon;
    if (!m_user_modified_minimize_to_tray && m_minimize_to_tray != effective_minimize) {
        m_minimize_to_tray = effective_minimize;
        Q_EMIT minimizeToTrayChanged(m_minimize_to_tray);
    }
    if (!m_user_modified_minimize_on_close && m_minimize_on_close != state.minimize_on_close) {
        m_minimize_on_close = state.minimize_on_close;
        Q_EMIT minimizeOnCloseChanged(m_minimize_on_close);
    }
    if (!m_loaded) {
        m_loaded = true;
        Q_EMIT loadedChanged();
    }
}

void DesktopWindowBehaviorModel::persistValue(const char* key, bool value)
{
    if (m_stopping) return;
    m_preferences.post([key, value](QSettings& settings) {
        settings.setValue(key, value);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            LogWarning("Failed to save desktop window behavior setting '%s'", key);
        }
    });
}

bool DesktopWindowBehaviorModel::desktopPlatform() const { return m_desktop_platform; }
bool DesktopWindowBehaviorModel::showTrayIcon() const { return m_show_tray_icon; }

void DesktopWindowBehaviorModel::setShowTrayIcon(bool show)
{
    if (m_stopping) return;
    m_user_modified_show_tray = true;
    if (m_show_tray_icon == show) return;

    m_show_tray_icon = show;
    persistValue(KEY_HIDE_TRAY_ICON, !show);

    if (!show && m_minimize_to_tray) {
        setMinimizeToTray(false);
    }

    Q_EMIT showTrayIconChanged(m_show_tray_icon);
}

void DesktopWindowBehaviorModel::setDesktopNotifications(bool enabled)
{
    if (!m_desktop_platform || m_stopping) return;
    m_user_modified_notifications = true;
    if (m_desktop_notifications == enabled) return;
    m_desktop_notifications = enabled;
    persistValue(KEY_DESKTOP_NOTIFICATIONS, enabled);
    Q_EMIT desktopNotificationsChanged();
}

bool DesktopWindowBehaviorModel::minimizeToTray() const { return m_minimize_to_tray; }

void DesktopWindowBehaviorModel::setMinimizeToTray(bool minimize)
{
    if (m_stopping) return;
    if (!m_show_tray_icon && minimize) return;
    m_user_modified_minimize_to_tray = true;
    if (m_minimize_to_tray == minimize) return;

    m_minimize_to_tray = minimize;
    persistValue(KEY_MINIMIZE_TO_TRAY, minimize);
    Q_EMIT minimizeToTrayChanged(m_minimize_to_tray);
}

bool DesktopWindowBehaviorModel::minimizeOnClose() const { return m_minimize_on_close; }

void DesktopWindowBehaviorModel::setMinimizeOnClose(bool minimize)
{
    if (m_stopping) return;
    m_user_modified_minimize_on_close = true;
    if (m_minimize_on_close == minimize) return;

    m_minimize_on_close = minimize;
    persistValue(KEY_MINIMIZE_ON_CLOSE, minimize);
    Q_EMIT minimizeOnCloseChanged(m_minimize_on_close);
}

bool DesktopWindowBehaviorModel::shouldHideToTrayOnMinimize() const
{
    return m_desktop_platform && m_show_tray_icon && m_minimize_to_tray;
}

bool DesktopWindowBehaviorModel::shouldMinimizeWindowOnClose() const
{
    return m_desktop_platform && m_minimize_on_close;
}
