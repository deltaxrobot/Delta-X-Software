#include "PointToolController.h"
#include <QRegularExpression>
#include "RobotWindow.h"
#include "ui_GeometryPage.h"
#include "VariableManager.h"
#include <QMessageBox>
#include <QDateTime>
#include <QStatusBar>
#include <QtMath>

PointToolController::PointToolController(RobotWindow* parent, Ui::GeometryPage* form)
    : QObject(parent)
    , m_parent(parent)
    , m_form(form)
    , m_calculator(new PointCalculator())
    , m_cloudPointController(new CloudPointToolController(parent))
    , m_clipboard(QApplication::clipboard())
    , m_useCloudMapping(false)
    , m_defaultCloudMappingVariable("CloudMapping")
{
    // Register cv::Mat as Qt metatype
    qRegisterMetaType<cv::Mat>("cv::Mat");

    // Follows CloudPointMapper::mappingUpdated.
    setupCloudMappingIntegration();
}

void PointToolController::bindCalculationButtons()
{
    if (!m_form)
        return;
    connect(m_form->pbCalculateMappingMatrixTool, &QPushButton::clicked, this,
            [this] { m_form->pbAddMappingMatrix->setEnabled(calculateMappingMatrix()); });
    connect(m_form->pbCalculateTestPoint, &QPushButton::clicked, this, [this] {
        m_form->leTargetTestPointX->clear();
        m_form->leTargetTestPointY->clear();
        calculateTestPoint();
    });
    connect(m_form->pbCalVector, &QPushButton::clicked, this,
            [this] { m_form->pbAddVector->setEnabled(calculateVector()); });
}

PointToolController::~PointToolController()
{
    delete m_calculator;
    m_calculator = nullptr;
}

void PointToolController::setParent(RobotWindow* parent)
{
    m_parent = parent;
    QObject::setParent(parent);
    
    if (m_cloudPointController) {
        m_cloudPointController->setParent(parent);
    }
}

void PointToolController::initializeUI(QWidget* parentWidget)
{
    if (!parentWidget || !m_cloudPointController) {
        showError("Invalid parent widget or interpolated mapping controller");
        return;
    }
    
    // Initialize the interpolated multi-point mapping UI.
    m_cloudPointController->initializeUI(parentWidget);
    
    const QString qualifiedName = VariableManager::scopedKey(
        m_parent ? m_parent->ProjectName : QString(), m_defaultCloudMappingVariable);
    if (VariableManager::instance().containsFullKey(qualifiedName + QStringLiteral("_mapping"))) {
        m_useCloudMapping = importCloudMappingFromVariables(m_defaultCloudMappingVariable);
    }
}

CloudPointToolController* PointToolController::getCloudPointController() const
{
    return m_cloudPointController;
}

bool PointToolController::calculateMappingMatrix()
{
    if (!m_parent || !m_form) {
        showError("Controller not properly initialized");
        return false;
    }

    // The controls are on the Geometry page form.
    QPointF sourcePoint1, sourcePoint2, targetPoint1, targetPoint2;
    
    // Validate and extract points
    if (!validateAndExtractPoint2D(m_form->leMappingSourcePoint1X, m_form->leMappingSourcePoint1Y, sourcePoint1, "Camera-image reference 1")) {
        return false;
    }
    
    if (!validateAndExtractPoint2D(m_form->leMappingSourcePoint2X, m_form->leMappingSourcePoint2Y, sourcePoint2, "Camera-image reference 2")) {
        return false;
    }
    
    if (!validateAndExtractPoint2D(m_form->leMappingDestinationPoint1X, m_form->leMappingDestinationPoint1Y, targetPoint1, "Robot-workspace reference 1")) {
        return false;
    }
    
    if (!validateAndExtractPoint2D(m_form->leMappingDestinationPoint2X, m_form->leMappingDestinationPoint2Y, targetPoint2, "Robot-workspace reference 2")) {
        return false;
    }

    // Perform calculation
    auto result = m_calculator->calculateMappingTransform(sourcePoint1, sourcePoint2, targetPoint1, targetPoint2);
    
    if (!result.isValid) {
        showError(result.errorMessage);
        return false;
    }

    // Store results
    m_lastMappingTransform = result.transform;
    m_lastMappingMatrix = result.matrix;
    
    // Update display
    updateDisplayLabel(m_form->lbMatrixDisplay, result.displayText);
    
    showSuccess(QString("Similarity transform solved: scale %1, rotation %2 deg")
                    .arg(result.scale, 0, 'f', 6)
                    .arg(qRadiansToDegrees(result.rotationRadians), 0, 'f', 3));
    return true;
}

