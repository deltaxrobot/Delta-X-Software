#ifndef XCAM_H
#define XCAM_H

#include <iostream>
#include <QVariantMap>

class XCam
{
public:
    XCam();
    virtual ~XCam();

    virtual bool Connect() = 0;
    virtual bool Disconnect() = 0;
    virtual bool IsOpen() = 0;
    virtual unsigned char* Capture() = 0;

    virtual void SetExposureTime(int value) = 0;
    virtual int GetExposureTime() = 0;

    virtual QVariantMap Features() {
        const int exposure = GetExposureTime();
        if (exposure <= 0) return {};
        return {{"exposure", exposure}};
    }
    virtual QString ChangeFeature(const QString& name, const QVariant& value) {
        if (name != "exposure") return QStringLiteral("Setting unavailable");
        SetExposureTime(value.toInt());
        return {};
    }

    int height = 0;
    int width = 0;
};

#endif // XCAM_H
