// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/globalpreferences.h>

#include <qml/models/preferencesstore.h>

namespace {
const QString PALETTE = QStringLiteral("palette");
const QString TEXT_SCALE = QStringLiteral("textScale");
const QString REDUCE_MOTION = QStringLiteral("reduceMotion");
} // namespace

bool GlobalPreferences::initialize(PreferencesStore& store, const QString& legacy_application)
{
    // Read before either QML engine starts so the first frame uses saved
    // appearance without spinning a nested event loop. Explicit global values
    // always win over legacy keys, including false and 1.0.
    m_store = &store;
    bool needs_migration{false};
    const QVariantMap initial = store.readInitialValues(
        legacy_application, {PALETTE, TEXT_SCALE, REDUCE_MOTION}, &needs_migration);
    const QString palette = initial.value(PALETTE).toString();
    const double scale = initial.contains(TEXT_SCALE) ? initial.value(TEXT_SCALE).toDouble() : 1.0;
    const bool reduce = initial.contains(REDUCE_MOTION) ? initial.value(REDUCE_MOTION).toBool() : false;
    const bool palette_changed = m_palette_id != palette;
    const bool scale_changed = m_text_scale != scale;
    const bool reduce_changed = m_reduce_motion != reduce;
    m_palette_id = palette;
    m_text_scale = scale;
    m_reduce_motion = reduce;
    if (palette_changed) Q_EMIT paletteIdChanged();
    if (scale_changed) Q_EMIT textScaleChanged();
    if (reduce_changed) Q_EMIT reduceMotionChanged();
    if (!needs_migration) return true;
    return store.post([legacy_application](QSettings& settings) {
        PreferencesStore::MigrateMissing(settings, legacy_application, {PALETTE, TEXT_SCALE, REDUCE_MOTION});
    });
}

void GlobalPreferences::save(const QString& key, const QVariant& value)
{
    if (!m_store) return;
    m_store->post([key, value](QSettings& settings) { settings.setValue(key, value); });
}

void GlobalPreferences::setPaletteId(const QString& id)
{
    if (m_palette_id == id) return;
    m_palette_id = id;
    save(PALETTE, id);
    Q_EMIT paletteIdChanged();
}

void GlobalPreferences::setTextScale(double scale)
{
    if (m_text_scale == scale) return;
    m_text_scale = scale;
    save(TEXT_SCALE, scale);
    Q_EMIT textScaleChanged();
}

void GlobalPreferences::setReduceMotion(bool reduce)
{
    if (m_reduce_motion == reduce) return;
    m_reduce_motion = reduce;
    save(REDUCE_MOTION, reduce);
    Q_EMIT reduceMotionChanged();
}
