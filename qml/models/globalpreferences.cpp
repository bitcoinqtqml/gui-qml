// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qml/models/globalpreferences.h>

#include <qml/models/preferencesstore.h>

#include <cmath>

namespace {
const QString PALETTE = QStringLiteral("palette");
const QString TEXT_SCALE = QStringLiteral("textScale");
const QString REDUCE_MOTION = QStringLiteral("reduceMotion");
const QString BLOCKCLOCK_SIZE = QStringLiteral("blockclocksize");
const QString DARK = QStringLiteral("dark");

QStringList AppearanceKeys()
{
    return {PALETTE, TEXT_SCALE, REDUCE_MOTION, BLOCKCLOCK_SIZE, DARK};
}
} // namespace

bool GlobalPreferences::initialize(PreferencesStore& store, const QString& legacy_application)
{
    // Read before either QML engine starts so the first frame uses saved
    // appearance without spinning a nested event loop. Explicit global values
    // always win over legacy keys, including false and 1.0.
    m_store = &store;
    bool needs_migration{false};
    const QStringList keys = AppearanceKeys();
    const QVariantMap initial = store.readInitialValues(legacy_application, keys, &needs_migration);
    const QString palette = initial.value(PALETTE).toString();
    const double scale = initial.contains(TEXT_SCALE) ? initial.value(TEXT_SCALE).toDouble() : 1.0;
    const bool reduce = initial.contains(REDUCE_MOTION) ? initial.value(REDUCE_MOTION).toBool() : false;
    const double raw_blockclock = initial.contains(BLOCKCLOCK_SIZE) ? initial.value(BLOCKCLOCK_SIZE).toDouble() : DEFAULT_BLOCKCLOCK_SIZE;
    const double blockclocksize = std::isfinite(raw_blockclock) && raw_blockclock > 0.0 ? raw_blockclock : DEFAULT_BLOCKCLOCK_SIZE;
    const bool dark = initial.contains(DARK) ? initial.value(DARK).toBool() : true;
    const bool palette_changed = m_palette_id != palette;
    const bool scale_changed = m_text_scale != scale;
    const bool reduce_changed = m_reduce_motion != reduce;
    const bool blockclock_changed = m_blockclocksize != blockclocksize;
    const bool dark_changed = m_dark != dark;
    m_palette_id = palette;
    m_text_scale = scale;
    m_reduce_motion = reduce;
    m_blockclocksize = blockclocksize;
    m_dark = dark;
    if (palette_changed) Q_EMIT paletteIdChanged();
    if (scale_changed) Q_EMIT textScaleChanged();
    if (reduce_changed) Q_EMIT reduceMotionChanged();
    if (blockclock_changed) Q_EMIT blockclocksizeChanged();
    if (dark_changed) Q_EMIT darkChanged();
    if (!needs_migration) return true;
    return store.post([legacy_application, keys](QSettings& settings) {
        PreferencesStore::MigrateMissing(settings, legacy_application, keys);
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

void GlobalPreferences::setBlockclocksize(double size)
{
    if (!std::isfinite(size) || size <= 0.0 || m_blockclocksize == size) return;
    m_blockclocksize = size;
    save(BLOCKCLOCK_SIZE, size);
    Q_EMIT blockclocksizeChanged();
}

void GlobalPreferences::setDark(bool dark)
{
    if (m_dark == dark) return;
    m_dark = dark;
    save(DARK, dark);
    Q_EMIT darkChanged();
}
