#pragma once

#include <QWidget>
#include <QMap>

class ProgramStartPage final : public QWidget
{
    Q_OBJECT
public:
    explicit ProgramStartPage(QWidget* parent = nullptr);
    static QMap<int, QString> savedFiles(const QString& project);
    static void rememberFile(const QString& project, const QString& path, int worker = 0);
    static QString exampleSource();
signals:
    void openRequested();
    void exampleRequested();
    void blankRequested();
};
