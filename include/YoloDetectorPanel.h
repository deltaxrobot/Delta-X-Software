#pragma once

#include <QWidget>
#include <QJsonObject>
#include <QStringList>

class QLabel;
class QPushButton;
class QProcess;
class QSlider;
class QSpinBox;

class YoloDetectorPanel : public QWidget
{
    Q_OBJECT
public:
    explicit YoloDetectorPanel(const QString& adapter, quint16 port, QString host, QWidget* parent);
    void selectJob(const QString& job, const QString& model, int confidencePercent, const QJsonObject& rules);
    void setEditingAllowed(bool allowed);
    void detectorConnected(bool connected);
    void shutdown();

signals:
    void pickRulesChanged(const QJsonObject& rules);
    void confidenceChanged(int percent);
    void datasetRequested(bool collect);
    void modelSelected(const QString& model);
    void sessionChanged(const QByteArray& token);

private:
    void start(bool chosen = false);
    void stopChild();
    void launch(bool preparing, const QString& program, const QStringList& args);
    void failed(const QString& reason);

    QString m_adapter, m_host, m_job, m_model, m_env;
    bool m_chosen = false;
    quint16 m_port;
    QByteArray m_token;
    QProcess* m_process = nullptr;
    void editPickRules();
    QPushButton* m_pickRulesButton;
    QJsonObject m_pickRules;
    QStringList m_classNames;
    QSlider* m_confidence;
    QSpinBox* m_confidenceValue;
    QLabel* m_status;
    QPushButton* m_choose;
    QPushButton* m_retry;
    QPushButton *m_dataset, *m_labelImages;
};
