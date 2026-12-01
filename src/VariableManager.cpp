#include "VariableManager.h"
#include "StorageFiles.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QMetaObject>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>
#include <QTime>
#include <QTransform>
#include <QUrl>

#include "QtMatrixCompat.h"
#include "UnityTool.h"

namespace {
QString resolveSettingsFilePath()
{
    QString baseDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (baseDir.isEmpty())
        baseDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (baseDir.isEmpty())
        baseDir = QDir::homePath() + QLatin1String("/.DeltaRobotSoftware");

    QDir dir(baseDir);
    if (!dir.exists())
        dir.mkpath(QStringLiteral("."));

    const QString targetPath = dir.filePath(QStringLiteral("settings.ini"));
    const QString legacyPath = QDir(QCoreApplication::applicationDirPath())
                                   .filePath(QStringLiteral("settings.ini"));
    if (!QFileInfo::exists(targetPath) && QFileInfo::exists(legacyPath))
        QFile::copy(legacyPath, targetPath);
    return targetPath;
}

const QString kManifestKey = QStringLiteral("__variables/keys");
const QString kTypePrefix = QStringLiteral("__variable_types/");

bool encodeForSettings(const QVariant& input, QVariant& output, QString& typeTag)
{
    const int typeId = input.metaType().id();
    switch (typeId) {
    case QMetaType::Float:
        // Controller positions use float; store them in the portable numeric format.
        output = double(input.toFloat());
        typeTag = QStringLiteral("double");
        return true;
    case QMetaType::Bool:
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Double:
    case QMetaType::QString:
    case QMetaType::QByteArray:
    case QMetaType::QStringList:
    case QMetaType::QDate:
    case QMetaType::QTime:
    case QMetaType::QDateTime:
        output = input;
        typeTag = QString::fromLatin1(input.metaType().name());
        return true;
    default:
        break;
    }

    if (typeId == qMetaTypeId<QVector3D>()) {
        const QVector3D value = input.value<QVector3D>();
        output = QStringLiteral("%1,%2,%3")
                     .arg(value.x(), 0, 'g', 16)
                     .arg(value.y(), 0, 'g', 16)
                     .arg(value.z(), 0, 'g', 16);
        typeTag = QStringLiteral("QVector3D");
        return true;
    }
    if (typeId == qMetaTypeId<QPointF>()) {
        const QPointF value = input.toPointF();
        output = QStringLiteral("%1,%2")
                     .arg(value.x(), 0, 'g', 16)
                     .arg(value.y(), 0, 'g', 16);
        typeTag = QStringLiteral("QPointF");
        return true;
    }
    if (typeId == qMetaTypeId<QRectF>()) {
        const QRectF value = input.toRectF();
        output = QStringLiteral("%1,%2,%3,%4")
                     .arg(value.x(), 0, 'g', 16)
                     .arg(value.y(), 0, 'g', 16)
                     .arg(value.width(), 0, 'g', 16)
                     .arg(value.height(), 0, 'g', 16);
        typeTag = QStringLiteral("QRectF");
        return true;
    }
    if (typeId == qMetaTypeId<QPolygonF>()) {
        QJsonArray points;
        const QPolygonF polygon = input.value<QPolygonF>();
        for (const QPointF& point : polygon)
            points.append(QJsonArray{point.x(), point.y()});
        output = QString::fromUtf8(QJsonDocument(points).toJson(QJsonDocument::Compact));
        typeTag = QStringLiteral("QPolygonF");
        return true;
    }
    if (typeId == qMetaTypeId<QTransform>()) {
        const QTransform value = input.value<QTransform>();
        output = QStringLiteral("%1,%2,%3,%4,%5,%6,%7,%8,%9")
                     .arg(value.m11(), 0, 'g', 17).arg(value.m12(), 0, 'g', 17).arg(value.m13(), 0, 'g', 17)
                     .arg(value.m21(), 0, 'g', 17).arg(value.m22(), 0, 'g', 17).arg(value.m23(), 0, 'g', 17)
                     .arg(value.m31(), 0, 'g', 17).arg(value.m32(), 0, 'g', 17).arg(value.m33(), 0, 'g', 17);
        typeTag = QStringLiteral("QTransform");
        return true;
    }
    if (typeId == qMetaTypeId<QMatrix>()) {
        const QMatrix value = input.value<QMatrix>();
        output = QStringLiteral("%1,%2,%3,%4,%5,%6")
                     .arg(value.m11(), 0, 'g', 16)
                     .arg(value.m12(), 0, 'g', 16)
                     .arg(value.m21(), 0, 'g', 16)
                     .arg(value.m22(), 0, 'g', 16)
                     .arg(value.dx(), 0, 'g', 16)
                     .arg(value.dy(), 0, 'g', 16);
        typeTag = QStringLiteral("QMatrix");
        return true;
    }
    if (typeId == QMetaType::QVariantMap || typeId == QMetaType::QVariantList) {
        const QJsonDocument document = QJsonDocument::fromVariant(input);
        if (!document.isNull()) {
            output = QString::fromUtf8(document.toJson(QJsonDocument::Compact));
            typeTag = typeId == QMetaType::QVariantMap
                ? QStringLiteral("QVariantMap") : QStringLiteral("QVariantList");
            return true;
        }
    }
    if (typeId == qMetaTypeId<QUrl>()) {
        output = input.toUrl().toString();
        typeTag = QStringLiteral("QUrl");
        return true;
    }
    return false;
}

QVariant decodeLegacyValue(const QVariant& raw)
{
    if (raw.metaType().id() != QMetaType::QString)
        return raw;

    const QString text = raw.toString().trimmed();
    if (!text.isEmpty() && (text.front() == '{' || text.front() == '[')) {
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8(), &error);
        if (error.error == QJsonParseError::NoError && !document.isNull())
            return document.toVariant();
    }