bool PointToolController::calculateVector()
{
    if (!m_parent || !m_form) {
        showError("Controller not properly initialized");
        return false;
    }

    QVector3D point1, point2;
    float magnitude;
    
    // Validate and extract points and magnitude
    if (!validateAndExtractPoint3D(m_form->leVectorPoint1X, m_form->leVectorPoint1Y, m_form->leVectorPoint1Z, point1, "Start position") ||
        !validateAndExtractPoint3D(m_form->leVectorPoint2X, m_form->leVectorPoint2Y, m_form->leVectorPoint2Z, point2, "End position") ||
        !validateAndExtractFloat(m_form->leVectorValue, magnitude, "Output magnitude")) {
        return false;
    }

    // Perform calculation
    auto result = m_calculator->calculateVector(point1, point2, magnitude);
    
    if (!result.isValid) {
        showError(result.errorMessage);
        return false;
    }

    // Store result
    m_lastCalculatedVector = result.vector;
    
    // Update UI with results
    setFormattedValue(m_form->leVectorX, result.vector.x());
    setFormattedValue(m_form->leVectorY, result.vector.y());
    setFormattedValue(m_form->leVectorZ, result.vector.z());
    
    showSuccess("Scaled direction vector calculated");
    return true;
}

bool PointToolController::calculateTestPoint()
{
    if (!m_parent || !m_form) {
        showError("Controller not properly initialized");
        return false;
    }

    // Get matrix name and test point
    QString matrixName = m_form->leTestMatrixName->text().trimmed();
    QPointF testPoint;
    
    if (!validateAndExtractPoint2D(m_form->leTestPointX, m_form->leTestPointY, testPoint, "Source test point")) {
        return false;
    }

    const QVector3D testPoint3D(testPoint.x(), testPoint.y(), 0.0f);

    if (matrixName.isEmpty() && shouldUseCloudMapping()) {
        CloudPointMapper* mapper = m_cloudPointController->getMapper();
        const CloudPointMapper::MappingResult cloudResult = mapper->transformImageToReal(
            testPoint3D, mapper->defaultInterpolationMethod());
        if (cloudResult.isValid) {
            setFormattedValue(m_form->leTargetTestPointX, cloudResult.transformedPoint.x());
            setFormattedValue(m_form->leTargetTestPointY, cloudResult.transformedPoint.y());
            showSuccess(QString("Interpolated point mapped (confidence %1, estimated error %2 mm)")
                            .arg(cloudResult.confidence, 0, 'f', 3)
                            .arg(cloudResult.estimatedError, 0, 'f', 3));
            return true;
        }
    }
    
    // Fallback to traditional matrix approach
    if (matrixName.isEmpty()) {
        showError("Enter a saved transform variable or build an interpolated mapping");
        return false;
    }

    const QVariant storedMatrix = VariableManager::instance().getVarScoped(
        m_parent->ProjectName, matrixName);
    if (!storedMatrix.isValid() || !storedMatrix.canConvert<QTransform>()) {
        showError(QString("Transform variable '%1' was not found. Solve and save a transform first.").arg(matrixName));
        return false;
    }
    const QTransform matrix = storedMatrix.value<QTransform>();
    if (qFuzzyIsNull(matrix.determinant())) {
        showError(QString("Transform variable '%1' is singular and cannot be applied.").arg(matrixName));
        return false;
    }

    // Transform point
    auto result = m_calculator->transformPoint(testPoint, matrix);
    
    if (!result.isValid) {
        showError(result.errorMessage);
        return false;
    }

    // Update UI with result
    setFormattedValue(m_form->leTargetTestPointX, result.transformedPoint.x());
    setFormattedValue(m_form->leTargetTestPointY, result.transformedPoint.y());
    
    showSuccess("Test point transformed");
    return true;
}

