#ifndef UITHEME_H
#define UITHEME_H

#include <QString>
#include <QList>

class QColor;
class QTableWidgetItem;
class QApplication;
class QWidget;

namespace UiTheme
{
// Applies the shared application palette, typography, and widget stylesheet.
// Supported values are "Dark", "Light", and "Auto" (case-insensitive).
void apply(QApplication& application, const QString& requestedTheme);

QString effectiveTheme(const QString& requestedTheme);
// Resolve the same semantic foreground for custom paint, tables and labels.
QColor statusColor(const QString& role);
QTableWidgetItem* statusItem(const QString& text, const QString& role);
void setStatusRole(QWidget* widget, const QString& role);
void setControlRole(QWidget* widget, const QString& role);
void polishWidgetTree(QWidget* root);
// Remove legacy form styles before applying the shared component rules.
// Domain canvases may keep their own rendering styles.
void prepareForm(QWidget* root, const QList<QWidget*>& preservedRoots = {});
}

#endif // UITHEME_H
