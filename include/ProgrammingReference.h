#pragma once

#include "PluginExtensionRegistry.h"
#include <QWidget>

class QComboBox;
class QLineEdit;
class QTextBrowser;
class QToolButton;

class ProgrammingReference final : public QWidget
{
public:
    explicit ProgrammingReference(const QVector<PluginGScriptPrimitive>& plugins, QWidget* parent = nullptr);
private:
    struct Page {
        QString title, path, text;
        bool markdown;
    };
    void addFile(const QString& title, const QString& path);
    void filter();
    void openPage(int index);
    void findNext();
    QVector<Page> pages;
    int current = -1;
    QComboBox* topics;
    QLineEdit* search;
    QTextBrowser* reader;
    QToolButton* next;
};
