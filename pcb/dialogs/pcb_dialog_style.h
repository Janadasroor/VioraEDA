/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PCB_DIALOG_STYLE_H
#define PCB_DIALOG_STYLE_H

#include "theme_manager.h"
#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QString>

namespace PcbDialogStyle {

inline bool isLightTheme(const PCBTheme* theme = ThemeManager::theme()) {
    return theme && theme->type() == PCBTheme::Light;
}

inline bool isEngineeringTheme(const PCBTheme* theme = ThemeManager::theme()) {
    return theme && theme->type() == PCBTheme::Engineering;
}

inline QString accentColor(const PCBTheme* theme = ThemeManager::theme()) {
    return theme ? theme->accentColor().name() : QStringLiteral("#2563eb");
}

inline QString accentHoverColor(const PCBTheme* theme = ThemeManager::theme()) {
    return theme ? theme->accentHover().name() : QStringLiteral("#1d4ed8");
}

inline QString accentForeground(const PCBTheme* theme = ThemeManager::theme()) {
    return isEngineeringTheme(theme) ? QStringLiteral("#0b1120") : QStringLiteral("#ffffff");
}

inline QString secondaryTextColor(const PCBTheme* theme = ThemeManager::theme()) {
    return theme ? theme->textSecondary().name() : QStringLiteral("#94a3b8");
}

inline QString borderColor(const PCBTheme* theme = ThemeManager::theme()) {
    return theme ? theme->panelBorder().name() : QStringLiteral("#3f3f46");
}

inline QString statusSuccessColor(const PCBTheme* theme = ThemeManager::theme()) {
    return isLightTheme(theme) ? QStringLiteral("#15803d") : QStringLiteral("#4ade80");
}

inline QString statusWarningColor(const PCBTheme* theme = ThemeManager::theme()) {
    return isLightTheme(theme) ? QStringLiteral("#b45309") : QStringLiteral("#fbbf24");
}

inline QString statusErrorColor(const PCBTheme* theme = ThemeManager::theme()) {
    return isLightTheme(theme) ? QStringLiteral("#b91c1c") : QStringLiteral("#f87171");
}

inline QString statusInfoColor(const PCBTheme* theme = ThemeManager::theme()) {
    return isLightTheme(theme) ? QStringLiteral("#1d4ed8") : QStringLiteral("#38bdf8");
}

inline QString primaryButtonStyle(const PCBTheme* theme = ThemeManager::theme()) {
    const QString bg = accentColor(theme);
    const QString hover = accentHoverColor(theme);
    const QString fg = accentForeground(theme);
    const QString disabledBg = isLightTheme(theme) ? QStringLiteral("#cbd5e1") : QStringLiteral("#3f3f46");
    const QString disabledFg = isLightTheme(theme) ? QStringLiteral("#64748b") : QStringLiteral("#71717a");
    return QStringLiteral(
        "QPushButton { background-color: %1; color: %2; font-weight: 600; "
        "border: none; border-radius: 4px; padding: 7px 16px; }"
        "QPushButton:hover { background-color: %3; }"
        "QPushButton:disabled { background-color: %4; color: %5; }"
    ).arg(bg, fg, hover, disabledBg, disabledFg);
}

inline QString dangerButtonStyle(const PCBTheme* theme = ThemeManager::theme()) {
    const QString bg = isLightTheme(theme) ? QStringLiteral("#dc2626") : QStringLiteral("#b91c1c");
    const QString hover = isLightTheme(theme) ? QStringLiteral("#b91c1c") : QStringLiteral("#991b1b");
    const QString disabledBg = isLightTheme(theme) ? QStringLiteral("#cbd5e1") : QStringLiteral("#3f3f46");
    const QString disabledFg = isLightTheme(theme) ? QStringLiteral("#64748b") : QStringLiteral("#71717a");
    return QStringLiteral(
        "QPushButton { background-color: %1; color: #ffffff; font-weight: 600; "
        "border: none; border-radius: 4px; padding: 7px 16px; }"
        "QPushButton:hover { background-color: %2; }"
        "QPushButton:disabled { background-color: %3; color: %4; }"
    ).arg(bg, hover, disabledBg, disabledFg);
}

inline QString secondaryActionButtonStyle(const PCBTheme* theme = ThemeManager::theme()) {
    const QString bg = isLightTheme(theme) ? QStringLiteral("#0f766e") : QStringLiteral("#0e7490");
    const QString hover = isLightTheme(theme) ? QStringLiteral("#115e59") : QStringLiteral("#155e75");
    return QStringLiteral(
        "QPushButton { background-color: %1; color: #ffffff; font-weight: 600; "
        "border: none; border-radius: 4px; padding: 7px 16px; }"
        "QPushButton:hover { background-color: %2; }"
    ).arg(bg, hover);
}

inline QIcon tintedIcon(const QString& resourcePath, const QColor& color, int size = 16) {
    constexpr qreal dpr = 2.0;
    const int px = static_cast<int>(size * dpr);
    QPixmap src = QIcon(resourcePath).pixmap(px, px);
    if (src.isNull()) return QIcon();
    QPixmap out(px, px);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawPixmap(0, 0, src);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(out.rect(), color);
    p.end();
    out.setDevicePixelRatio(dpr);
    return QIcon(out);
}

} // namespace PcbDialogStyle

#endif // PCB_DIALOG_STYLE_H
