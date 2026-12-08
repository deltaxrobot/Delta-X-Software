#include "UiTheme.h"
#include "YoloDetectorPanel.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTableWidget>
#include <QCryptographicHash>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QSlider>
#include <QSpinBox>
#include <QUuid>
#include <QVBoxLayout>

YoloDetectorPanel::YoloDetectorPanel(const QString& adapter, quint16 port, QString host, QWidget* parent)
    : QWidget(parent), m_adapter(adapter), m_host(std::move(host)), m_port(port)
{
    m_choose = new QPushButton(tr("Load model…"), this);
    m_choose->setObjectName("loadYoloModel");
    m_choose->setToolTip(tr("Choose a trusted Ultralytics detection model (.pt)."));
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->setObjectName("yoloStatus");
    m_retry = new QPushButton(tr("Retry"), this);
    m_retry->hide();
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_choose);
    auto* row = new QHBoxLayout;
    auto* label = new QLabel(tr("Confidence"), this);
    m_confidence = new QSlider(Qt::Horizontal, this);
    m_confidence->setObjectName("yoloConfidenceSlider");
    m_confidence->setAccessibleName(label->text());
    m_confidence->setToolTip(tr("Solid boxes pass the threshold. Dashed boxes are below it and appear only in the preview."));
    m_confidence->setRange(0, 100);
    m_confidence->setValue(25);
    m_confidenceValue = new QSpinBox(this);
    m_confidenceValue->setObjectName("yoloConfidencePercent");
    m_confidenceValue->setAccessibleName(tr("Confidence percentage"));
    m_confidenceValue->setToolTip(m_confidence->toolTip());
    m_confidenceValue->setRange(0, 100);
    m_confidenceValue->setSuffix("%");
    m_confidenceValue->setValue(m_confidence->value());
    label->setBuddy(m_confidenceValue);
    row->addWidget(label);
    row->addStretch(1);
    row->addWidget(m_confidenceValue);
    layout->addLayout(row);
    layout->addWidget(m_confidence);
    connect(m_confidenceValue, &QSpinBox::valueChanged, m_confidence, &QSlider::setValue);
    connect(m_confidence, &QSlider::valueChanged, m_confidenceValue, &QSpinBox::setValue);
    connect(m_confidence, &QSlider::valueChanged, this, &YoloDetectorPanel::confidenceChanged);
    m_pickRulesButton = new QPushButton(tr("Pick rules…"), this);
    m_pickRulesButton->setToolTip(tr("Choose how each model class is measured and where it is picked."));
    layout->addWidget(m_pickRulesButton);
    connect(m_pickRulesButton, &QPushButton::clicked, this, &YoloDetectorPanel::editPickRules);
    layout->addWidget(m_status);
    layout->addWidget(m_retry);
    m_dataset = new QPushButton(tr("Collect images…"), this);
    m_dataset->setObjectName(QStringLiteral("openYoloDataset"));
    m_dataset->setToolTip(tr("Capture images, label each head and tail, and export a GPU training kit."));
    auto* datasetActions = new QHBoxLayout;
    datasetActions->addWidget(m_dataset);
    m_labelImages = new QPushButton(tr("Browse images…"), this);
    m_labelImages->setObjectName("openYoloLabels");
    datasetActions->addWidget(m_labelImages);
    layout->addLayout(datasetActions);
    connect(m_dataset, &QPushButton::clicked, this, [this] { emit datasetRequested(true); });
    connect(m_labelImages, &QPushButton::clicked, this, [this] { emit datasetRequested(false); });
    connect(m_choose, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, tr("Load YOLO model"), m_model,
                                                       tr("Ultralytics weights (*.pt)"));
        if (!path.isEmpty()) {
            emit modelSelected(path);
            m_model = path;
            start(true);
        }
    });
    connect(m_retry, &QPushButton::clicked, this, [this] { start(m_chosen); });
    hide();
}

void YoloDetectorPanel::selectJob(const QString& job, const QString& model, int confidencePercent, const QJsonObject& rules)
{
    m_pickRules = rules;
    setVisible(!job.isEmpty());
    if (!job.isEmpty())
        m_confidence->setValue(confidencePercent);
    if (job == m_job && model == m_model)
        return;
    m_job = job;
    m_model = model;
    start();
}

