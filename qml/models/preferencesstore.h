// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_PREFERENCESSTORE_H
#define BITCOIN_QML_MODELS_PREFERENCESSTORE_H

#include <qml/executor.h>
#include <qml/strand.h>

#include <QSettings>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantMap>

#include <concepts>
#include <functional>
#include <utility>

// Each settings identity has one FIFO on the shared application pool.
// Capture the identity before submitting work so network selection cannot
// redirect a queued write to a different store.
class PreferencesStore final
{
public:
    explicit PreferencesStore(execution::Executor& pool, QString application_name = {});
    PreferencesStore(execution::Executor& pool, QString application_name, QString organization_name,
                     QSettings::Format format, QSettings::Scope scope);
    ~PreferencesStore();

    PreferencesStore(const PreferencesStore&) = delete;
    PreferencesStore& operator=(const PreferencesStore&) = delete;

    // Run a read or write transaction against this settings identity
    // on the serialized preferences strand.
    bool post(std::function<void(QSettings&)> work);

    // Bind the store identity by value for work submitted to strand() through
    // another gateway (e.g. NodeSession::runOnPreferences). Only the worker opens it.
    template <typename Work>
    auto withSettings(Work work) const
    {
        return [format = m_format, scope = m_scope, org = m_organization_name, app = m_application_name,
                work = std::move(work)]<typename... Args>(Args&&... args) mutable
            requires std::invocable<Work&, QSettings&, Args...>
        {
            QSettings settings{format, scope, org, app};
            return work(settings, std::forward<Args>(args)...);
        };
    }

    // Read initial startup values before any QML engine runs, falling back to
    // legacy_application only for keys missing from this store without writing.
    QVariantMap readInitialValues(const QString& legacy_application, const QStringList& keys,
                                  bool* needs_migration = nullptr) const;

    // Called inside a store transaction. Only copy explicitly named keys.
    static void MigrateMissing(QSettings& settings, const QString& legacy_application, const QStringList& keys);

    void close(std::function<void()> on_closed = {});
    execution::Strand& strand() noexcept { return m_strand; }
    const execution::Strand& strand() const noexcept { return m_strand; }

private:
    execution::Strand m_strand;
    QString m_organization_name;
    QString m_application_name;
    QSettings::Format m_format;
    QSettings::Scope m_scope;
};

#endif // BITCOIN_QML_MODELS_PREFERENCESSTORE_H
