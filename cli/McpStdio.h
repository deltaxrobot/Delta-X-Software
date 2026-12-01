#pragma once

#include <QString>

class QCoreApplication;
int runMcpStdio(QCoreApplication& app, bool control, const QString& endpoint, int runTimeoutSeconds = 120);
