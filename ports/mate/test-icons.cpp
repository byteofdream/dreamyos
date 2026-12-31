/* SPDX-License-Identifier: MIT
 * Exercise the Qt SVG/image plugins used by Kate, including KDE actions. */
#include <QApplication>
#include <QIcon>
#include <QImage>
#include <QPixmap>
#include <QDirIterator>
#include <QFile>
#include <QLibrary>
#include <QRegularExpression>
#include <QSet>
#include <QStyleHints>
#include <QPalette>
#include <QTextEdit>
#include <QMenu>
#include <QPushButton>
#include <QFileDialog>
#include <cstdio>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    const QPalette palette = app.palette();
    if (app.styleHints()->colorScheme() != Qt::ColorScheme::Dark ||
        palette.color(QPalette::Window).lightnessF() > .3 ||
        palette.color(QPalette::Base).lightnessF() > .3 ||
        palette.color(QPalette::Text).lightnessF() < .7) {
        std::fprintf(stderr, "qt-icon-test: dark Qt palette is missing\n");
        return 1;
    }
    QTextEdit text;
    QMenu menu;
    QPushButton button;
    QFileDialog dialog;
    QWidget *widgets[] = {&text, &menu, &button, &dialog};
    for (QWidget *widget : widgets) {
        if (widget->palette().color(QPalette::Window).lightnessF() > .3 ||
            widget->palette().color(QPalette::Text).lightnessF() < .7) {
            std::fprintf(stderr, "qt-icon-test: widget has a light palette\n");
            return 1;
        }
    }
    std::puts("qt-icon-test: dark application, editor, menu, button and file dialog palettes PASS");
    QSet<QString> names;
    for (const char *name : {
        "kate", "document-new", "document-open", "document-save", "document-save-as",
        "document-save-all", "document-close", "document-open-recent", "document-revert",
        "edit-undo", "edit-redo", "edit-cut", "edit-copy", "edit-paste", "edit-find",
        "edit-find-replace", "edit-select-all", "preferences-system", "configure",
        "configure-shortcuts", "view-split-left-right", "view-split-top-bottom",
        "view-close", "view-fullscreen", "code-block", "code-context",
        "code-function", "code-class", "code-variable", "tools-check-spelling",
        "format-indent-more", "format-indent-less", "document-print", "go-next",
        "go-previous", "project-open", "project-development", "folder-open",
        "window-close", "application-exit", "help-contents", "help-about"}) {
        names.insert(QString::fromLatin1(name));
    }
    // Read the same embedded action definitions that KTextEditor uses.
    QLibrary editor(QStringLiteral("KF6TextEditor"), 6);
    if (!editor.load()) {
        std::fprintf(stderr, "qt-icon-test: KTextEditor resource load failed\n");
        return 1;
    }
    QRegularExpression expression(QStringLiteral("(?:icon|theme)=\"([^\"]+)\""));
    QDirIterator resources(QStringLiteral(":/"), QDirIterator::Subdirectories);
    while (resources.hasNext()) {
        QString path = resources.next();
        if (!path.endsWith(QLatin1String(".rc")) && !path.endsWith(QLatin1String(".ui"))) continue;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) continue;
        auto matches = expression.globalMatch(QString::fromUtf8(file.readAll()));
        while (matches.hasNext()) names.insert(matches.next().captured(1));
    }
    std::printf("qt-icon-test: theme %s, fallback %s\n",
        qPrintable(QIcon::themeName()), qPrintable(QIcon::fallbackThemeName()));
    unsigned count=0;
    for (const QString &name : names) {
        if (!QIcon::hasThemeIcon(name)) {
            std::fprintf(stderr, "qt-icon-test: missing %s\n", qPrintable(name));
            return 1;
        }
        QIcon icon = QIcon::fromTheme(name);
        for (int size : {16, 22, 32, 48}) {
            QImage image = icon.pixmap(size, size).toImage().convertToFormat(QImage::Format_ARGB32);
            bool visible=false;
            for (int y=0; y<image.height() && !visible; y++)
                for (int x=0; x<image.width(); x++)
                    if (qAlpha(image.pixel(x,y))) { visible=true; break; }
            if (image.isNull() || !visible) {
                std::fprintf(stderr, "qt-icon-test: cannot render %s at %d\n", qPrintable(name), size);
                return 1;
            }
            count++;
        }
    }
    std::printf("qt-icon-test: %u Kate/Qt icon variants rendered PASS\n", count);
    return 0;
}
