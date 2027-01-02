// Copyright (c) 2021-2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/desktopwindowbehaviormodel.h>

#include <qml/guithread.h>

#include <util/log.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QTextStream>

#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
bool DefaultDesktopPlatform()
{
#ifdef Q_OS_ANDROID
    return false;
#else
    return true;
#endif
}

bool PlatformSupportsStartOnLogin()
{
#if defined(Q_OS_WIN) || (defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID))
    return true;
#else
    return false;
#endif
}

QString NormalizedChainName(const QString& chain_name)
{
    const QString trimmed = chain_name.trimmed().toLower();
    return trimmed.isEmpty() ? QStringLiteral("main") : trimmed;
}

#if defined(Q_OS_WIN)
constexpr const wchar_t* kWindowsRunSubKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

QString WindowsRunEntryName(const QString& chain_name)
{
    const QString chain = NormalizedChainName(chain_name);
    if (chain == QLatin1String("main")) return QStringLiteral("BitcoinCoreApp");
    return QStringLiteral("BitcoinCoreApp (%1)").arg(chain);
}

bool ReadSystemStartOnLogin(const QString& chain_name)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kWindowsRunSubKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    const std::wstring value_name = WindowsRunEntryName(chain_name).toStdWString();
    const LONG status = RegQueryValueExW(key, value_name.c_str(), nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

bool WriteSystemStartOnLogin(bool enabled, const QString& chain_name, const QString& exe_path, QString& error)
{
    HKEY key = nullptr;
    const LONG open_status = RegCreateKeyExW(
        HKEY_CURRENT_USER, kWindowsRunSubKey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (open_status != ERROR_SUCCESS) {
        error = DesktopWindowBehaviorModel::tr("Could not open the Windows login startup registry key.");
        return false;
    }
    const std::wstring value_name = WindowsRunEntryName(chain_name).toStdWString();
    if (!enabled) {
        const LONG del_status = RegDeleteValueW(key, value_name.c_str());
        RegCloseKey(key);
        if (del_status != ERROR_SUCCESS && del_status != ERROR_FILE_NOT_FOUND) {
            error = DesktopWindowBehaviorModel::tr("Could not remove the Windows login startup entry.");
            return false;
        }
        return true;
    }
    if (exe_path.isEmpty()) {
        RegCloseKey(key);
        error = DesktopWindowBehaviorModel::tr("Could not determine the application executable path.");
        return false;
    }
    const QString native_exe = QDir::toNativeSeparators(exe_path);
    const QString chain = NormalizedChainName(chain_name);
    const QString command = chain == QLatin1String("main")
        ? QStringLiteral("\"%1\"").arg(native_exe)
        : QStringLiteral("\"%1\" -chain=%2").arg(native_exe, chain);
    const std::wstring command_w = command.toStdWString();
    const DWORD byte_len = static_cast<DWORD>((command_w.size() + 1) * sizeof(wchar_t));
    const LONG set_status = RegSetValueExW(
        key, value_name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(command_w.c_str()), byte_len);
    RegCloseKey(key);
    if (set_status != ERROR_SUCCESS) {
        error = DesktopWindowBehaviorModel::tr("Could not write the Windows login startup entry.");
        return false;
    }
    return true;
}
#elif defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
QString LinuxAutostartDir()
{
    const QByteArray xdg = qgetenv("XDG_CONFIG_HOME");
    if (!xdg.isEmpty()) {
        return QDir(QString::fromLocal8Bit(xdg)).filePath(QStringLiteral("autostart"));
    }
    const QByteArray home = qgetenv("HOME");
    if (!home.isEmpty()) {
        return QDir(QString::fromLocal8Bit(home)).filePath(QStringLiteral(".config/autostart"));
    }
    return {};
}

QString LinuxAutostartFilePath(const QString& chain_name)
{
    const QString dir = LinuxAutostartDir();
    if (dir.isEmpty()) return {};
    const QString chain = NormalizedChainName(chain_name);
    const QString filename = chain == QLatin1String("main")
        ? QStringLiteral("bitcoin-core-app.desktop")
        : QStringLiteral("bitcoin-core-app-%1.desktop").arg(chain);
    return QDir(dir).filePath(filename);
}

QString EscapeDesktopExecArg(QString arg)
{
    arg.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    arg.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QStringLiteral("\"%1\"").arg(arg);
}

bool ReadSystemStartOnLogin(const QString& chain_name)
{
    const QString path = LinuxAutostartFilePath(chain_name);
    if (path.isEmpty()) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    QTextStream in(&file);
    while (!in.atEnd()) {
        const QString line = in.readLine().trimmed();
        if (line.startsWith(QLatin1String("Hidden"), Qt::CaseInsensitive)
            && line.contains(QLatin1String("true"), Qt::CaseInsensitive)) {
            return false;
        }
    }
    return true;
}

bool WriteSystemStartOnLogin(bool enabled, const QString& chain_name, const QString& exe_path, QString& error)
{
    const QString path = LinuxAutostartFilePath(chain_name);
    if (path.isEmpty()) {
        error = DesktopWindowBehaviorModel::tr("Could not locate the desktop autostart directory.");
        return false;
    }
    if (!enabled) {
        if (!QFile::exists(path)) return true;
        if (!QFile::remove(path)) {
            error = DesktopWindowBehaviorModel::tr("Could not remove the autostart desktop entry.");
            return false;
        }
        return true;
    }
    if (exe_path.isEmpty()) {
        error = DesktopWindowBehaviorModel::tr("Could not determine the application executable path.");
        return false;
    }
    const QString dir = LinuxAutostartDir();
    if (!QDir().mkpath(dir)) {
        error = DesktopWindowBehaviorModel::tr("Could not create the desktop autostart directory.");
        return false;
    }
    const QString chain = NormalizedChainName(chain_name);
    const QString display_name = chain == QLatin1String("main")
        ? QStringLiteral("Bitcoin Core App")
        : QStringLiteral("Bitcoin Core App (%1)").arg(chain);
    const QString exec_line = chain == QLatin1String("main")
        ? EscapeDesktopExecArg(exe_path)
        : QStringLiteral("%1 -chain=%2").arg(EscapeDesktopExecArg(exe_path), chain);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        error = DesktopWindowBehaviorModel::tr("Could not write the autostart desktop entry: %1").arg(file.errorString());
        return false;
    }
    const QString contents = QStringLiteral(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=%1\n"
        "Exec=%2\n"
        "Terminal=false\n"
        "Hidden=false\n").arg(display_name, exec_line);
    const QByteArray bytes = contents.toUtf8();
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        file.cancelWriting();
        error = DesktopWindowBehaviorModel::tr("Could not save the autostart desktop entry.");
        return false;
    }
    return true;
}
#else
bool ReadSystemStartOnLogin(const QString&) { return false; }
bool WriteSystemStartOnLogin(bool, const QString&, const QString&, QString& error)
{
    error = DesktopWindowBehaviorModel::tr("Starting at system login is not supported on this platform.");
    return false;
}
#endif
} // namespace

