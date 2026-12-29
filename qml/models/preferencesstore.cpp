// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/preferencesstore.h>

#include <optional>
#include <utility>

PreferencesStore::PreferencesStore(execution::Executor& pool, QString application_name)
    : m_strand(pool)
{
    const QSettings defaults;
    m_organization_name = defaults.organizationName();
    m_application_name = application_name.isEmpty() ? defaults.applicationName() : std::move(application_name);
    m_format = defaults.format();
    m_scope = defaults.scope();
}

PreferencesStore::PreferencesStore(execution::Executor& pool, QString application_name, QString organization_name,
                                   QSettings::Format format, QSettings::Scope scope)
    : m_strand(pool),
      m_organization_name(std::move(organization_name)),
      m_application_name(std::move(application_name)),
      m_format(format),
      m_scope(scope)
{
}

PreferencesStore::~PreferencesStore()
{
    m_strand.close();
}

bool PreferencesStore::post(std::function<void(QSettings&)> work)
{
    if (!work) return false;
    return m_strand.post(withSettings(std::move(work)));
}

QVariantMap PreferencesStore::readInitialValues(const QString& legacy_application, const QStringList& keys,
                                                bool* needs_migration) const
{
    const QSettings settings{m_format, m_scope, m_organization_name, m_application_name};
    std::optional<QSettings> legacy;
    QVariantMap values;
    bool migrate{false};
    for (const auto& key : keys) {
        if (settings.contains(key)) {
            values.insert(key, settings.value(key));
            continue;
        }
        if (legacy_application.isEmpty()) continue;
        if (!legacy) legacy.emplace(m_format, m_scope, m_organization_name, legacy_application);
        if (legacy->contains(key)) {
            values.insert(key, legacy->value(key));
            migrate = true;
        }
    }
    if (needs_migration) *needs_migration = migrate;
    return values;
}

void PreferencesStore::MigrateMissing(QSettings& settings, const QString& legacy_application, const QStringList& keys)
{
    if (legacy_application.isEmpty()) return;
    std::optional<QSettings> legacy;
    for (const auto& key : keys) {
        if (settings.contains(key)) continue;
        if (!legacy) legacy.emplace(settings.format(), settings.scope(), settings.organizationName(), legacy_application);
        if (legacy->contains(key)) settings.setValue(key, legacy->value(key));
    }
}

void PreferencesStore::close(std::function<void()> on_closed)
{
    m_strand.close();
    if (on_closed) m_strand.whenDrained(std::move(on_closed));
}
