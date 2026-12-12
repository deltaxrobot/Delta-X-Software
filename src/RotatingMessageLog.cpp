#include "RotatingMessageLog.h"

#include <QFile>
#include <QLockFile>
#include <QSaveFile>
#include <utility>

namespace {
const char* level(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg: return "Debug: ";
    case QtInfoMsg: return "Info: ";
    case QtWarningMsg: return "Warning: ";
    case QtCriticalMsg: return "Critical: ";
    case QtFatalMsg: return "Fatal: ";
    }
    return "";
}

QByteArray record(QtMsgType type, const QString& message)
{
    QByteArray bytes(level(type));
    // Bound the conversion as well as the file write for a single huge message.
    bytes += QStringView(message).left(qMin<qsizetype>(message.size(), RotatingMessageLog::FileBytes)).toUtf8();
    if (bytes.size() >= RotatingMessageLog::FileBytes) {
        const QByteArray suffix("... [truncated]");
        auto cut = RotatingMessageLog::FileBytes - suffix.size() - 1;
        while ((static_cast<unsigned char>(bytes.at(cut)) & 0xc0) == 0x80)
            --cut;
        bytes.truncate(cut);
        bytes += suffix;
    }
    return bytes + '\n';
}
} // namespace

RotatingMessageLog::RotatingMessageLog(QString path) : m_path(std::move(path)) {}

bool RotatingMessageLog::append(QtMsgType type, const QString& message)
{
    QMutexLocker guard(&m_mutex);
    QLockFile lock(m_path + ".lock");
    if (!lock.tryLock(0))
        return false;

    QFile file(m_path);
    if (!file.open(QIODevice::ReadWrite))
        return false;
    const QByteArray line = record(type, message);
    const auto size = file.size();
    if (size > FileBytes - line.size()) {
        // A log from an older release may be much larger. Keep its newest bytes.
        const auto keep = qMin(size, FileBytes);
        if (!file.seek(size - keep))
            return false;
        const auto tail = file.read(keep);
        QSaveFile archive(m_path + ".1");
        if (tail.size() != keep || !archive.open(QIODevice::WriteOnly) ||
            archive.write(tail) != keep || !archive.commit() || !file.resize(0))
            return false;
    }
    return file.seek(file.size()) && file.write(line) == line.size() && file.flush();
}
