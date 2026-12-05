#pragma once

#include <QList>
#include <QStringList>

class XCam;
QStringList discoverGigECameras(QList<XCam*>& cameras);