    const QStringList parts = text.split(',');
    QVector<double> numbers;
    numbers.reserve(parts.size());
    for (const QString& part : parts) {
        bool ok = false;
        const double number = part.toDouble(&ok);
        if (!ok)
            return raw;
        numbers.append(number);
    }
    if (numbers.size() == 2)
        return QPointF(numbers[0], numbers[1]);
    if (numbers.size() == 3)
        return QVariant::fromValue(QVector3D(numbers[0], numbers[1], numbers[2]));
    if (numbers.size() == 6)
        return QVariant::fromValue(QTransform(numbers[0], numbers[1], 0,
                                              numbers[2], numbers[3], 0,
                                              numbers[4], numbers[5], 1));
    return raw;
}

QVariant decodeTypedValue(const QVariant& raw, const QString& typeTag)
{
    if (typeTag.isEmpty())
        return decodeLegacyValue(raw);
    if (typeTag == QStringLiteral("QString"))
        return raw.toString();
    // INI scalar values become QString in a fresh process. Restore their declared
    // types before calibration fingerprints or JSON serialization inspect them.
    if (QStringList{"bool", "int", "uint", "qlonglong", "qulonglong", "double",
                    "QByteArray", "QStringList", "QDate", "QTime", "QDateTime"}.contains(typeTag)) {
        QVariant restored = raw;
        const auto type = QMetaType::fromName(typeTag.toLatin1());
        if (type.isValid() && restored.convert(type)) return restored;
        return raw;
    }
    if (typeTag == QStringLiteral("QVector3D")) {
        const QStringList values = raw.toString().split(',');
        if (values.size() == 3)
            return QVariant::fromValue(QVector3D(values[0].toDouble(),
                                                 values[1].toDouble(),
                                                 values[2].toDouble()));
    }
    if (typeTag == QStringLiteral("QPointF")) {
        const QStringList values = raw.toString().split(',');
        if (values.size() == 2)
            return QPointF(values[0].toDouble(), values[1].toDouble());
    }
    if (typeTag == QStringLiteral("QRectF")) {
        const QStringList values = raw.toString().split(',');
        if (values.size() == 4)
            return QRectF(values[0].toDouble(), values[1].toDouble(),
                          values[2].toDouble(), values[3].toDouble());
    }
    if (typeTag == QStringLiteral("QPolygonF")) {
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(
            raw.toString().toUtf8(), &error);
        if (error.error == QJsonParseError::NoError && document.isArray()) {
            QPolygonF polygon;
            for (const QJsonValue& value : document.array()) {
                const QJsonArray point = value.toArray();
                if (point.size() == 2)
                    polygon.append(QPointF(point[0].toDouble(), point[1].toDouble()));
            }
            return polygon;
        }
    }
    if (typeTag == QStringLiteral("QTransform") || typeTag == QStringLiteral("QMatrix")) {
        const QStringList values = raw.toString().split(',');
        if (typeTag == "QTransform" && values.size() == 9)
            return QVariant::fromValue(QTransform(values[0].toDouble(), values[1].toDouble(), values[2].toDouble(),
                values[3].toDouble(), values[4].toDouble(), values[5].toDouble(),
                values[6].toDouble(), values[7].toDouble(), values[8].toDouble()));
        if (values.size() == 6) {
            const double m11 = values[0].toDouble();
            const double m12 = values[1].toDouble();
            const double m21 = values[2].toDouble();
            const double m22 = values[3].toDouble();
            const double dx = values[4].toDouble();
            const double dy = values[5].toDouble();
            if (typeTag == QStringLiteral("QMatrix"))
                return QVariant::fromValue(QMatrix(m11, m12, m21, m22, dx, dy));
            return QVariant::fromValue(QTransform(m11, m12, 0,
                                                  m21, m22, 0,
                                                  dx, dy, 1));
        }
    }
    if (typeTag == QStringLiteral("QVariantMap") ||
        typeTag == QStringLiteral("QVariantList")) {
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(raw.toString().toUtf8(), &error);
        if (error.error == QJsonParseError::NoError)
            return document.toVariant();
    }
    if (typeTag == QStringLiteral("QUrl"))
        return QUrl(raw.toString());
    return raw;
}
}

VariableManager::VariableManager(QObject* parent)
    : QObject(parent),
      m_settings(resolveSettingsFilePath(), QSettings::IniFormat),
      m_saveTimer(new QTimer(this))
{
    QByteArray initial;
    StorageFiles::read(m_settings.fileName(), &initial, &m_loadError);
    m_diskDigest = StorageFiles::digest(initial);
    qRegisterMetaType<QHash<QString, QVariant>>("QHash<QString,QVariant>");
    m_saveTimer->setSingleShot(true);
    connect(m_saveTimer, &QTimer::timeout, this, &VariableManager::saveToQSettings);
    connect(this, &VariableManager::varAdded,
            this, &VariableManager::UpdateVarToModel);
    connect(this, &VariableManager::varUpdated,
            this, &VariableManager::UpdateVarToModel);
    connect(this, &VariableManager::varsUpdated,
            this, &VariableManager::UpdateVarsToModels);
}

VariableManager& VariableManager::instance()
{
    static VariableManager manager;
    return manager;
}

QString VariableManager::normalizeKey(const QString& key)
{
    if (key.isEmpty()) return key;
    bool canonical = !key.startsWith('.') && !key.endsWith('.') && !key.contains(QStringLiteral(".."));
    if (canonical) {
        for (const QChar ch : key) {
            if (ch == '#' || ch.isSpace()) {
                canonical = false;
                break;
            }
        }
        if (canonical) return key;
    }
    QString result;
    result.reserve(key.size());
    for (const QChar ch : key)
        if (ch != '#' && !ch.isSpace()) result.append(ch);
    while (result.contains(QStringLiteral("..")))
        result.replace(QStringLiteral(".."), QStringLiteral("."));
    while (result.startsWith('.'))
        result.remove(0, 1);
    while (result.endsWith('.'))
        result.chop(1);
    return result;
}

