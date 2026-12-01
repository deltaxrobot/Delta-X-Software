#pragma once

#include <QWidget>

class ProgramStartPage final : public QWidget
{
    Q_OBJECT
public:
    explicit ProgramStartPage(QWidget* parent = nullptr);
    static QString lastFile(const QString& project);
    static void rememberFile(const QString& project, const QString& path);
    static QString exampleSource();
signals:
    void openRequested();
    void exampleRequested();
    void blankRequested();
};
