#pragma once

#include <QObject>
#include <memory>

class QFileSystemModel;
class QString;

namespace Ui
{
class ProgramCodePage;
}

// The code side of the Program page: G-Script editor, program explorer, run
// controls and the variable and log panels. It sets its form up on the tab
// RobotWindow gives it, so the widgets keep their names and place. When the
// block programming plugin loads, RobotWindow puts this tab next to the block
// editor as the "Code" mode. Most of the page logic still lives in RobotWindow.
class ProgramCodePage : public QObject
{
    Q_OBJECT
  public:
    explicit ProgramCodePage(QWidget* tab);
    ~ProgramCodePage() override;

    // The program explorer shows the folder of a file system model that
    // RobotWindow sets on it. These do nothing before the model is set.
    void showFolder(const QString& path);
    void showParentFolder();
    void refreshFolder();
    bool createProgramFile(const QString& name, QString& error);

    // Appends text to the terminal panel. The panel is cleared once it holds
    // more than 200 lines, so a chatty device cannot grow it without limit.
    void appendTerminalText(const QString& text);

    const std::unique_ptr<Ui::ProgramCodePage> ui;

  private:
    QFileSystemModel* explorerModel() const;
};