QString VariableManager::scopedKey(const QString& scope, const QString& key)
{
    const QString normalizedScope = normalizeKey(scope);
    const QString normalizedKey = normalizeKey(key);
    if (normalizedScope.isEmpty())
        return normalizedKey;
    if (normalizedKey.isEmpty() || normalizedKey == normalizedScope)
        return normalizedScope;
    if (normalizedKey.startsWith(normalizedScope) &&
        normalizedKey.at(normalizedScope.size()) == '.')
        return normalizedKey;
    return normalizedScope + '.' + normalizedKey;
}

bool VariableManager::isValidKey(const QString& key)
{
    return !normalizeKey(key).isEmpty();
}

bool VariableManager::isSameOrDescendant(const QString& candidate,
                                         const QString& root)
{
    return candidate == root || candidate.startsWith(root + '.');
}

void VariableManager::addItemModel(QStandardItemModel* model)
{
    if (!model)
        return;
    model->setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Value")});
    QWriteLocker locker(&m_modelLock);
    for (const QPointer<QStandardItemModel>& existing : std::as_const(m_itemModels)) {
        if (existing == model)
            return;
    }
    m_itemModels.append(QPointer<QStandardItemModel>(model));
}

QVariant VariableManager::normalizeInputValue(const QVariant& value) const
{
    if (!value.isValid() || value.metaType().id() != QMetaType::QString)
        return value;

    static const QRegularExpression comma(QStringLiteral("\\s*,\\s*"));
    QString text = value.toString().trimmed();
    if (!text.contains(',')) return value;
    if (text.isEmpty())
        return value;
    if (text.startsWith('(') && text.endsWith(')') && text.size() > 2)
        text = text.mid(1, text.size() - 2);

    const QStringList parts = text.split(comma,
                                         Qt::SkipEmptyParts);
    QVector<double> numbers;
    numbers.reserve(parts.size());
    for (const QString& part : parts) {
        bool ok = false;
        const double number = part.toDouble(&ok);
        if (!ok)
            return value;
        numbers.append(number);
    }
    if (numbers.size() == 2)
        return QPointF(numbers[0], numbers[1]);
    if (numbers.size() == 3)
        return QVariant::fromValue(QVector3D(numbers[0], numbers[1], numbers[2]));
    return value;
}

VariableManager::Persistence VariableManager::lifetimeLocked(const QString& key) const
{
    return m_runtimeKeys.contains(key) ? Persistence::Runtime : Persistence::Persistent;
}

bool VariableManager::assignLocked(const QString& key, const QVariant& value, Persistence persistence)
{
    const auto current = m_data.constFind(key);
    const bool existed = current != m_data.cend();
    const bool wasPersistent = existed && !m_runtimeKeys.contains(key);
    const bool persistent = persistence == Persistence::Persistent;
    if (existed && persistent == wasPersistent &&
        current->metaType() == value.metaType() && *current == value)
        return false;

    m_data.insert(key, value);
    m_revisions.insert(key, ++m_revision);
    if (persistent)
        m_runtimeKeys.remove(key);
    else
        m_runtimeKeys.insert(key);
    return persistent;
}

void VariableManager::writeOne(const QString& absoluteKey, const QVariant& value,
                               Persistence persistence, bool notify,
                               bool addedSignal, bool normalize)
{
    const QString key = normalizeKey(absoluteKey);
    if (key.isEmpty())
        return;
    const QVariant normalizedValue = normalize ? normalizeInputValue(value) : value;
    bool changed = false;
    {
        QWriteLocker locker(&m_dataLock);
        changed = assignLocked(key, normalizedValue, persistence);
    }
    if (changed) markDirty();
    if (!notify)
        return;
    if (addedSignal)
        emit varAdded(key, normalizedValue);
    else
        emit varUpdated(key, normalizedValue);
}

bool VariableManager::compareExchangeScoped(const QString& scope, const QString& name,
                                            const QVariant& expected, const QVariant& desired)
{
    const QString key = scopedKey(scope, name);
    if (normalizeKey(name).isEmpty()) return false;
    const QVariant replacement = normalizeInputValue(desired);
    bool dirty;
    {
        QWriteLocker locker(&m_dataLock);
        const auto current = m_data.constFind(key);
        if (current == m_data.cend()) return false;
        bool aNumeric = false, bNumeric = false;
        const double a = current->toDouble(&aNumeric), b = expected.toDouble(&bNumeric);
        if (aNumeric && bNumeric ? a != b : *current != expected) return false;
        dirty = assignLocked(key, replacement, Persistence::Runtime);
    }
    if (dirty) markDirty();
    emit varUpdated(key, replacement);
    return true;
}

VariableManager::VersionedValue VariableManager::readVersioned(const QString& scope, const QString& key) const
{
    const auto absolute = scopedKey(scope, key);
    QReadLocker lock(&m_dataLock);
    return {m_data.value(absolute), m_revisions.value(absolute)};
}

bool VariableManager::writeIfRevision(const QString& scope, const QString& name, quint64 expected,
                                      const QVariant& value, Persistence newKeyPersistence, bool normalize)
{
    if (normalizeKey(name).isEmpty()) return false;
    const auto key = scopedKey(scope, name);
    const auto replacement = normalize ? normalizeInputValue(value) : value;
    bool dirty;
    {
        QWriteLocker lock(&m_dataLock);
        if (m_revisions.value(key) != expected) return false;
        auto lifetime = newKeyPersistence;
        if (m_data.contains(key))
            lifetime = lifetimeLocked(key);
        dirty = assignLocked(key, replacement, lifetime);
    }
    if (dirty) markDirty();
    emit varUpdated(key, replacement);
    return true;
}

