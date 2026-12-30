#include "theme.h"

#include <QApplication>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QTimer>

#include "icons.h"

namespace {

Theme g_theme = Theme::Light;

}  // namespace

QPalette themePalette(Theme theme)
{
    const bool dark = theme == Theme::Dark;
    const auto pick = [dark](const char* light, const char* darkOne) { return QColor(dark ? darkOne : light); };
    QPalette look;
    look.setColor(QPalette::Window, pick("#F0F0F0", "#1E1E1E"));
    look.setColor(QPalette::WindowText, pick("#000000", "#FFFFFF"));
    look.setColor(QPalette::Base, pick("#FFFFFF", "#121212"));
    look.setColor(QPalette::AlternateBase, pick("#F2F2F2", "#1C1C1C"));
    look.setColor(QPalette::Text, pick("#000000", "#FFFFFF"));
    look.setColor(QPalette::Button, pick("#E6E6E6", "#333333"));
    look.setColor(QPalette::ButtonText, pick("#000000", "#FFFFFF"));
    look.setColor(QPalette::BrightText, pick("#FFFFFF", "#FFFFFF"));
    look.setColor(QPalette::ToolTipBase, pick("#FFFFE0", "#333333"));
    look.setColor(QPalette::ToolTipText, pick("#000000", "#FFFFFF"));
    look.setColor(QPalette::PlaceholderText, pick("#595959", "#A6A6A6"));
    // What is selected: white on a deep blue, or black on a pale one.
    look.setColor(QPalette::Highlight, pick("#0B3D91", "#9CC8FF"));
    look.setColor(QPalette::HighlightedText, pick("#FFFFFF", "#000000"));
    look.setColor(QPalette::Link, pick("#0000A0", "#9CC8FF"));
    look.setColor(QPalette::LinkVisited, pick("#5A0080", "#D7A8FF"));
    // The edges the style draws frames and bevels with.
    look.setColor(QPalette::Light, pick("#FFFFFF", "#5A5A5A"));
    look.setColor(QPalette::Midlight, pick("#F7F7F7", "#454545"));
    look.setColor(QPalette::Mid, pick("#8C8C8C", "#5A5A5A"));
    look.setColor(QPalette::Dark, pick("#6E6E6E", "#101010"));
    look.setColor(QPalette::Shadow, pick("#000000", "#000000"));
    // What cannot be used is paler: it is not there to be read.
    for (const QPalette::ColorRole role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        look.setColor(QPalette::Disabled, role, pick("#6E6E6E", "#8C8C8C"));
    look.setColor(QPalette::Disabled, QPalette::Highlight, pick("#B0B0B0", "#4A4A4A"));
    look.setColor(QPalette::Disabled, QPalette::HighlightedText, pick("#000000", "#FFFFFF"));
    return look;
}

#ifdef Q_OS_MACOS
namespace {

void watchSystemAppearance()
{
    static bool watched = false;
    if (watched)
        return;
    watched = true;
    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, qApp,
                     [](Qt::ColorScheme scheme) {
                         if (scheme == Qt::ColorScheme::Dark)
                             g_theme = Theme::Dark;
                         else if (scheme == Qt::ColorScheme::Light)
                             g_theme = Theme::Light;
                         QTimer::singleShot(0, qApp, [] { refreshThemedIcons(); });
                     });
}

}  // namespace
#endif

void applyTheme(Theme theme)
{
    g_theme = theme;
#ifdef Q_OS_MACOS
    watchSystemAppearance();
    // Native macOS style: no Fusion, no custom palette. The appearance is
    // chosen for the whole application, controls keep their system look.
    if (!QApplication::style() || QApplication::style()->objectName().compare("macos", Qt::CaseInsensitive) != 0)
        QApplication::setStyle(QStyleFactory::create("macos"));
    QApplication::setPalette(QPalette());
    QGuiApplication::styleHints()->setColorScheme(theme == Theme::Dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
#else
    if (!QApplication::style() || QApplication::style()->objectName().compare("fusion", Qt::CaseInsensitive) != 0)
        QApplication::setStyle(QStyleFactory::create("Fusion"));
    QApplication::setPalette(themePalette(theme));
#endif
    refreshThemedIcons();
}

void applySystemTheme()
{
#ifdef Q_OS_MACOS
    watchSystemAppearance();
    if (!QApplication::style() || QApplication::style()->objectName().compare("macos", Qt::CaseInsensitive) != 0)
        QApplication::setStyle(QStyleFactory::create("macos"));
    QApplication::setPalette(QPalette());
    const Qt::ColorScheme scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme == Qt::ColorScheme::Dark)
        g_theme = Theme::Dark;
    else if (scheme == Qt::ColorScheme::Light)
        g_theme = Theme::Light;
    else
        g_theme = QApplication::palette().color(QPalette::Window).lightness() < 128 ? Theme::Dark : Theme::Light;
    refreshThemedIcons();
#else
    applyTheme(g_theme);
#endif
}

Theme currentTheme()
{
    return g_theme;
}