void YoloDetectorPanel::editPickRules()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Pick rules"));
    dialog.resize(440, 350);
    auto* layout = new QVBoxLayout(&dialog);
    const QStringList methods{"model", "rectangle", "circle", "hole"};
    const QStringList captions{tr("Model center"), tr("Four edges + heading"), tr("Circle center"), tr("Hole center")};
    const auto overrides = m_pickRules.value("classes").toObject();
    QStringList names = m_classNames;
    for (const auto& name : overrides.keys())
        if (!names.contains(name)) names.append(name);
    auto* table = new QTableWidget(names.size() + 1, 2, &dialog);
    table->setHorizontalHeaderLabels({tr("Class"), tr("Pick point")});
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(table);
    QList<QComboBox*> selectors;
    for (int i = 0; i < table->rowCount(); ++i) {
        const QString name = i ? names.at(i - 1) : tr("Default");
        table->setItem(i, 0, new QTableWidgetItem(name));
        auto* combo = new QComboBox(table);
        combo->setAccessibleName(tr("Pick point for %1").arg(name));
        if (i) combo->addItem(tr("Use default"), QString());
        for (int j = 0; j < methods.size(); ++j)
            combo->addItem(captions[j], methods[j]);
        const auto selected = i ? overrides.value(name).toString() : m_pickRules.value("default").toString("model");
        combo->setCurrentIndex(qMax(0, combo->findData(selected)));
        table->setCellWidget(i, 1, combo);
        selectors.append(combo);
    }
    if (names.isEmpty()) layout->addWidget(new QLabel(tr("Load a model to see its classes."), &dialog));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto originalJob = m_job, originalModel = m_model;
    if (dialog.exec() != QDialog::Accepted || originalJob != m_job || originalModel != m_model ||
        !m_pickRulesButton->isEnabled()) return;
    QJsonObject classes;
    for (int i = 0; i < names.size(); ++i) {
        const auto rule = selectors.at(i + 1)->currentData().toString();
        if (!rule.isEmpty()) classes.insert(names.at(i), rule);
    }
    QJsonObject rules{{"default", selectors.first()->currentData().toString()}, {"classes", classes}};
    if (rules != m_pickRules) {
        m_pickRules = rules;
        emit pickRulesChanged(rules);
    }
}

void YoloDetectorPanel::setEditingAllowed(bool allowed)
{
    m_dataset->setEnabled(allowed);
    m_labelImages->setEnabled(allowed);
    m_choose->setEnabled(allowed);
    m_pickRulesButton->setEnabled(allowed);
    m_retry->setEnabled(allowed);
    m_confidence->setEnabled(allowed);
    m_confidenceValue->setEnabled(allowed);
}

void YoloDetectorPanel::stopChild()
{
    if (!m_process)
        return;
    auto* child = m_process;
    m_process = nullptr;
    disconnect(child, nullptr, this, nullptr);
    connect(child, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), child, &QObject::deleteLater);
    child->kill();
    if (child->state() == QProcess::NotRunning)
        child->deleteLater();
}

void YoloDetectorPanel::shutdown()
{
    stopChild();
}

void YoloDetectorPanel::failed(const QString& reason)
{
    UiTheme::setStatusRole(m_status, QStringLiteral("danger"));
    m_status->setText(reason);
    m_status->setToolTip(reason);
    m_retry->show();
}

