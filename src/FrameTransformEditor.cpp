#include "FrameTransformEditor.h"
#include "CalibrationMath.h"
#include "PlanarPointMap.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>
#include <algorithm>

FrameTransformEditor::FrameTransformEditor(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    auto* grid = new QGridLayout;
    layout->addLayout(grid);
    const auto field = [this](const QString& id, const QString& value = {}) {
        auto* edit = new QLineEdit(value, this);
        edit->setObjectName(id);
        edit->setMaxLength(64);
        connect(edit, &QLineEdit::textChanged, this, &FrameTransformEditor::evaluate);
        return edit;
    };
    source = field("sourceFrame", "Tray"); target = field("targetFrame", "Robot");
    sourceUnit = field("sourceUnit", "mm"); targetUnit = field("targetUnit", "mm");
    grid->addWidget(new QLabel(tr("Frame")), 0, 1);
    grid->addWidget(new QLabel(tr("Unit")), 0, 2);
    grid->addWidget(new QLabel(tr("Source")), 1, 0);
    grid->addWidget(source, 1, 1); grid->addWidget(sourceUnit, 1, 2);
    grid->addWidget(new QLabel(tr("Target")), 2, 0);
    grid->addWidget(target, 2, 1); grid->addWidget(targetUnit, 2, 2);
    method = new QComboBox(this);
    method->setObjectName("geometryMethod");
    method->addItems({tr("2-point similarity"), tr("4-point planar")});
    grid->addWidget(new QLabel(tr("Method")), 3, 0);
    grid->addWidget(method, 3, 1);
    reflect = new QCheckBox(tr("Reverse source Y"), this);
    grid->addWidget(reflect, 3, 2);

    auto* points = new QGridLayout;
    layout->addLayout(points);
    const QStringList columns{tr("Source X"), tr("Source Y"), tr("Target X"), tr("Target Y")};
    for (int col = 0; col < 4; ++col)
        points->addWidget(new QLabel(columns[col]), 0, col + 1);
    for (int row = 0; row < 5; ++row) {
        rowLabels[row] = new QLabel(row == 4 ? tr("Check point (optional)") : tr("Reference %1").arg(row + 1));
        points->addWidget(rowLabels[row], row + 1, 0);
        for (int col = 0; col < 4; ++col) {
            auto* edit = pairs[row][col] = field(QString("pair%1_%2").arg(row).arg(col));
            edit->setAccessibleName(rowLabels[row]->text() + " " + columns[col]);
            points->addWidget(edit, row + 1, col + 1);
        }
    }
    auto* options = new QGridLayout;
    layout->addLayout(options);
    tolerance = new QDoubleSpinBox(this);
    tolerance->setDecimals(6);
    tolerance->setRange(0.000001, 1.e9);
    tolerance->setValue(1.);
    options->addWidget(new QLabel(tr("Max. check error")), 0, 0);
    options->addWidget(tolerance, 0, 1);
    status = new QLabel(this);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    options->addWidget(status, 1, 0, 1, 3);
    name = field("transformName", "TrayToRobot");
    name->setMaxLength(48);
    options->addWidget(new QLabel(tr("Variable name")), 2, 0);
    options->addWidget(name, 2, 1);
    save = new QPushButton(tr("Save as variable"), this);
    save->setObjectName("geometrySaveTransform");
    options->addWidget(save, 2, 2);
    layout->addStretch();
    connect(method, qOverload<int>(&QComboBox::currentIndexChanged), this, &FrameTransformEditor::evaluate);
    connect(reflect, &QCheckBox::toggled, this, &FrameTransformEditor::evaluate);
    connect(tolerance, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &FrameTransformEditor::evaluate);
    connect(save, &QPushButton::clicked, this, [this] {
        evaluate();
        if (save->isEnabled()) emit saveRequested(name->text().trimmed(), transform, details);
    });
    evaluate();
}

