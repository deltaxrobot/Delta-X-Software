#pragma once
#include <QJsonObject>
#include <QList>
#include <QWidget>
class ProjectManager;
class RobotWindow;
class QComboBox;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTableWidget;
class CustomerWorkspace final : public QWidget
{
    Q_OBJECT
  public:
    explicit CustomerWorkspace(ProjectManager*, QWidget* parent = nullptr);
    QString selectedScope() const;
    void selectCell(const QString& scope);
    QJsonObject diagnostics() const;
    bool exportDiagnostics(const QString& path, QString* error = nullptr) const;
    bool prepareGeneratedJob(const QString& scope,int worker,const QString& name,QString* error=nullptr);
    bool saveJob(const QString& name, QString* error = nullptr);
    bool loadJob(const QString& name, QString* error = nullptr);
  public slots:
    void refresh();
  signals:
    void newCellRequested();
    void simulationRequested();
    void buildCellRequested();
    void runDemoRequested();
    void rotatingPickRequested();
    void upstreamPickRequested();
    void inclinedPickRequested();
    void diagonalPickRequested();
    void orientedPickRequested();
    void conveyorSimulationRequested();
    void importCellRequested();
    void cellSelected(QString scope);
    void setupRequested(QString scope, QString section);

  private:
    RobotWindow* selectedCell() const;
    QList<int> selectedWorkers() const;
    void saveSelection();
    void startJob();
    void resetCell();
    ProjectManager* m_projects;
    QComboBox* m_cells;
    QComboBox* m_jobs;
    QStackedWidget* m_pages;
    QTableWidget* m_programs;
    QLabel *m_state, *m_devices, *m_cameras, *m_queue, *m_message;
    QPushButton *m_start, *m_stop, *m_reset, *m_stopAll, *m_recover, *m_setupAction;
    QString m_tableIdentity;
    QString m_lastScope;
    QString m_actionError;
    bool m_wasBusy = false;
    bool m_finished = false;
};
