#include "ExternalDetector.h"
#include <QBuffer>
#include <QElapsedTimer>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QFileInfo>
#include <QUuid>
#include <cmath>
namespace {
qint64 clockMs(){QElapsedTimer t;t.start();return t.msecsSinceReference();}
bool number(const QJsonObject& o,const char* key,double* value){auto v=o[key];*value=v.toDouble();return v.isDouble() && std::isfinite(*value);}
}
ExternalDetector::ExternalDetector(QObject* parent):QObject(parent){
    qRegisterMetaType<QVector<MultiVision::Object>>();
    m_timer.setInterval(100);connect(&m_timer,&QTimer::timeout,this,[this]{
        const auto now=clockMs();
        if(!m_ticket.isEmpty() && now-m_offered>m_config.external.value("timeoutMs").toInt(1000))clear("Waiting: detector response timed out");
        else if(m_active && !m_owner.isEmpty() && m_lastResult && now-m_lastResult>1500 && m_error.isEmpty())clear("Waiting: no fresh detector results");
    });m_timer.start();
}
void ExternalDetector::configure(const MultiVision::Config& c,quint64 rev,bool active,bool review){
    if(rev!=m_revision){clear({},!active || c.toJson()!=m_config.toJson());}
    m_config=c;m_revision=rev;m_active=active && c.external.value("enabled").toBool();m_review=review;
    if(!m_active){stopLocal();clear({},true);}emit changed();
}
void ExternalDetector::clear(const QString& error,bool disconnect){
    const bool notify=m_active || !m_ticket.isEmpty() || !m_owner.isEmpty();
    m_ticket.clear();m_image={};m_taken=false;m_processing=false;m_error=error;
    if(disconnect){m_owner.clear();m_lastResult=0;}
    if(notify)emit interrupted(error.isEmpty()?"Waiting for external detector":error,m_revision);emit changed();
}
void ExternalDetector::offer(const QImage& image,quint64 frame,qint64 captured,quint64 rev,bool review){
    if(!m_active || rev!=m_revision)return;
    if(!m_ticket.isEmpty() || m_processing)return;
    m_image=image;m_sequence=qMax(m_sequence+1,frame);m_captured=captured;m_offered=clockMs();m_review=review;m_taken=false;
    m_ticket=QUuid::createUuid().toString(QUuid::WithoutBraces);emit changed();
}
QJsonObject ExternalDetector::status() const{
    return {{"camera",m_config.id},{"enabled",m_config.external.value("enabled").toBool()},{"active",m_active},{"review",m_review},
        {"mode",m_config.external.value("mode").toString("app")},{"connected",!m_owner.isEmpty()},{"pending",!m_ticket.isEmpty()},{"processing",m_processing},
        {"revision",QString::number(m_revision)},{"results",QString::number(m_frames)},{"rejected",QString::number(m_rejected)},
        {"latencyMs",double(m_latency)},{"error",m_error},{"processRunning",m_process && m_process->state()!=QProcess::NotRunning},{"log",m_log}};
}
bool ExternalDetector::acceptsResult(quint64 frame,quint64 revision) const{return m_active && !m_owner.isEmpty() && m_processing && frame==m_processingFrame && revision==m_revision;}
void ExternalDetector::processed(quint64 revision){if(revision==m_revision){m_processing=false;emit changed();}}
void ExternalDetector::cancelOwner(const QString& owner){if(owner==m_owner)clear("Waiting: external detector disconnected",true);}
void ExternalDetector::stopLocal(){if(m_process && m_process->state()!=QProcess::NotRunning)m_process->kill();}
bool ExternalDetector::runLocal(const QString& program,const QStringList& args,const QProcessEnvironment& env,QString* error){
    if(m_process && m_process->state()!=QProcess::NotRunning){*error="Detector process is already running";return false;}
    if(program.trimmed().isEmpty()){*error="Choose an executable";return false;}
    auto* p=new QProcess(this);m_process=p;m_log.clear();p->setProcessEnvironment(env);
    if(!args.isEmpty() && QFileInfo(args.first()).isFile())p->setWorkingDirectory(QFileInfo(args.first()).absolutePath());
    auto read=[this,p]{m_log+=(QString::fromUtf8(p->readAllStandardOutput())+QString::fromUtf8(p->readAllStandardError()));m_log=m_log.right(8192);emit changed();};
    connect(p,&QProcess::readyReadStandardOutput,this,read);connect(p,&QProcess::readyReadStandardError,this,read);
    connect(p,&QProcess::errorOccurred,this,[this,p](QProcess::ProcessError error){m_error=p->errorString();if(error==QProcess::FailedToStart){if(m_process==p)m_process=nullptr;p->deleteLater();}emit changed();});
    connect(p,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this,p](int exit,QProcess::ExitStatus){
        if(m_process==p){m_process=nullptr;clear(QString("Waiting: detector exited (%1)").arg(exit),true);}p->deleteLater();
    });p->start(program,args);emit changed();return true;
}
bool ExternalDetector::decodeObjects(const QJsonArray& values,QSize size,QVector<MultiVision::Object>* out,QString* error){
    out->clear();auto fail=[&](QString text){*error=text;out->clear();return false;};
    if(values.size()>300)return fail("Maximum 300 objects per frame");
    for(const auto& value:values){
        if(!value.isObject())return fail("Each object must be an object");auto o=value.toObject();
        double x,y,w,h,cls,confidence=1,angle=0;
        if(!number(o,"x",&x)||!number(o,"y",&y)||!number(o,"w",&w)||!number(o,"h",&h)||!number(o,"type",&cls) || cls<0 || cls>2147483647 || std::floor(cls)!=cls || w<=0 || h<=0 || x<0 || y<0 || x>size.width() || y>size.height() || w>size.width() || h>size.height())return fail("Use finite pixel centres, positive dimensions and a nonnegative integer type");
        if(o.contains("confidence") && (!number(o,"confidence",&confidence)||confidence<0||confidence>1))return fail("Confidence must be between 0 and 1");
        if(o.contains("angle") && !number(o,"angle",&angle))return fail("Angle must be finite degrees");
        if((o.contains("label")&&!o["label"].isString()) || o["label"].toString().size()>256)return fail("Label must be a string up to 256 characters");
        if(o.contains("angleAxial")&&!o["angleAxial"].isBool())return fail("angleAxial must be boolean");
        MultiVision::Object item{QRectF(x-w/2,y-h/2,w,h),o["label"].toString(),"External",int(cls),confidence};
        item.pixelAngle=angle;item.pixelAngleValid=o.contains("angle");item.angleAxial=o["angleAxial"].toBool(true);item.areaPx=w*h;
        if(o.contains("pickX")||o.contains("pickY")){double px,py;if(!number(o,"pickX",&px)||!number(o,"pickY",&py)||px<0||py<0||px>size.width()||py>size.height())return fail("Pick point must be inside the image");item.pickupPixel={px,py};item.pickupPixelValid=true;}
        if(o.contains("code")){if(!o["code"].isString() || o["code"].toString().toUtf8().size()>4096)return fail("Code must be a UTF-8 string up to 4096 bytes");item.code=o["code"].toString();}
        out->append(item);
    }return true;
}
QJsonObject ExternalDetector::request(const QString& owner,const QString& action,const QJsonObject& p,QString* error){
    error->clear();auto fail=[&](QString reason){*error=reason;++m_rejected;emit changed();return QJsonObject{};};
    if(action=="status")return status();
    if(!m_active)return fail("Enable External and start this camera first");
    if(action=="bind"){
        if(!m_owner.isEmpty()&&m_owner!=owner)return fail("This camera already has a detector");
        const auto mode=m_config.external.value("mode").toString("app");
        if(p["mode"].toString()!=mode)return fail("Detector mode does not match camera settings");
        m_owner=owner;m_error.clear();m_lastResult=clockMs();emit changed();return status();
    }
    if(m_owner!=owner||owner.isEmpty())return fail("Bind this camera from the same authenticated session first");
    if(action=="unbind"){clear("Waiting: detector unbound",true);return status();}
    if(action=="begin"){
        if(m_config.external.value("mode").toString("app")!="own")return fail("begin is for Send own detections mode");
        if(!m_ticket.isEmpty())return fail("Complete the current frame before beginning another");
        if(m_processing)return {{"available",false}};
        m_sequence++;m_captured=m_offered=clockMs();m_ticket=QUuid::createUuid().toString(QUuid::WithoutBraces);m_taken=false;
    }
    if(action=="next"||action=="begin"){
        if(action=="next" && m_config.external.value("mode").toString("app")!="app")return fail("Use begin before capturing your own frame");
        if(m_ticket.isEmpty()||m_taken)return {{"available",false}};
        if(clockMs()-m_captured>1000){clear("Waiting: frame became stale");return {{"available",false}};}
        QJsonObject frame{{"available",true},{"camera",m_config.id},{"ticket",m_ticket},{"frameId",QString::number(m_sequence)},{"revision",QString::number(m_revision)},
            {"capturedAtMonotonicMs",QString::number(m_captured)},{"review",m_review},{"coordinateSpace","image"}};
        if(action=="next"){
            QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);m_image.save(&buffer,"JPG",85);
            if(bytes.size()>650000){clear("Waiting: image exceeds socket limit; reduce resolution");return fail("JPEG must be smaller than 650000 bytes");}
            frame["width"]=m_image.width();frame["height"]=m_image.height();frame["encoding"]="jpg";frame["payload"]=QString::fromLatin1(bytes.toBase64());
        }else{frame["width"]=m_config.geometry.value("width").toInt(640);frame["height"]=m_config.geometry.value("height").toInt(480);}
        m_taken=true;emit changed();return frame;
    }
    if(action!="submit")return fail("Unsupported external detector action");
    if(m_ticket.isEmpty() || !m_taken || p["ticket"].toString()!=m_ticket || p["revision"].toString()!=QString::number(m_revision) || p["frameId"].toString()!=QString::number(m_sequence))return fail("Frame expired or belongs to another configuration");
    if(clockMs()-m_captured>1000 || clockMs()-m_offered>m_config.external.value("timeoutMs").toInt(1000)){clear("Waiting: stale detector result");return fail("Result exceeded the freshness deadline (1000 ms maximum)");}
    QImage image=m_image;
    if(m_config.external.value("mode").toString("app")=="own"){
        const auto text=p["payload"].toString();if(text.isEmpty()||text.size()>900000)return fail("Provide a JPEG/Base64 image up to 650000 bytes");
        const auto decoded=QByteArray::fromBase64Encoding(text.toLatin1(),QByteArray::AbortOnBase64DecodingErrors);if(!decoded)return fail("Invalid Base64 image");
        QByteArray bytes=decoded.decoded;if(bytes.size()>650000)return fail("JPEG must be smaller than 650000 bytes");QBuffer b(&bytes);b.open(QIODevice::ReadOnly);QImageReader reader(&b,"JPG");auto size=reader.size();
        if(size!=QSize(m_config.geometry.value("width").toInt(640),m_config.geometry.value("height").toInt(480)) || qint64(size.width())*size.height()>16000000)return fail("Image dimensions must match this camera's configured size");image=reader.read();
        if(image.isNull())return fail("Invalid JPEG image");
    }
    if(p["coordinateSpace"].toString("image")!="image" || !p["objects"].isArray())return fail("Submit an objects array in image coordinates");
    QVector<MultiVision::Object> objects;QString reason;if(!decodeObjects(p["objects"].toArray(),image.size(),&objects,&reason))return fail(reason);
    m_latency=clockMs()-m_captured;m_lastResult=clockMs();m_frames++;m_error.clear();auto frame=m_sequence;auto captured=m_captured;
    m_ticket.clear();m_image={};m_taken=false;m_processing=true;m_processingFrame=frame;
    emit accepted(image,objects,frame,captured,m_revision,m_review);emit changed();return {{"accepted",true},{"frameId",QString::number(frame)},{"objects",objects.size()},{"latencyMs",double(m_latency)}};
}