DesktopWindowBehaviorModel::DesktopWindowBehaviorModel(PreferencesStore& preferences, QString chain_name, QObject* parent)
    : DesktopWindowBehaviorModel(DefaultDesktopPlatform(), preferences, std::move(chain_name), parent)
{
}

DesktopWindowBehaviorModel::DesktopWindowBehaviorModel(bool desktop_platform, PreferencesStore& preferences, QString chain_name, QObject* parent)
    : QObject(parent),
      m_preferences(preferences),
      m_chain_name(NormalizedChainName(chain_name)),
      m_alive(std::make_shared<std::atomic<DesktopWindowBehaviorModel*>>(this)),
      m_desktop_platform(desktop_platform)
{
    if (!m_desktop_platform) {
        m_show_tray_icon = false;
        m_minimize_to_tray = false;
        m_minimize_on_close = false;
        m_start_on_login = false;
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
    const QString chain_name = m_chain_name;
    const bool start_supported = startOnLoginSupported();
    const bool posted = m_preferences.post([alive = m_alive, chain_name, start_supported](QSettings& settings) {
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
        loaded.start_on_login = start_supported && ReadSystemStartOnLogin(chain_name);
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
    if (!m_user_modified_start_on_login && m_start_on_login != state.start_on_login) {
        m_start_on_login = state.start_on_login;
        Q_EMIT startOnLoginChanged(m_start_on_login);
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

bool DesktopWindowBehaviorModel::startOnLoginSupported() const
{
    return m_desktop_platform && PlatformSupportsStartOnLogin();
}

void DesktopWindowBehaviorModel::setStartOnLogin(bool enabled)
{
    if (!startOnLoginSupported() || m_stopping) return;
    m_user_modified_start_on_login = true;
    if (m_start_on_login == enabled && m_start_on_login_error.isEmpty()) return;

    const bool previous = m_start_on_login;
    m_start_on_login = enabled;
    if (!m_start_on_login_error.isEmpty()) {
        m_start_on_login_error.clear();
        Q_EMIT startOnLoginErrorChanged();
    }
    Q_EMIT startOnLoginChanged(m_start_on_login);

    const quint64 request_id = ++m_start_on_login_request_id;
    const QString chain_name = m_chain_name;
    const QString exe_path = QCoreApplication::applicationFilePath();
    const bool posted = m_preferences.post([alive = m_alive, request_id, enabled, chain_name, exe_path](QSettings&) {
        QString write_error;
        const bool ok = WriteSystemStartOnLogin(enabled, chain_name, exe_path, write_error);
        const bool actual = ok ? enabled : ReadSystemStartOnLogin(chain_name);
        guithread::PostToGui([alive, request_id, ok, actual, write_error = std::move(write_error)] {
            auto* self = alive->load(std::memory_order_acquire);
            if (!self || self->m_stopping || self->m_start_on_login_request_id != request_id) return;
            if (!ok) {
                if (self->m_start_on_login != actual) {
                    self->m_start_on_login = actual;
                    Q_EMIT self->startOnLoginChanged(self->m_start_on_login);
                }
                if (self->m_start_on_login_error != write_error) {
                    self->m_start_on_login_error = write_error;
                    Q_EMIT self->startOnLoginErrorChanged();
                }
            }
        });
    });
    if (!posted) {
        if (m_start_on_login != previous) {
            m_start_on_login = previous;
            Q_EMIT startOnLoginChanged(m_start_on_login);
        }
    }
}

bool DesktopWindowBehaviorModel::shouldHideToTrayOnMinimize() const
{
    return m_desktop_platform && m_show_tray_icon && m_minimize_to_tray;
}

bool DesktopWindowBehaviorModel::shouldMinimizeWindowOnClose() const
{
    return m_desktop_platform && m_minimize_on_close;
}
