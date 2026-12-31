/* SPDX-License-Identifier: MIT
 * Qt 6 platform palette for the Cinnamon desktop. Keep GTK integration for
 * fonts, dialogs and menus while supplying a consistent dark widget palette. */
#include <qpa/qplatformthemeplugin.h>
#include <qpa/qplatformtheme.h>
#include <qpa/qplatformthemefactory_p.h>
#include <QFont>
#include <QIcon>
#include <QPalette>
#include <QPixmap>
#include <QStringList>
#include <QVariant>
#include <memory>

class DreamyTheme final : public QPlatformTheme
{
    std::unique_ptr<QPlatformTheme> desktop{QPlatformThemeFactory::create(QStringLiteral("gtk3"))};
    QPalette dark;
    QFont sans{QStringLiteral("DejaVu Sans"), 11};
    QFont mono{QStringLiteral("DejaVu Sans Mono"), 11};
public:
    DreamyTheme()
    {
        const struct { QPalette::ColorRole role; const char *color; } colors[] = {
            {QPalette::Window, "#353535"}, {QPalette::WindowText, "#eeeeec"},
            {QPalette::Base, "#262626"}, {QPalette::AlternateBase, "#303030"},
            {QPalette::Text, "#eeeeec"}, {QPalette::Button, "#404040"},
            {QPalette::ButtonText, "#eeeeec"}, {QPalette::BrightText, "#ffffff"},
            {QPalette::Light, "#555555"}, {QPalette::Midlight, "#494949"},
            {QPalette::Mid, "#292929"}, {QPalette::Dark, "#202020"},
            {QPalette::Shadow, "#151515"}, {QPalette::Highlight, "#3584e4"},
            {QPalette::HighlightedText, "#ffffff"}, {QPalette::Link, "#78aeed"},
            {QPalette::LinkVisited, "#b69bd7"}, {QPalette::ToolTipBase, "#242424"},
            {QPalette::ToolTipText, "#eeeeec"}, {QPalette::PlaceholderText, "#a0a0a0"}
        };
        for (auto color : colors) dark.setColor(color.role, QColor(QString::fromLatin1(color.color)));
        for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::PlaceholderText})
            dark.setColor(QPalette::Disabled, role, QColor(QStringLiteral("#929292")));
        dark.setColor(QPalette::Disabled, QPalette::Highlight, QColor(QStringLiteral("#454545")));
    }
    Qt::ColorScheme colorScheme() const override { return Qt::ColorScheme::Dark; }
    const QPalette *palette(Palette = SystemPalette) const override { return &dark; }
    const QFont *font(Font type = SystemFont) const override
    {
        if (desktop) if (auto value = desktop->font(type)) return value;
        return type == FixedFont ? &mono : &sans;
    }
    QVariant themeHint(ThemeHint hint) const override
    {
        switch (hint) {
        case StyleNames: return QStringList{QStringLiteral("Fusion")};
        case SystemIconThemeName: return QStringLiteral("breeze-dark");
        case SystemIconFallbackThemeName: return QStringLiteral("breeze-dark");
        case IconThemeSearchPaths: return QStringList{QStringLiteral("/usr/share/icons")};
        default: return desktop ? desktop->themeHint(hint) : QPlatformTheme::themeHint(hint);
        }
    }
    bool usePlatformNativeDialog(DialogType type) const override
    { return desktop && desktop->usePlatformNativeDialog(type); }
    QPlatformDialogHelper *createPlatformDialogHelper(DialogType type) const override
    { return desktop ? desktop->createPlatformDialogHelper(type) : nullptr; }
    QPlatformMenuItem *createPlatformMenuItem() const override
    { return desktop ? desktop->createPlatformMenuItem() : nullptr; }
    QPlatformMenu *createPlatformMenu() const override
    { return desktop ? desktop->createPlatformMenu() : nullptr; }
    QPlatformMenuBar *createPlatformMenuBar() const override
    { return desktop ? desktop->createPlatformMenuBar() : nullptr; }
    QPlatformSystemTrayIcon *createPlatformSystemTrayIcon() const override
    { return desktop ? desktop->createPlatformSystemTrayIcon() : nullptr; }
    QPixmap standardPixmap(StandardPixmap type, const QSizeF &size) const override
    { return desktop ? desktop->standardPixmap(type, size) : QPlatformTheme::standardPixmap(type, size); }
    QIcon fileIcon(const QFileInfo &file, IconOptions options = {}) const override
    { return desktop ? desktop->fileIcon(file, options) : QPlatformTheme::fileIcon(file, options); }
    QIconEngine *createIconEngine(const QString &name) const override
    { return desktop ? desktop->createIconEngine(name) : QPlatformTheme::createIconEngine(name); }
    QList<QKeySequence> keyBindings(QKeySequence::StandardKey key) const override
    { return desktop ? desktop->keyBindings(key) : QPlatformTheme::keyBindings(key); }
};

class DreamyThemePlugin final : public QPlatformThemePlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformThemeFactoryInterface_iid FILE "qt-theme.json")
public:
    QPlatformTheme *create(const QString &key, const QStringList &) override
    { return key == QLatin1String("dreamyos") ? new DreamyTheme : nullptr; }
};

#include "qt-theme.moc"
