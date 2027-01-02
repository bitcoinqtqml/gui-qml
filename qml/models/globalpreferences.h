// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QML_MODELS_GLOBALPREFERENCES_H
#define BITCOIN_QML_MODELS_GLOBALPREFERENCES_H

#include <QObject>
#include <QString>
#include <QVariant>

class PreferencesStore;

// Shared by the onboarding and main engines. Only appearance preferences
// belong here. Network resets must leave them intact.
class GlobalPreferences : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString paletteId READ paletteId WRITE setPaletteId NOTIFY paletteIdChanged)
    Q_PROPERTY(double textScale READ textScale WRITE setTextScale NOTIFY textScaleChanged)
    Q_PROPERTY(bool reduceMotion READ reduceMotion WRITE setReduceMotion NOTIFY reduceMotionChanged)
    Q_PROPERTY(double blockclocksize READ blockclocksize WRITE setBlockclocksize NOTIFY blockclocksizeChanged)
    Q_PROPERTY(bool dark READ dark WRITE setDark NOTIFY darkChanged)

public:
    static constexpr double DEFAULT_BLOCKCLOCK_SIZE{5.0 / 12.0};

    // Early startup errors and isolated QML tests use in-memory defaults.
    GlobalPreferences() = default;
    // Read initial appearance synchronously during startup before any QML
    // engine is created, and queue legacy key migration on store's strand.
    bool initialize(PreferencesStore& store, const QString& legacy_application);

    QString paletteId() const { return m_palette_id; }
    double textScale() const { return m_text_scale; }
    bool reduceMotion() const { return m_reduce_motion; }
    double blockclocksize() const { return m_blockclocksize; }
    bool dark() const { return m_dark; }
    void setPaletteId(const QString& id);
    void setTextScale(double scale);
    void setReduceMotion(bool reduce);
    void setBlockclocksize(double size);
    void setDark(bool dark);

Q_SIGNALS:
    void paletteIdChanged();
    void textScaleChanged();
    void reduceMotionChanged();
    void blockclocksizeChanged();
    void darkChanged();

private:
    void save(const QString& key, const QVariant& value);

    PreferencesStore* m_store{nullptr};
    QString m_palette_id;
    double m_text_scale{1.0};
    bool m_reduce_motion{false};
    double m_blockclocksize{DEFAULT_BLOCKCLOCK_SIZE};
    bool m_dark{true};
};

#endif // BITCOIN_QML_MODELS_GLOBALPREFERENCES_H