bool VariableManager::removeIfRevision(const QString& absoluteKey, quint64 expected)
{
    const auto key = normalizeKey(absoluteKey);
    bool dirty;
    {
        QWriteLocker lock(&m_dataLock);
        if (!expected || m_revisions.value(key) != expected) return false;
        m_revisions.remove(key);
        m_data.remove(key);
        dirty = !m_runtimeKeys.remove(key);
    }
    if (dirty) markDirty();
    emit varsRemoved({key});
    emit varRemoved(key);
    return true;
}

bool VariableManager::addNumberScoped(const QString& scope, const QString& name, double delta)
{
    constexpr double maxExactInteger = 9007199254740991.0;
    if (!std::isfinite(delta) || std::abs(delta) > maxExactInteger || normalizeKey(name).isEmpty()) return false;
    const auto key = scopedKey(scope, name);
    double value;
    bool dirty;
    {
        QWriteLocker lock(&m_dataLock);
        const auto current = m_data.constFind(key);
        if (current == m_data.cend() || current->metaType().id() == QMetaType::Bool) return false;
        bool ok;
        const double number = current->toDouble(&ok);
        value = number + delta;
        if (!ok || !std::isfinite(value) || std::abs(number) > maxExactInteger ||
            std::abs(value) > maxExactInteger || (delta != 0 && value == number)) return false;
        dirty = assignLocked(key, value, lifetimeLocked(key));
    }
    if (dirty) markDirty();
    emit varUpdated(key, value);
    return true;
}

void VariableManager::addVar(const QString& key, const QVariant& value)
{
    writeOne(key, value, Persistence::Persistent, true, true);
}

void VariableManager::addVarSilent(const QString& key, const QVariant& value)
{
    writeOne(key, value, Persistence::Persistent, false, true);
}

void VariableManager::updateVar(const QString& key, const QVariant& value)
{
    writeOne(key, value, Persistence::Persistent, true, false);
}

void VariableManager::updateVarSilent(const QString& key, const QVariant& value)
{
    writeOne(key, value, Persistence::Persistent, false, false);
}

void VariableManager::updateVarAbsolute(const QString& key, const QVariant& value)
{
    updateVar(key, value);
}

void VariableManager::updateVarScoped(const QString& scope, const QString& key,
                                      const QVariant& value,
                                      Persistence persistence)
{
    writeOne(scopedKey(scope, key), value, persistence, true, false);
}

void VariableManager::updateTypedVarScoped(const QString& scope, const QString& key,
                                            const QVariant& value, Persistence persistence)
{
    writeOne(scopedKey(scope, key), value, persistence, true, false, false);
}

void VariableManager::updateVarScopedSilent(const QString& scope, const QString& key,
                                            const QVariant& value,
                                            Persistence persistence)
{
    writeOne(scopedKey(scope, key), value, persistence, false, false);
}

void VariableManager::updateBatchAbsolute(const QHash<QString, QVariant>& values,
                                          Persistence persistence, bool notify)
{
    writeBatch(values, persistence, notify, true);
}
bool VariableManager::writeBatch(const QHash<QString, QVariant>& values, Persistence persistence,
                                 bool notify, bool normalize, const QHash<QString, quint64>* revisions)
{
    QHash<QString, QVariant> normalized;
    normalized.reserve(values.size());
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        const QString key = normalizeKey(it.key());
        if (isValidKey(key))
            normalized.insert(key, normalize ? normalizeInputValue(it.value()) : it.value());
    }
    if (normalized.isEmpty()) return false;

    bool changed = false;
    {
        QWriteLocker locker(&m_dataLock);
        if (revisions) {
            for (auto it = normalized.cbegin(); it != normalized.cend(); ++it) {
                const auto expected = revisions->constFind(it.key());
                if (expected == revisions->cend() || m_revisions.value(it.key()) != *expected) return false;
            }
        }
        for (auto it = normalized.cbegin(); it != normalized.cend(); ++it) {
            const auto lifetime = revisions && m_data.contains(it.key()) ? lifetimeLocked(it.key()) : persistence;
            changed |= assignLocked(it.key(), it.value(), lifetime);
        }
    }
    if (changed) markDirty();
    if (notify) emit varsUpdated(normalized);
    return true;
}

bool VariableManager::writeBatchIfRevisions(const QString& scope, const QHash<QString, QVariant>& values,
                                           const QHash<QString, quint64>& expected, Persistence newKeyPersistence)
{
    if (expected.size() != values.size()) return false;
    QHash<QString, QVariant> qualified;
    QHash<QString, quint64> revisions;
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        if (!expected.contains(it.key()) || normalizeKey(it.key()).isEmpty()) return false;
        const auto key = scopedKey(scope, it.key());
        if (qualified.contains(key)) return false;
        qualified.insert(key, it.value());
        revisions.insert(key, expected.value(it.key()));
    }
    return writeBatch(qualified, newKeyPersistence, true, false, &revisions);
}

void VariableManager::updateTypedBatchScoped(const QString& scope,
                                             const QHash<QString, QVariant>& values,
                                             Persistence persistence)
{
    QHash<QString, QVariant> qualified;
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        qualified.insert(scopedKey(scope, it.key()), it.value());
    writeBatch(qualified, persistence, true, false);
}

void VariableManager::updateBatchScoped(const QString& scope,
                                        const QHash<QString, QVariant>& values,
                                        Persistence persistence, bool notify)
{
    QHash<QString, QVariant> qualified;
    qualified.reserve(values.size());
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        qualified.insert(scopedKey(scope, it.key()), it.value());
    updateBatchAbsolute(qualified, persistence, notify);
}