void YoloDetectorPanel::start(bool chosen)
{
    m_classNames.clear();
    m_chosen = chosen;
    stopChild();
    m_retry->hide();
    m_status->clear();
    UiTheme::setStatusRole(m_status, QStringLiteral("info"));
    m_status->setToolTip({});
    m_token = m_job.isEmpty() ? QByteArray() : QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    emit sessionChanged(m_token);
    m_choose->setText(m_model.isEmpty() ? tr("Load model…") : QFileInfo(m_model).fileName());
    m_choose->setToolTip(m_model.isEmpty() ? tr("Choose a trusted Ultralytics model (.pt).")
                                            : tr("%1\nClick to replace the model.").arg(m_model));
    if (m_job.isEmpty() || m_model.isEmpty())
        return;
    if (!QFileInfo(m_model).isReadable() || !QFileInfo(m_model).isFile() ||
        QFileInfo(m_model).suffix().compare("pt", Qt::CaseInsensitive) != 0)
        return failed(tr("Model unavailable. Choose a .pt file."));
    if (m_port == 0 || !QFileInfo(m_adapter).isFile())
        return failed(tr("YOLO adapter or project socket unavailable."));
    const QDir runtime(QFileInfo(m_adapter).dir().filePath("yolo-runtime"));
    QFile lock(runtime.filePath("uv.lock"));
    if (!lock.open(QIODevice::ReadOnly))
        return failed(tr("The YOLO runtime manifest is missing."));
    const auto version = QCryptographicHash::hash(lock.readAll(), QCryptographicHash::Sha256).toHex().left(16);
    m_env = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                .filePath("yolo/" + QString::fromLatin1(version));
#ifdef Q_OS_WIN
    const QString tool = "uv.exe";
#else
    const QString tool = "uv";
#endif
    QString uv = runtime.filePath(tool);
    if (!QFileInfo(uv).isExecutable())
        uv = QStandardPaths::findExecutable(tool);
    if (uv.isEmpty())
        return failed(tr("YOLO runtime installer missing. Reinstall Delta X Software."));
    m_status->setText(tr("Preparing YOLO… First use downloads the runtime."));
    launch(true, uv, {"sync", "--frozen", "--managed-python", "--python", "3.11",
                       "--no-install-project", "--project", runtime.absolutePath()});
}

void YoloDetectorPanel::launch(bool preparing, const QString& program, const QStringList& args)
{
    auto* child = new QProcess(this);
    m_process = child;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("UV_PROJECT_ENVIRONMENT", m_env);
    env.insert("DELTAX_VISION_SESSION", QString::fromLatin1(m_token));
    env.insert("YOLO_AUTOINSTALL", "false");
    child->setProcessEnvironment(env);
    child->setWorkingDirectory(QFileInfo(m_adapter).absolutePath());
    if (preparing) {
        child->setStandardOutputFile(QProcess::nullDevice());
    } else {
        connect(child, &QProcess::readyReadStandardOutput, this, [this, child] {
            while (child->canReadLine()) {
                const auto line = child->readLine();
                if (!line.startsWith("DX_CLASSES "))
                    continue;
                const auto classes = QJsonDocument::fromJson(line.mid(11)).array();
                m_classNames.clear();
                for (const auto& label : classes)
                    m_classNames.append(label.toString());
                m_classNames.removeDuplicates();
            }
        });
    }
    connect(child, &QProcess::readyReadStandardError, this, [this, child, preparing] {
        const QString chunk = QString::fromUtf8(child->readAllStandardError()).trimmed();
        if (chunk.isEmpty())
            return;
        child->setProperty("diagnostic", (child->property("diagnostic").toString() + '\n' + chunk).right(2048));
        if (preparing)
            m_status->setToolTip(chunk);
    });
    connect(child, &QProcess::errorOccurred, this, [this, child](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        m_process = nullptr;
        failed(child->errorString());
        child->deleteLater();
    });
    connect(child, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, child, preparing](int code, QProcess::ExitStatus status) {
        m_process = nullptr;
        child->deleteLater();
        if (code != 0 || status != QProcess::NormalExit || !preparing) {
            QString detail = child->property("diagnostic").toString().trimmed();
            failed(detail.isEmpty() ? tr("YOLO stopped (exit %1).").arg(code)
                                    : detail.section('\n', -1).left(300));
            m_status->setToolTip(detail);
            return;
        }
#ifdef Q_OS_WIN
        const QString python = QDir(m_env).filePath("Scripts/python.exe");
#else
        const QString python = QDir(m_env).filePath("bin/python");
#endif
        m_status->setText(tr("Loading model…"));
        QStringList args{"-I", "-B", m_adapter, "--host", m_host, "--port", QString::number(m_port),
                         "--model-path", m_model, "--device", "cpu", "--model-registry",
                         QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                             .filePath("yolo/selected-models")};
        if (m_chosen)
            args << "--remember-model";
        launch(false, python, args);
    });
    child->start(program, args);
}

void YoloDetectorPanel::detectorConnected(bool connected)
{
    if (m_process && !m_model.isEmpty() && !m_token.isEmpty() && !m_retry->isVisible() &&
        (connected || m_status->text() == tr("Model ready"))) {
        UiTheme::setStatusRole(m_status, connected ? QStringLiteral("success") : QStringLiteral("warning"));
        m_status->setText(connected ? tr("Model ready") : tr("Reconnecting…"));
    }
}