void FrameTransformEditor::evaluate()
{
    save->setEnabled(false);
    const int count = method->currentIndex() == 0 ? 2 : 4;
    reflect->setVisible(count == 2);
    for (int row : {2, 3}) {
        rowLabels[row]->setVisible(count == 4);
        for (auto* edit : pairs[row]) edit->setVisible(count == 4);
    }
    const auto from = source->text().trimmed(), to = target->text().trimmed();
    const auto inUnit = sourceUnit->text().trimmed(), outUnit = targetUnit->text().trimmed();
    tolerance->setSuffix(" " + outUnit);
    if (from.isEmpty() || to.isEmpty() || inUnit.isEmpty() || outUnit.isEmpty()) {
        status->setText(tr("Enter both frame names and units."));
        return;
    }
    QVector<QPointF> inputs, outputs;
    const auto readXY = [this](int row, int col) -> std::optional<QPointF> {
        bool okX, okY;
        const double x = pairs[row][col]->text().trimmed().toDouble(&okX);
        const double y = pairs[row][col+1]->text().trimmed().toDouble(&okY);
        if (!okX || !okY || !std::isfinite(x) || !std::isfinite(y)) return {};
        return QPointF(x,y);
    };
    for (int row = 0; row < count; ++row) {
        const auto in = readXY(row,0), out = readXY(row,2);
        if (!in || !out) {
            status->setText(tr("Enter finite coordinates for reference %1.").arg(row + 1));
            return;
        }
        inputs << *in;
        outputs << *out;
    }
    if (count == 2) {
        const auto fit = CalibrationMath::calculateImageSimilarity(inputs[0], inputs[1], outputs[0], outputs[1],
                                                                  reflect->isChecked());
        if (!fit.isValid) { status->setText(fit.errorMessage); return; }
        transform = fit.transform;
    } else {
        const auto fit = CalibrationMath::calculateHomography(inputs, outputs);
        if (!fit.isValid) { status->setText(fit.errorMessage); return; }
        transform = fit.transform;
    }
    details = {{"source", from}, {"target", to}, {"sourceUnit", inUnit}, {"targetUnit", outUnit},
               {"method", count == 2 ? "similarity" : "homography"}};
    const bool hasCheck = std::any_of(pairs[4].begin(), pairs[4].end(), [](const QLineEdit* field) {
        return !field->text().trimmed().isEmpty();
    });
    if (hasCheck) {
        const auto check = readXY(4,0), measured = readXY(4,2);
        if (!check) {
            status->setText(tr("Complete the check point or clear it to save without checking."));
            return;
        }
        if (inputs.contains(*check) || (measured && outputs.contains(*measured))) {
            status->setText(tr("The check point must differ from every reference."));
            return;
        }
        const auto mapped = PlanarPointMap::map(transform, *check);
        if (!mapped) { status->setText(tr("No finite result at the check point.")); return; }
        if (!measured) {
            status->setText(tr("Mapped: (%1, %2) %3. Enter the measured target point.")
                .arg(mapped->x(), 0, 'g', 10).arg(mapped->y(), 0, 'g', 10).arg(outUnit));
            return;
        }
        const double error = std::hypot(mapped->x() - measured->x(), mapped->y() - measured->y());
        const bool pass = error <= tolerance->value();
        status->setText(tr("%1: (%2, %3) %4 | XY error: %5 %4 | %6").arg(to)
            .arg(mapped->x(), 0, 'g', 10).arg(mapped->y(), 0, 'g', 10).arg(outUnit)
            .arg(error, 0, 'g', 6).arg(pass ? tr("within limit") : tr("above limit")));
        if (!pass) return;
        details.insert("checkError", error);
        details.insert("tolerance", tolerance->value());
    } else {
        status->setText(tr("Transform ready to save."));
    }
    static const QRegularExpression identifier("^[A-Za-z_][A-Za-z0-9_]{0,47}$");
    if (identifier.match(name->text().trimmed()).hasMatch()) save->setEnabled(true);
    else status->setText(tr("Use an identifier for the variable name (e.g. TrayToRobot)."));
}