QVariant VariableManager::getVar(const QString& absoluteKey,
                                 QVariant defaultValue) const
{
    return getQualifiedVar(normalizeKey(absoluteKey), defaultValue);
}

QVariant VariableManager::getQualifiedVar(const QString& key, const QVariant& defaultValue) const
{
    if (key.isEmpty()) return defaultValue;
    {
        QReadLocker locker(&m_dataLock);
        const auto it = m_data.constFind(key);
        if (it != m_data.cend())
            return it.value();
    }
    const QVariant objectValue = getObjectInfoValue(key);
    return objectValue.isValid() ? objectValue : defaultValue;
}

QVariant VariableManager::getVarScoped(const QString& scope, const QString& key,
                                       QVariant defaultValue) const
{
    return getQualifiedVar(scopedKey(scope, key), defaultValue);
}

void VariableManager::removeVar(const QString& absoluteKey)
{
    const QString root = normalizeKey(absoluteKey);
    if (!isValidKey(root))
        return;
    QStringList removed;
    bool persistentRemoved = false;
    {
        QWriteLocker locker(&m_dataLock);
        for (auto it = m_data.begin(); it != m_data.end();) {
            if (isSameOrDescendant(it.key(), root)) {
                persistentRemoved = persistentRemoved || !m_runtimeKeys.contains(it.key());
                removed.append(it.key());
                m_runtimeKeys.remove(it.key());
                m_revisions.remove(it.key());
                it = m_data.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (removed.isEmpty())
        return;
    if (persistentRemoved) markDirty();
    emit varsRemoved(removed);
    for (const QString& key : std::as_const(removed))
        emit varRemoved(key);
}

void VariableManager::removeVarScoped(const QString& scope, const QString& key)
{
    removeVar(scopedKey(scope, key));
}

bool VariableManager::containsSubKey(const QString& absoluteKey) const
{
    const QString root = normalizeKey(absoluteKey);
    if (!isValidKey(root))
        return false;
    QReadLocker locker(&m_dataLock);
    for (auto it = m_data.cbegin(); it != m_data.cend(); ++it) {
        if (isSameOrDescendant(it.key(), root))
            return true;
    }
    return false;
}

bool VariableManager::containsSubKeyScoped(const QString& scope,
                                           const QString& key) const
{
    return containsSubKey(scopedKey(scope, key));
}

bool VariableManager::containsFullKey(const QString& absoluteKey) const
{
    const QString key = normalizeKey(absoluteKey);
    QReadLocker locker(&m_dataLock);
    return m_data.contains(key);
}

bool VariableManager::containsFullKeyScoped(const QString& scope,
                                            const QString& key) const
{
    return containsFullKey(scopedKey(scope, key));
}

void VariableManager::updateObjectSnapshot(const QString& scope,
                                           const QString& listName,
                                           const QVector<ObjectInfo>& objects)
{
    const QString key = scopedKey(scope, listName);
    if (!isValidKey(key))
        return;
    QWriteLocker locker(&m_objectLock);
    m_objectSnapshots.insert(key, objects);
}

void VariableManager::removeObjectSnapshot(const QString& scope,
                                           const QString& listName)
{
    QWriteLocker locker(&m_objectLock);
    m_objectSnapshots.remove(scopedKey(scope, listName));
}

QVariant VariableManager::getObjectInfoValue(const QString& absoluteKey) const
{
    QReadLocker locker(&m_objectLock);
    QString matchedList;
    for (auto it = m_objectSnapshots.cbegin(); it != m_objectSnapshots.cend(); ++it) {
        if (isSameOrDescendant(absoluteKey, it.key()) &&
            it.key().size() > matchedList.size())
            matchedList = it.key();
    }
    if (matchedList.isEmpty())
        return QVariant();

    const auto snapshotIt = m_objectSnapshots.constFind(matchedList);
    if (snapshotIt == m_objectSnapshots.cend())
        return QVariant();
    const QVector<ObjectInfo>& objects = snapshotIt.value();
    QString suffix = absoluteKey.mid(matchedList.size());
    if (suffix.startsWith('.'))
        suffix.remove(0, 1);
    if (suffix.isEmpty())
        return QVariant();

    const QStringList parts = suffix.split('.');
    bool ok = false;
    const int index = parts[0].toInt(&ok);
    if (!ok || index < 0 || index >= objects.size())
        return QVariant();
    const ObjectInfo& object = objects[index];
    if (parts.size() == 1)
        return QPointF(object.center.x(), object.center.y());

    const QString property = parts[1];
    if (property.compare(QStringLiteral("X"), Qt::CaseInsensitive) == 0) return object.center.x();
    if (property.compare(QStringLiteral("Y"), Qt::CaseInsensitive) == 0) return object.center.y();
    if (property.compare(QStringLiteral("Z"), Qt::CaseInsensitive) == 0) return object.center.z();
    if (property.compare(QStringLiteral("W"), Qt::CaseInsensitive) == 0) return object.width;
    if (property.compare(QStringLiteral("L"), Qt::CaseInsensitive) == 0) return object.height;
    if (property.compare(QStringLiteral("A"), Qt::CaseInsensitive) == 0) return object.angle;
    if (property.compare(QStringLiteral("UID"), Qt::CaseInsensitive) == 0) return object.uid;
    if (property.compare(QStringLiteral("Type"), Qt::CaseInsensitive) == 0) return object.type;
    if (property.compare(QStringLiteral("IsPicked"), Qt::CaseInsensitive) == 0) return object.isPicked;
    if (property.compare(QStringLiteral("ClaimOwner"), Qt::CaseInsensitive) == 0) return object.claimOwner;
    if (property.compare(QStringLiteral("ClaimExpiresAt"), Qt::CaseInsensitive) == 0) return object.claimExpiresAtMs;
    if (property.compare(QStringLiteral("IsClaimed"), Qt::CaseInsensitive) == 0) return !object.claimOwner.isEmpty();
    if (property.compare(QStringLiteral("Offset"), Qt::CaseInsensitive) == 0) return object.offset;
    if (property.compare(QStringLiteral("State"), Qt::CaseInsensitive) == 0) {
        if (object.isPicked) return QStringLiteral("PICKED");
        if (!object.claimOwner.isEmpty()) return QStringLiteral("CLAIMED");
        if (object.missedFrames > 0) return QStringLiteral("LOST");
        return object.confirmed ? QStringLiteral("CONFIRMED") : QStringLiteral("TENTATIVE");
    }
    if (property.compare(QStringLiteral("Confirmed"), Qt::CaseInsensitive) == 0) return object.confirmed;
    if (property.compare(QStringLiteral("HitCount"), Qt::CaseInsensitive) == 0) return object.hitCount;
    if (property.compare(QStringLiteral("MissedFrames"), Qt::CaseInsensitive) == 0) return object.missedFrames;
    if (property.compare(QStringLiteral("LastSeenAt"), Qt::CaseInsensitive) == 0) return object.lastSeenAtMs;
    return QVariant();
}

QHash<QString, QVariant> VariableManager::snapshot(bool includeRuntime) const
{
    QReadLocker locker(&m_dataLock);
    if (includeRuntime)
        return m_data;
    QHash<QString, QVariant> result;
    result.reserve(m_data.size() - m_runtimeKeys.size());
    for (auto it = m_data.cbegin(); it != m_data.cend(); ++it) {
        if (!m_runtimeKeys.contains(it.key()))
            result.insert(it.key(), it.value());
    }
    return result;
}

QStringList VariableManager::keys(const QString& scope, bool includeRuntime) const
{
    const QString root = normalizeKey(scope);
    const QHash<QString, QVariant> values = snapshot(includeRuntime);
    QStringList result;
    result.reserve(values.size());
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        if (root.isEmpty() || isSameOrDescendant(it.key(), root))
            result.append(it.key());
    }
    result.sort();
    return result;
}

void VariableManager::scheduleSave(int delayMs)
{
    const int safeDelay = qMax(0, delayMs);
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(this, [this, safeDelay]() {
            m_saveTimer->start(safeDelay);
        }, Qt::QueuedConnection);
        return;
    }
    m_saveTimer->start(safeDelay);
}

void VariableManager::markDirty() { emit SaveStateChanged("unsaved", QString()); }

void VariableManager::saveToQSettings() { saveNow(); }
QVariant VariableManager::savedVarScoped(const QString& scope,const QString& key)
{
    if(QThread::currentThread()!=thread())return {};
    const auto full=scopedKey(scope,key);
    return decodeTypedValue(m_settings.value(full),m_settings.value(kTypePrefix+full).toString());
}

bool VariableManager::saveNow(QString* error)
{
    if (QThread::currentThread() != thread()) {
        bool result=false;QString message;
        QMetaObject::invokeMethod(this,[&]{result=saveNow(&message);},Qt::BlockingQueuedConnection);
        if(error)*error=message;return result;
    }
    auto fail=[&](const QString& message){if(error)*error=message;emit SaveFailed(message);emit SaveStateChanged("error",message);return false;};
    if(m_restoring)return fail("Workspace reload is in progress");
    if(!m_loadError.isEmpty())return fail(m_loadError);
    m_saveTimer->stop();
    emit SaveStateChanged("saving",QString());
    const auto values=snapshot(false);
    QMap<QString,QVariant> encodedValues;
    // Retain legacy non-variable sections until their owners have migrated them.
    const auto previousKeys=m_settings.value(kManifestKey).toStringList();
    for(const auto& key:m_settings.allKeys())
        if(!key.startsWith("__")&&!previousKeys.contains(key)&&!values.contains(key))encodedValues[key]=m_settings.value(key);
    QStringList savedKeys;
    for(auto it=values.begin();it!=values.end();++it) {
        QVariant encoded;QString tag;
        if(!encodeForSettings(it.value(),encoded,tag))return fail("Unsupported persistent type: "+it.key());
        encodedValues[it.key()]=encoded;encodedValues[kTypePrefix+it.key()]=tag;savedKeys.append(it.key());
    }
    savedKeys.sort();encodedValues[kManifestKey]=savedKeys;
    QByteArray bytes;QString message;
    if(!StorageFiles::encodeIni(encodedValues,&bytes,&message)||
       !StorageFiles::commit(m_settings.fileName(),bytes,m_diskDigest,&message))return fail(message);
    m_diskDigest=StorageFiles::digest(bytes);m_settings.sync();
    emit SaveStateChanged(snapshot(false)==values?"saved":"unsaved",QDateTime::currentDateTime().toString(Qt::ISODate));
    return true;
}

QJsonObject VariableManager::automationDraft(const QString& scope)
{
    if(containsFullKeyScoped(scope,"Automation.Draft"))
        return QJsonDocument::fromJson(getVarScoped(scope,"Automation.Draft").toByteArray()).object();
    QSettings legacy;
    const auto bytes=legacy.value("Automation/"+scope+"/draft").toByteArray();
    const auto draft=QJsonDocument::fromJson(bytes).object();
    if(!draft.isEmpty())setAutomationDraft(scope,draft);
    return draft;
}
void VariableManager::setAutomationDraft(const QString& scope,const QJsonObject& draft)
{
    updateTypedVarScoped(scope,"Automation.Draft",QJsonDocument(draft).toJson(QJsonDocument::Compact));
    scheduleSave();
}

bool VariableManager::readVersion(const QString& path, QByteArray* content,
                                  QHash<QString, QVariant>* values, QString* error)
{
    QByteArray bytes;if(!StorageFiles::read(path,&bytes,error))return false;
    if(bytes.isEmpty()){if(error)*error="Workspace backup is missing or empty";return false;}
    const auto expected=QFileInfo(path).completeBaseName().section('-',-1).toLatin1();
    if(expected.size()!=64||StorageFiles::digest(bytes)!=expected){if(error)*error="Workspace backup checksum mismatch";return false;}
    // Parse the exact verified bytes, not a second read of a mutable backup path.
    QTemporaryDir snapshot;
    if (!snapshot.isValid()) { if (error) *error = "Cannot create temporary restore snapshot"; return false; }
    const auto snapshotPath = snapshot.filePath("version.ini");
    if (!StorageFiles::atomic(snapshotPath, bytes, error)) return false;
    QSettings candidate(snapshotPath, QSettings::IniFormat);
    const auto keys=candidate.value(kManifestKey).toStringList();
    if(!candidate.contains(kManifestKey)||candidate.status()!=QSettings::NoError){if(error)*error="Invalid workspace backup";return false;}
    QHash<QString,QVariant> loaded;
    for(const auto& key:keys) {
        if(!isValidKey(key)||!candidate.contains(key)){if(error)*error="Invalid workspace key";return false;}
        loaded[key]=decodeTypedValue(candidate.value(key),candidate.value(kTypePrefix+key).toString());
    }
    *content = bytes;
    *values = loaded;
    return true;
}

bool VariableManager::validateVersion(const QString& path, QString* error)
{
    QByteArray bytes;
    QHash<QString, QVariant> loaded;
    return readVersion(path, &bytes, &loaded, error);
}

bool VariableManager::restoreVersion(const QString& path,QString* error)
{
    if(QThread::currentThread()!=thread()){if(error)*error="Restore must run on the workspace thread";return false;}
    QByteArray bytes;
    QHash<QString, QVariant> loaded;
    if (!readVersion(path, &bytes, &loaded, error)) return false;
    if(!StorageFiles::commit(m_settings.fileName(),bytes,m_diskDigest,error))return false;
    m_restoring=true;m_saveTimer->stop();
    emit WorkspaceAboutToReload();
    QStringList old;
    {
        QWriteLocker lock(&m_dataLock);
        old = m_data.keys();
        m_data = loaded;
        m_runtimeKeys.clear();
        m_revisions.clear();
        for (auto it = loaded.cbegin(); it != loaded.cend(); ++it)
            m_revisions.insert(it.key(), ++m_revision);
    }
    {QWriteLocker lock(&m_objectLock);m_objectSnapshots.clear();}
    m_loadError.clear();m_loaded=true;m_diskDigest=StorageFiles::digest(bytes);m_settings.sync();
    m_saveTimer->stop();m_restoring=false;
    emit varsRemoved(old);emit varsUpdated(loaded);emit WorkspaceReloaded();
    emit SaveStateChanged(snapshot(false)==loaded?"saved":"unsaved",QString());return true;
}

void VariableManager::loadFromQSettings()
{
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(this, &VariableManager::loadFromQSettings,
                                  Qt::BlockingQueuedConnection);
        return;
    }
    if (m_loaded)
        return;
    m_loaded = true;
    m_settings.allKeys();
    if(!m_loadError.isEmpty() || m_settings.status()!=QSettings::NoError) {
        if(m_loadError.isEmpty())m_loadError="Workspace could not be read; restore a backup before saving";
        emit SaveFailed(m_loadError);emit SaveStateChanged("error",m_loadError);return;
    }

    QStringList storedKeys = m_settings.value(kManifestKey).toStringList();
    if (!m_settings.contains(kManifestKey)) {
        for (const QString& key : m_settings.allKeys()) {
            const auto group=key.section('/',0,0);
            if (!key.startsWith(QStringLiteral("__")) && !QStringList{"General","Device","Camera","Editor","Advanced","Authority"}.contains(group))
                storedKeys.append(key);
        }
    }

    QHash<QString, QVariant> loaded;
    for (const QString& rawKey : std::as_const(storedKeys)) {
        const QString key = normalizeKey(rawKey);
        if (!isValidKey(key))
            continue;
        const QVariant rawValue = m_settings.value(rawKey);
        const QString typeTag = m_settings.value(kTypePrefix + rawKey).toString();
        const auto decoded = decodeTypedValue(rawValue, typeTag);
        loaded.insert(key, typeTag.isEmpty() ? normalizeInputValue(decoded) : decoded);
    }
    {
        QWriteLocker locker(&m_dataLock);
        for (auto it = loaded.cbegin(); it != loaded.cend(); ++it) {
            assignLocked(it.key(), it.value(), Persistence::Persistent);
        }
    }
    for (auto it = loaded.cbegin(); it != loaded.cend(); ++it)
        emit varAdded(it.key(), it.value());
}