QVector3D PointToolController::transformPointUsingCloudMapping(const QVector3D& imageCoord, int method)
{
    if (!m_cloudPointController) {
        return QVector3D();
    }
    
    CloudPointMapper* mapper = m_cloudPointController->getMapper();
    if (!mapper || mapper->getPointCount() < 3) {
        return QVector3D();
    }
    
    CloudPointMapper::InterpolationMethod interpMethod = static_cast<CloudPointMapper::InterpolationMethod>(method);
    CloudPointMapper::MappingResult result = mapper->transformImageToReal(imageCoord, interpMethod);
    
    if (result.isValid) {
        return result.transformedPoint;
    }
    
    return QVector3D();
}

bool PointToolController::isCloudMappingAvailable() const
{
    if (!m_cloudPointController) {
        return false;
    }
    
    CloudPointMapper* mapper = m_cloudPointController->getMapper();
    if (!mapper) {
        return false;
    }
    
    CloudPointMapper::MappingStats stats = mapper->getMappingStats();
    return stats.isValid && mapper->getPointCount() >= 3;
}

QString PointToolController::getCloudMappingStats() const
{
    if (!m_cloudPointController) {
        return "Cloud mapping not available";
    }
    
    CloudPointMapper* mapper = m_cloudPointController->getMapper();
    if (!mapper) {
        return "Cloud mapping not initialized";
    }
    
    CloudPointMapper::MappingStats stats = mapper->getMappingStats();
    
    QString statsText;
    statsText += QString("Reference pairs: %1, ").arg(stats.totalPoints);
    statsText += QString("Mean residual: %1 mm, ").arg(stats.averageError, 0, 'f', 2);
    statsText += QString("Image-area coverage: %1%, ").arg(stats.coverage, 0, 'f', 1);
    statsText += QString("Validation: %1").arg(stats.isValid ? "Passed" : "Not passed");
    
    return statsText;
}

bool PointToolController::exportCloudMappingToVariables(const QString& variableName)
{
    if (!m_cloudPointController) {
        return false;
    }
    
    CloudPointMapper* mapper = m_cloudPointController->getMapper();
    if (!mapper) {
        return false;
    }
    
    const QString qualifiedName = VariableManager::scopedKey(
        m_parent ? m_parent->ProjectName : QString(), variableName);
    return mapper->exportToVariableManager(qualifiedName);
}

bool PointToolController::importCloudMappingFromVariables(const QString& variableName)
{
    if (!m_cloudPointController) {
        return false;
    }
    
    CloudPointMapper* mapper = m_cloudPointController->getMapper();
    if (!mapper) {
        return false;
    }
    
    const QString qualifiedName = VariableManager::scopedKey(
        m_parent ? m_parent->ProjectName : QString(), variableName);
    return mapper->importFromVariableManager(qualifiedName);
}

void PointToolController::updateTestPoint(const QVector3D& testPoint)
{
    if (!m_parent || !m_form || !m_form->tbAutoMove->isChecked()) {
        return;
    }

    QVector3D currentPoint;
    if (!validateAndExtractPoint3D(m_form->leTestTrackingPointX, m_form->leTestTrackingPointY, m_form->leTestTrackingPointZ, currentPoint, "Current Point")) {
        return;
    }

    QVector3D newPoint = currentPoint + testPoint;
    
    setFormattedValue(m_form->leTestTrackingPointX, newPoint.x());
    setFormattedValue(m_form->leTestTrackingPointY, newPoint.y());
    setFormattedValue(m_form->leTestTrackingPointZ, newPoint.z());
}

