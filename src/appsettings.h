#pragma once
#include <QSettings>

namespace fps {
inline QSettings appSettings() {
    const QString streamSettings = qEnvironmentVariable("FPS_SETTINGS_FILE");
    if (!streamSettings.isEmpty())
        return QSettings(streamSettings, QSettings::IniFormat);
    // Explicit format preserves native storage during normal play, but lets tests
    // use an isolated INI directory instead of changing the user's Windows registry.
    return QSettings(QSettings::defaultFormat(), QSettings::UserScope, "BoundaryLab", "BoundaryFPS3D");
}
} // namespace fps