QSettings* VariableManager::getSettings()
{
    return &m_settings;
}

void VariableManager::UpdateVarToModel(QString key, QVariant value)
{
    QList<QPointer<QStandardItemModel>> models;
    {
        QReadLocker locker(&m_modelLock);
        models = m_itemModels;
    }
    bool hasNull = false;
    for (const QPointer<QStandardItemModel>& model : std::as_const(models)) {
        if (!model) {
            hasNull = true;
            continue;
        }
        UnityTool::UpdateVarToModel(model->invisibleRootItem(), key, value);
    }
    if (hasNull) {
        QWriteLocker locker(&m_modelLock);
        m_itemModels.erase(std::remove_if(m_itemModels.begin(), m_itemModels.end(),
            [](const QPointer<QStandardItemModel>& model) { return model.isNull(); }),
            m_itemModels.end());
    }
}

void VariableManager::UpdateVarsToModels(QHash<QString, QVariant> values)
{
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        UpdateVarToModel(it.key(), it.value());
}

QJsonObject VariableManager::exportPortableScope(const QString& scope, QString* error) const
{
    if (error) error->clear();
    QJsonObject result;
    const QString prefix = normalizeKey(scope) + '.';
    const auto data = snapshot(false);
    for (auto it = data.cbegin(); it != data.cend(); ++it) {
        if (!it.key().startsWith(prefix)) continue;
        QVariant raw; QString type;
        if (!encodeForSettings(it.value(), raw, type)) {
            if (error) *error = "Unsupported persistent value: " + it.key();
            return {};
        }
        QJsonValue encoded;
        if (type == "QByteArray") encoded = QString::fromLatin1(raw.toByteArray().toBase64());
        else if (type == "QStringList") encoded = QJsonArray::fromStringList(raw.toStringList());
        else if (type == "QDate") encoded = raw.toDate().toString(Qt::ISODate);
        else if (type == "QTime") encoded = raw.toTime().toString(Qt::ISODateWithMs);
        else if (type == "QDateTime") encoded = raw.toDateTime().toString(Qt::ISODateWithMs);
        else if (type == "bool") encoded = raw.toBool();
        else if (type == "double") encoded = QString::number(raw.toDouble(), 'g', 17);
        else encoded = raw.toString(); // Preserve integer width and floating-point precision.
        result[it.key().mid(prefix.size())] = QJsonObject{{"type", type}, {"value", encoded}};
    }
    return result;
}