void PointToolController::moveTestTrackingPoint()
{
    if (!m_parent || !m_form) {
        return;
    }

    QVector3D initialPoint;
    float distance;
    QString vectorName = m_form->leVelocityVector->text().trimmed();

    // Validate inputs
    if (!validateAndExtractPoint3D(m_form->leTestTrackingPointX, m_form->leTestTrackingPointY, m_form->leTestTrackingPointZ, initialPoint, "Initial Point") ||
        !validateAndExtractFloat(m_form->leMovingValue, distance, "Moving Distance")) {
        return;
    }

    if (vectorName.isEmpty()) {
        showError("Please enter a velocity vector name");
        return;
    }

    // Get stored vector
    QVector3D direction = getStoredVector(vectorName);
    if (direction.isNull()) {
        showError(QString("Vector '%1' not found. Please calculate a vector first.").arg(vectorName));
        return;
    }

    // Calculate new position
    QVector3D newPoint = m_calculator->updatePointPosition(initialPoint, direction, distance);
    
    // Update UI
    setFormattedValue(m_form->leTestTrackingPointX, newPoint.x());
    setFormattedValue(m_form->leTestTrackingPointY, newPoint.y());
    setFormattedValue(m_form->leTestTrackingPointZ, newPoint.z());
}

void PointToolController::pastePointValues(QLineEdit* xEdit, QLineEdit* yEdit, QLineEdit* zEdit)
{
    if (!xEdit || !yEdit) {
        return;
    }

    QString clipboardText = m_clipboard->text().trimmed();
    if (clipboardText.isEmpty()) {
        showError("Clipboard is empty");
        return;
    }

    float x, y, z = 0.0f;
    if (!parseClipboardPoint(clipboardText, x, y, z)) {
        showError("Invalid clipboard format. Expected: 'x,y' or 'x,y,z' or 'x y z'");
        return;
    }

    // Set values
    setFormattedValue(xEdit, x);
    setFormattedValue(yEdit, y);
    if (zEdit) {
        setFormattedValue(zEdit, z);
    }
}

void PointToolController::setCurrentRobotPosition(QLineEdit* xEdit, QLineEdit* yEdit, QLineEdit* zEdit)
{
    if (!m_parent || !xEdit || !yEdit || !zEdit) {
        return;
    }

    // Get current robot position from RobotParameters
    int robotId = m_parent->RbID;
    if (robotId >= 0 && robotId < m_parent->RobotParameters.size()) {
        const auto& robotPara = m_parent->RobotParameters[robotId];
        setFormattedValue(xEdit, robotPara.X);
        setFormattedValue(yEdit, robotPara.Y);
        setFormattedValue(zEdit, robotPara.Z);
    }
}

// Private methods implementation

void PointToolController::setupCloudMappingIntegration()
{
    // Cloud mapping is activated only after a validated profile is loaded.
    m_useCloudMapping = false;
    m_defaultCloudMappingVariable = "CloudMapping";
    
    // Connect to cloud mapping updates
    if (m_cloudPointController) {
        CloudPointMapper* mapper = m_cloudPointController->getMapper();
        if (mapper) {
            connect(mapper, &CloudPointMapper::mappingUpdated, this, &PointToolController::onCloudMappingUpdated);
        }
    }
}

bool PointToolController::shouldUseCloudMapping() const
{
    return m_useCloudMapping && isCloudMappingAvailable();
}

QVector3D PointToolController::fallbackToTraditionalMapping(const QVector3D& imageCoord)
{
    // This would use the traditional matrix-based approach
    // For now, return null to indicate fallback failed
    return QVector3D();
}

void PointToolController::onCloudMappingUpdated()
{
    if (!m_cloudPointController)
        return;
    CloudPointMapper* mapper = m_cloudPointController->getMapper();
    m_useCloudMapping = mapper && mapper->getMappingStats().isValid;
    if (m_useCloudMapping) {
        exportCloudMappingToVariables(m_defaultCloudMappingVariable);
    }
}

void PointToolController::onCalculationCompleted()
{
    // This slot can be used for future async operations
}

