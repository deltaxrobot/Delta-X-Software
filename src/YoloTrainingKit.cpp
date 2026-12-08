#include "YoloTrainingKit.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QFile>
#include <QTemporaryDir>

namespace YoloTrainingKit {
namespace {
const QString exclusionsFile = QStringLiteral("excluded-images.json");
const QString trashFile = QStringLiteral("trashed-images.json");

QString readImageList(const QString& path, QSet<QString>& names)
{
    QFile file(path);
    names.clear();
    if (!file.exists()) return {};
    if (!file.open(QIODevice::ReadOnly)) return file.errorString();
    const auto doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isArray()) return QObject::tr("Invalid image list in %1.").arg(file.fileName());
    for (const auto& value : doc.array()) {
        if (!value.isString()) return QObject::tr("Invalid filename in %1.").arg(file.fileName());
        names.insert(value.toString());
    }
    return {};
}

QString writeImageList(const QString& path, const QSet<QString>& names)
{
    auto sorted = names.values();
    sorted.sort();
    const auto data = QJsonDocument(QJsonArray::fromStringList(sorted)).toJson();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        return file.errorString();
    return {};
}

}

QString readExclusions(const QString& dataset, QSet<QString>& names)
{
    return readImageList(QDir(dataset).filePath(exclusionsFile), names);
}

QString writeExclusions(const QString& dataset, const QSet<QString>& names)
{
    return writeImageList(QDir(dataset).filePath(exclusionsFile), names);
}

QString readTrash(const QString& dataset, QSet<QString>& names)
{
    return readImageList(QDir(dataset).filePath(trashFile), names);
}

QString writeTrash(const QString& dataset, const QSet<QString>& names)
{
    return writeImageList(QDir(dataset).filePath(trashFile), names);
}

Result exportTo(const QString& dataset, const QString& destination, const std::atomic_bool& cancel)
{
    const auto tr = [](const char* text) { return QCoreApplication::translate("YoloTrainingKit", text); };
    Result result;
    const QDir source(dataset);
    QDir parent(destination);
    QTemporaryDir staging(parent.filePath(".dx-training-XXXXXX"));
    if (!staging.isValid()) {
        result.error = tr("Cannot create the training kit in this folder.");
        return result;
    }
    const QDir kit(staging.path());
    const auto copy = [&](const QString& path, const QString& relative) {
        QFile file(path);
        if (file.copy(kit.filePath(relative)))
            return true;
        result.error = tr("Could not copy %1. %2").arg(relative, file.errorString());
        return false;
    };
    if (!kit.mkdir("images") || !kit.mkdir("labels")) {
        result.error = tr("Cannot create the image and label folders.");
        return result;
    }
    if (!copy(source.filePath("classes.txt"), "classes.txt"))
        return result;
    const QDir images(source.filePath("images"));
    const QDir labels(source.filePath("labels"));
    QSet<QString> excluded;
    result.error = readExclusions(dataset, excluded);
    if (!result.error.isEmpty()) return result;
    QSet<QString> trashed;
    result.error = readTrash(dataset, trashed);
    if (!result.error.isEmpty()) return result;
    excluded.unite(trashed);
    int positives = 0;
    for (const auto& image : images.entryInfoList({"*.png", "*.jpg", "*.jpeg"}, QDir::Files | QDir::NoSymLinks)) {
        if (cancel.load())
            return result;
        if (excluded.contains(image.fileName())) continue;
        const QString labelName = image.completeBaseName() + ".txt";
        const QFileInfo label(labels.filePath(labelName));
        if (!label.exists()) {
            ++result.unreviewed;
            continue;
        }
        if (!copy(image.absoluteFilePath(), "images/" + image.fileName()) ||
            !copy(label.absoluteFilePath(), "labels/" + labelName))
            return result;
        ++result.reviewed;
        if (label.size() > 0)
            ++positives;
    }
    if (positives < 2) {
        result.error = tr("Mark the head and tail of an object in at least two different images before exporting.");
        return result;
    }
    for (const auto& file : {QStringLiteral("train_pose.py"), QStringLiteral("requirements.txt"),
                             QStringLiteral("README.md")}) {
        if (!copy(":/yolo-training/" + file, file))
            return result;
    }
    if (cancel.load())
        return result;
    const QString name = source.dirName() + "-training-" +
        QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz");
    if (!parent.rename(staging.path(), parent.filePath(name))) {
        result.error = tr("Could not finish the export in the selected folder.");
        return result;
    }
    staging.setAutoRemove(false);
    result.directory = parent.absoluteFilePath(name);
    return result;
}
}
