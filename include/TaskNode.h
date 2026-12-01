#ifndef TASK_NODE
#define TASK_NODE

#include <QObject>
#include <opencv2/opencv.hpp>
#include <opencv2/highgui.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#if CV_VERSION_MAJOR >= 5
#include <opencv2/geometry.hpp>
#endif
#include <ImageUnity.h>
#include <QPixmap>
#include <QMap>
#include <qmath.h>
#include "Object.h"
#include "ColorMask.h"
#include <QMutexLocker>
#include <QMutex>
#include <QElapsedTimer>
#include <QSharedPointer>
#include <ObjectInfo.h>
#include <QThread>
#include <QDateTime>
#include <VariableManager.h>
#include "QtMatrixCompat.h"
#include "VisionTypes.h"

#define RED_COLOR       cv::Scalar(0, 0, 255)
#define GREEN_COLOR     cv::Scalar(0, 255, 0)
#define BLUE_COLOR      cv::Scalar(255, 0, 0)
#define YELLOW_COLOR    cv::Scalar(0, 255, 255)
#define BLACK_COLOR    cv::Scalar(0, 0, 0)
#define WHITE_COLOR    cv::Scalar(255, 255, 255)

struct Range
{
    float Min;
    float Max;
};

class TaskNode : public QObject
{
    Q_OBJECT
public:
    TaskNode(QString name, int type);
    ~TaskNode();

    enum
    {
        GET_IMAGE_NODE = 0,
        RESIZE_IMAGE_NODE,
        FIND_CHESSBOARD_NODE,
        GET_PERSPECTIVE_NODE,
        WARP_IMAGE_NODE,
        CROP_IMAGE_NODE,
        DISPLAY_IMAGE_NODE,
        COLOR_FILTER_NODE,
        MAPPING_MATRIX_NODE,
        GET_OBJECTS_NODE,
        FIND_CIRCLES_NODE,
        VISIBLE_OBJECTS_NODE,
    };

    enum
    {
        THRESHOLD = 10,
        HSV = 11
    };

    static QElapsedTimer DebugTimer;

    QString ProjectName = "project0";
    bool IsPass = false;

    void SetNextNode(TaskNode* next);
    void SetPreviousNode(TaskNode* previous);
    void ClearInputConnections();
    void RemoveInputConnection(TaskNode* previous);
    void ClearOutputConnections();
    QSize GetImageSize();
    QMatrix GetMatrix();
    cv::Mat GetOutputImage();
    cv::Mat GetInputImage();
    Object GetInputObject() const;
    QPointF *GetInputPointPointer();

    QList<QMetaObject::Connection> InputConnections;

public slots:
    void SetPassThrough(bool passThrough);
    void SetColorFilter(QList<int> values, bool inverted, int blur, ColorMask::ObjectSize sampleSize = {});
    void SetSampledObjectSize(ColorMask::ObjectSize size);
    void Input(cv::Size size);
    void Input(cv::Mat mat);
    void InputFrame(VisionFrame frame);
    void Input2(cv::Mat mat);
    void Input(QVector<Object> objects);
    void Input(QList<int> paras);
    void Input(int para);
    void Input(bool value);
    void Input(float para);
    void Input(QString name, Range range);
    void Input(QMatrix matrix);
    void Input(QPointF point);
    void Input(cv::Point2f points[]);
    void Input(QPolygonF poly);
    void Input(QRectF rect);
    void Input(Object obj);
    void Input(int edgeThresh, int centerThresh, int minRad, int maxRad);

    void Input(QStringList objects);

    void DoWork();

    void ClearOutput();
    void DeleteOutput(int id);

    bool ClearVariable(QString name);

signals:
    void FrameImage(VisionFrame frame);
    void FrameObjects(VisionFrame frame, QVector<Object> objects, QList<QPolygonF> overlay);
    void FrameStageFailed(VisionFrame frame, QString reason);
    void HadOutput(cv::Mat mat);
    void HadOutput(cv::Point2f outputPoints[]);
    void HadOutput(QPolygonF poly);
    void HadOutput(QPixmap pixmap);
    void HadOutput(QPixmap pixmap, QVector<Object> objects);
    void HadOutput(QVector<Object> objects);
    void HadOutput(QVector<QSharedPointer<Object>> objects);
    void HadOutput(QList<QPolygonF> polys);
    void HadOutput(QVector<ObjectInfo*> objects);
    void HadOutput(QMatrix matrix);
    void DebugEvent();
    void InputRequest();
    void Done(int id);
    void Done();

private:
    QString name;
    int type;
    QString inputType = "";

    cv::Size size;
    cv::Mat outputMat;
    cv::Mat inputMat;
    cv::Mat inputMat2;
    QVector<Object> inputObjects;

    cv::Point2f inputPoints[4];
    cv::Point2f outputPoints[4];

    QPolygonF inputPoly;
    QPolygonF outputPoly;
    QRectF inputRect;

    QVector<Object> outputObjects;
    QVector<QSharedPointer<Object>> sharedObjects;
    QList<QPolygonF> outputPolys;
    QList<int> intParas;
    int intPara = 0;
    float floatPara = 0;
    bool boolPara = false;
    
    // Circle detection parameters
    int edgeThreshold = 100;
    int centerThreshold = 30;
    int minRadius = 10;
    int maxRadius = 100;
    QPointF inputPoint;
    QMatrix inputMatrix;
    QMatrix outputMatrix;

    Object inputObject;
    ColorMask::ObjectSize m_sampledObjectSize;

    QMap<QString, Range> ranges;

    QList<TaskNode*> previousTaskNodes;
    QList<TaskNode*> nextTaskNodes;

    int defaultThreadId = 0;
    
    // Thread safety
    mutable QMutex dataMutex;

    void connectInOutNode(TaskNode* previous, TaskNode *next);

    void doGetImageWork();
    void doResizeWork();
    void doFindChessboardWork();
    void doGetPerspectiveWork();
    void doWarpWork();
    void doCropWork();
    void doDisplayImageWork();
    void doColorFilterWork();
    void doMappingMatrixWork();
    void doGetObjectsWork();
    void doFindCirclesWork();
    void doVisibleObjectsWork();
    void clear(QVector<Object>& objs);
};

#endif