QTransform PointToolController::getStoredMatrix(const QString& matrixName)
{
    if (matrixName.isEmpty()) {
        return QTransform();
    }

    QVariant var = VariableManager::instance().getVarScoped(
        m_parent ? m_parent->ProjectName : QString(), matrixName);
    if (var.canConvert<QTransform>()) {
        return var.value<QTransform>();
    }

    return QTransform(); // Identity matrix
}

void PointToolController::storeMatrix(const QString& matrixName, const QTransform& transform)
{
    if (!matrixName.isEmpty()) {
        VariableManager::instance().updateVarScoped(
            m_parent ? m_parent->ProjectName : QString(), matrixName,
            QVariant::fromValue(transform));
    }
}

QVector3D PointToolController::getStoredVector(const QString& vectorName)
{
    if (vectorName.isEmpty()) {
        return QVector3D();
    }

    QVariant var = VariableManager::instance().getVarScoped(
        m_parent ? m_parent->ProjectName : QString(), vectorName);
    if (var.canConvert<QVector3D>()) {
        return var.value<QVector3D>();
    }

    return QVector3D(); // Zero vector
}

void PointToolController::storeVector(const QString& vectorName, const QVector3D& vector)
{
    if (!vectorName.isEmpty()) {
        VariableManager::instance().updateVarScoped(
            m_parent ? m_parent->ProjectName : QString(), vectorName,
            QVariant::fromValue(vector));
    }
}

// Private helper methods

void PointToolController::showError(const QString& message)
{
    if (m_parent) {
        InputValidator::showError(m_parent, message, "Calibration Error");
    }
}

void PointToolController::showSuccess(const QString& message)
{
    if (m_parent && m_parent->statusBar())
        m_parent->statusBar()->showMessage(message, 6000);
}

void PointToolController::updateDisplayLabel(QLabel* label, const QString& text)
{
    if (label) {
        label->setText(text);
    }
}

bool PointToolController::validateAndExtractPoint2D(QLineEdit* xEdit, QLineEdit* yEdit, QPointF& point, const QString& pointName)
{
    if (!xEdit || !yEdit) {
        showError("Invalid UI controls");
        return false;
    }

    if (!InputValidator::validateLineEditPoint2D(xEdit, yEdit, point, pointName)) {
        InputValidator::showValidationError(m_parent, pointName, "coordinate");
        return false;
    }

    return true;
}

bool PointToolController::validateAndExtractPoint3D(QLineEdit* xEdit, QLineEdit* yEdit, QLineEdit* zEdit, QVector3D& point, const QString& pointName)
{
    if (!xEdit || !yEdit || !zEdit) {
        showError("Invalid UI controls");
        return false;
    }

    if (!InputValidator::validateLineEditPoint3D(xEdit, yEdit, zEdit, point, pointName)) {
        InputValidator::showValidationError(m_parent, pointName, "3D coordinate");
        return false;
    }

    return true;
}

bool PointToolController::validateAndExtractFloat(QLineEdit* edit, float& value, const QString& fieldName)
{
    if (!edit) {
        showError("Invalid UI control");
        return false;
    }

    if (!InputValidator::validateLineEditFloat(edit, value, fieldName)) {
        InputValidator::showValidationError(m_parent, fieldName, "number");
        return false;
    }

    return true;
}

bool PointToolController::parseClipboardPoint(const QString& clipboardText, float& x, float& y, float& z)
{
    // Try to parse different formats
    QStringList parts = clipboardText.split(QRegularExpression("[,\\s]+"), Qt::SkipEmptyParts);
    
    if (parts.size() >= 2) {
        bool okX, okY, okZ = true;
        x = parts[0].toFloat(&okX);
        y = parts[1].toFloat(&okY);
        
        if (parts.size() >= 3) {
            z = parts[2].toFloat(&okZ);
        } else {
            z = 0.0f;
        }
        
        return okX && okY && okZ;
    }
    
    return false;
}

void PointToolController::setFormattedValue(QLineEdit* edit, float value)
{
    if (edit) {
        edit->setText(QString::number(value, 'f', 6));
    }
} 