bool VariableManager::decodePortableScope(const QJsonObject& object,
    QHash<QString, QVariant>* values, QString* error)
{
    if (error) error->clear();
    auto fail = [&](const QString& message) { if (error) *error = message; return false; };
    if (!values || object.size() > 10000) return fail("Too many cell variables");
    QHash<QString, QVariant> decoded;
    const QStringList types = {"bool", "int", "uint", "qlonglong", "qulonglong", "double", "QString",
        "QByteArray", "QStringList", "QDate", "QTime", "QDateTime", "QVector3D", "QPointF",
        "QRectF", "QPolygonF", "QTransform", "QMatrix", "QVariantMap", "QVariantList", "QUrl"};
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key().isEmpty() || it.key() != normalizeKey(it.key()) || it.key().size() > 1024 ||
            it.key().contains('/') || it.key().contains('\\') || !it.value().isObject())
            return fail("Invalid cell variable key");
        const auto entry = it.value().toObject();
        const QString type = entry["type"].toString();
        const auto raw = entry["value"];
        if (!types.contains(type)) return fail("Unsupported cell variable type: " + type);
        QVariant value;
        if (type == "bool") { if (!raw.isBool()) return fail("Invalid boolean"); value = raw.toBool(); }
        else if (type == "QStringList") {
            if (!raw.isArray()) return fail("Invalid string list");
            QStringList list;
            for (const auto& item : raw.toArray()) { if (!item.isString()) return fail("Invalid string list"); list.append(item.toString()); }
            value = list;
        } else {
            if (!raw.isString()) return fail("Invalid typed cell value");
            const QString text = raw.toString();
            if (type == "QByteArray") {
                auto binary = QByteArray::fromBase64Encoding(text.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
                if (!binary) return fail("Invalid binary cell value");
                value = binary.decoded;
            } else if (type == "QDate") value = QDate::fromString(text, Qt::ISODate);
            else if (type == "QTime") value = QTime::fromString(text, Qt::ISODateWithMs);
            else if (type == "QDateTime") value = QDateTime::fromString(text, Qt::ISODateWithMs);
            else if (type == "QString") value = text;
            else if (type == "int" || type == "uint" || type == "qlonglong" || type == "qulonglong" || type == "double") {
                value = text;
                if (!value.convert(QMetaType::fromName(type.toLatin1()))) return fail("Invalid numeric cell value");
                if (type == "double" && !qIsFinite(value.toDouble())) return fail("Non-finite cell number");
            } else {
                if (type == "QVector3D" || type == "QPointF" || type == "QRectF" || type == "QTransform" || type == "QMatrix") {
                    const auto numbers = text.split(',');
                    const int count = type == "QVector3D" ? 3 : type == "QPointF" ? 2 : type == "QRectF" ? 4 : 6;
                    if (numbers.size() != count && !(type == "QTransform" && numbers.size() == 9)) return fail("Invalid geometry size");
                    for (const auto& number : numbers) { bool ok = false; const double n = number.toDouble(&ok); if (!ok || !qIsFinite(n)) return fail("Invalid geometry number"); }
                }
                if (type == "QPolygonF") {
                    const auto doc = QJsonDocument::fromJson(text.toUtf8());
                    if (!doc.isArray() || doc.array().size() > 100000) return fail("Invalid polygon");
                    for (const auto& point : doc.array()) {
                        const auto pair = point.toArray();
                        if (pair.size() != 2 || !pair[0].isDouble() || !pair[1].isDouble()) return fail("Invalid polygon point");
                    }
                }
                value = decodeTypedValue(text, type);
                if (QString::fromLatin1(value.metaType().name()) != type) return fail("Invalid structured cell value");
            }
            if ((type == "QDate" && !value.toDate().isValid()) || (type == "QTime" && !value.toTime().isValid()) ||
                (type == "QDateTime" && !value.toDateTime().isValid())) return fail("Invalid calendar value");
        }
        if (!value.isValid()) return fail("Invalid cell value");
        decoded.insert(it.key(), value);
    }
    *values = decoded;
    return true;
}
