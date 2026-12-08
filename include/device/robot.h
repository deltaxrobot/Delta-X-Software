#ifndef ROBOT_H
#define ROBOT_H

#include <QObject>
#include "SerialIdentityScan.h"
#include "device/device.h"
#include <string>
#include <math.h>
#include <QtSerialPort/QSerialPort>
#include <QtSerialPort/QSerialPortInfo>
#include <ScurveInterpolator.h>
#include <DeltaX2MotionModel.h>
#include <QElapsedTimer>
#include <QtMath>
#include <QVector3D>
#include <VariableManager.h>

class Robot : public Device
{
    Q_OBJECT
public:
    Robot(QString COM = "auto", int baudrate = 115200, bool is_open = true, QObject *parent = nullptr);
    ~Robot();

    QString SetInput(int pin);
    void SetOutput(int pin, bool state);
    void MovePoint(QVector3D point);
    void SetRobotModel(QString robot);
    void ProcessNextMove();
    void ScanSerialPaths(QStringList paths, const QString& preferred, int baudrate);

    float X,Y,Z,W,U,V,F,S,E,A,J;

signals:
    void Log(QString device, QString msg, int direction);

public slots:
    void Connect() override;
    void Disconnect() override;
    QString SendGcode(QString gcode = "G28", bool is_wait = false, int time_out = 10000);
    void ProcessResponse(QString id, QString response = "");
    void Sleep(int time_ms, bool sync);
    void GoHome();
    void Move(float x, float y, float z, float w, float u, float v, float f, float a, float s, float e, float j, bool sync, float time_offset);
    void MoveStep(QString direction, float step);
    QString GetInfo();

private:
    SerialIdentityScan* m_serialScan;
    QVector3D StepVector;
    QString done_msg;
    QString last_gcode;
    QString now_gcode;
    QString path_type;
    float path_vel;
    float path_angle;
    QVector3D sync_vector;
    bool syncVectorConfigured = false;
    bool absoluteMoveCoordinates = true;
    Scurve_Interpolator scurve_tool;

    // Delta X 2: replica of the firmware planner fed with every line sent, and
    // the host-clock time at which the queued motion is expected to finish.
    Delta::Motion::X2::FirmwareModel x2Firmware;
    QElapsedTimer x2Clock;
    double x2MotionEndsAtUs = 0.0;
    quint64 syncReplyGeneration = 0;
    int syncReplyDelayMs = 0;

    float home_X, home_Y, home_Z, home_W, home_U, home_V;
    float old_X, old_Y, old_Z;
    QTimer* timer;
    bool isSyncDelay = false;

    QString robotModel = "Delta X 2";

    void saveParaVar();
    bool getPara(QString gcode);
    void calMoveTime();
    bool checkSetSyncPathCmd(QString cmd);
    bool checkJoggingCmd(QString cmd);
    QString syncGcode(QString cmd);
    QString synchronizedDwell(int milliseconds);
    void deliverLine(const QString& line) override;
    double calculateMovingTime(double distance);
    QVector3D calculateSyncPosition(QVector3D robotPos, QVector3D objectPos, QVector3D beltVelocity, double tolerance = 1e-3);

    void trackDeltaX2Command(const QString& gcode);
    double deltaX2NowUs() const;
    double deltaX2ArrivalSeconds(const QString& moveCommand, double queuedUs, bool* reachable) const;
    QString deltaX2SyncCommand(const QVector3D& position, const QString& original) const;
    QVector3D calculateSyncPositionDeltaX2(const QString& original, QVector3D objectPos, QVector3D beltVelocity,
                                           double tolerance = 1e-6);

};


#endif // ROBOT_H
