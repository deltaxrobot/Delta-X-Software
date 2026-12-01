#include "robot.h"
#include <QRegularExpression>
#include <limits>

Robot::Robot(QString COM, int baudrate, bool is_open, QObject *parent) : Device(COM, baudrate, "IsDelta", "YesDelta", is_open, parent)
{
//    qDebug() << "Robot init";
    connect(this, SIGNAL(receivedMsg(QString, QString)), this, SLOT(ProcessResponse(QString, QString)));
    this->scurve_tool = Scurve_Interpolator();


    StepVector = QVector3D(0, 0, 0);

    X = 0;
    Y = 0;
    Z = 0;
    W = 0;
    U = 0;
    V = 0;
    robotModel.clear();
    SetRobotModel("Delta X 2");

    done_msg = "Ok";

    path_type = "line";
    path_vel = 0;
    path_angle = 0;
    home_X = home_Y = home_Z = home_W = home_U = home_V = 0;
    old_X = old_Y = old_Z = 0;

    jsonObject["device"] = "robot";

    GetInfo();
}

Robot::~Robot()
{

}

QString Robot::SendGcode(QString gcode, bool is_wait, int time_out)
{
    if (checkJoggingCmd(gcode))
    {
        IsGcodeDone = true;
        emit receivedMsg(idName, "Ok");
        return "";
    }

    if (checkSetSyncPathCmd(gcode))
    {
        IsGcodeDone = true;
        emit receivedMsg(idName, "Ok");
        return "";
    }

    gcode = syncGcode(gcode);
    if (gcode.startsWith("error:")) {
        IsGcodeDone = true;
        emit receivedMsg(idName, gcode);
        return gcode;
    }

    WriteData(gcode);
    emit Log(idName, gcode, 1);

    last_gcode = now_gcode;
    now_gcode = gcode;

    jsonObject["gcode"] = now_gcode;

    bool isMovingGcode = this->getPara(gcode);

    GetInfo();

    if (is_wait)
    {
        BlockIODeviceSignals(true);
        if (isMovingGcode)
        {
            this->calMoveTime();
            time_out = this->scurve_tool.t_target * 1000 + 1000;
        }

        QString response = this->GetResponse(time_out);
//        qDebug() << response;
        BlockIODeviceSignals(false);
        return response;
    }
    else
    {

    }

    return "";
}

void Robot::ProcessResponse(QString id, QString response) {
    if(robotModel=="Delta X S V6" && response.startsWith("Payload:"))
        FirmwareMotion::updateControllerRates(FirmwareMotion::Model::XS6,"M214 P"+response.mid(8),timingRates);
    if (response.startsWith("error:", Qt::CaseInsensitive)) {
        StepVector = {};
        IsGcodeDone = true;
    }
    jsonObject["response"] = response;
//    emit Log(idName, response, 0);

    ProcessNextMove();

    if (now_gcode.count("G28") > 0 || now_gcode.count("M85"))
    {
        SendGcode("Position");
        return;
    }

//    qDebug() << response;

    if (now_gcode.count("Position") > 0) {
        if (response.count(",") > 1) {
            const QStringList paras = response.split(",");
            bool valid = paras.size() >= 3 && paras.size() <= 6;
            for (const QString& axis : paras) {
                bool parsed = false;
                const float coordinate = axis.toFloat(&parsed);
                valid &= parsed && std::isfinite(coordinate);
            }
            if (!valid) {
                QMutexLocker lock(&motionMutex);
                positionEpoch = std::numeric_limits<quint64>::max();
                return;
            }
            if (last_gcode.count("G28") > 0)
            {
                for (int i = 0; i < paras.size(); i++)
                {
                    if (i == 0) {
                        X = home_X = paras[i].toFloat();
                    }
                    if (i == 1) {
                        Y = home_Y = paras[i].toFloat();
                    }
                    if (i == 2) {
                        Z = home_Z = paras[i].toFloat();
                    }
                    if (i == 3) {
                        W = home_W = paras[i].toFloat();
                    }
                    if (i == 4) {
                        U = home_U = paras[i].toFloat();
                    }
                    if (i == 5) {
                        V = home_V = paras[i].toFloat();
                    }
                }

                QHash<QString, QVariant> homeValues;
                homeValues.insert(QString("%1.HOME_X").arg(idName), home_X);
                homeValues.insert(QString("%1.HOME_Y").arg(idName), home_Y);
                homeValues.insert(QString("%1.HOME_Z").arg(idName), home_Z);
                homeValues.insert(QString("%1.HOME_W").arg(idName), home_W);
                homeValues.insert(QString("%1.HOME_U").arg(idName), home_U);
                homeValues.insert(QString("%1.HOME_V").arg(idName), home_V);
                VariableManager::instance().updateBatchScoped(ProjectName, homeValues);
            }

            else
            {
                for (int i = 0; i < paras.size(); i++)
                {
                    if (i == 0) {
                        X = paras[i].toFloat();
                    }
                    if (i == 1) {
                        Y = paras[i].toFloat();
                    }
                    if (i == 2) {
                        Z = paras[i].toFloat();
                    }
                    if (i == 3) {
                        W = paras[i].toFloat();
                    }
                    if (i == 4) {
                        U = paras[i].toFloat();
                    }
                    if (i == 5) {
                        V = paras[i].toFloat();
                    }
                }
            }

            { QMutexLocker lock(&motionMutex); positionEpoch=connectionEpoch(); }
            saveParaVar();

            GetInfo();
        }
    }
}

bool Robot::getPara(QString gcode)
{
    QStringList paras = gcode.simplified().toUpper().split(' ');
    if (paras[0] == "G90" || paras[0] == "G91")
    {
        absoluteMode = paras[0] == "G90";
        return false;
    }
    auto m = FirmwareMotion::model(robotModel);
    if (FirmwareMotion::updateControllerRates(m, gcode, timingRates))
    {
        if (paras[0] == "M204")
            legacyAccel = timingRates.a;
        if (paras[0] == "M205" && m == FirmwareMotion::Model::X2)
            legacyBegin = timingRates.s;
        if (m != FirmwareMotion::Model::X1 && m != FirmwareMotion::Model::X2)
        {
            if (paras[0] == "M204" || paras[0] == "M210")
                A = timingRates.a;
            if (paras[0] == "M203" || paras[0] == "M210")
                J = timingRates.j;
            if (paras[0] == "M205" || paras[0] == "M210")
            {
                S = timingRates.s;
                E = timingRates.e;
            }
            if (paras[0] == "M210")
                F = timingRates.f;
        }
        return false;
    }
    if (!QStringList{"G0", "G00", "G1", "G01"}.contains(paras.first()))
        return false;
    old_X = X;
    old_Y = Y;
    old_Z = Z;

    for (int i = 0; i < paras.size(); ++i)
    {
        QString para = paras.at(i);
        float value = para.mid(1).toFloat();
        if (para[0] == 'X')
            X = absoluteMode?value:X+value;
        else if (para[0] == 'Y')
            Y = absoluteMode?value:Y+value;
        else if (para[0] == 'Z')
            Z = absoluteMode?value:Z+value;
        else if (para[0] == 'W')
            W = absoluteMode || m==FirmwareMotion::Model::X1 || m==FirmwareMotion::Model::X2 ? value : W+value;
        else if (para[0] == 'U')
            U = absoluteMode?value:U+value;
        else if (para[0] == 'V')
            V = absoluteMode?value:V+value;
        else if (para[0] == 'F')
        {
//            if (isSyncDelay == false)
            F = value;
        }
        else if (para[0] == 'A')
            A = value;
        else if (para[0] == 'S')
            S = value;
        else if (para[0] == 'E')
            E = value;
        else if (para[0] == 'J')
            J = value;
    }

    timingRates.f=F;timingRates.a=A;timingRates.j=J;timingRates.s=S;timingRates.e=E;
    saveParaVar();

    scurve_tool.setMaxAcc(A);
    scurve_tool.setMaxVel(F);
    scurve_tool.setMaxJerk(J);
    scurve_tool.setVelStart(S);
    scurve_tool.setVelEnd(E);

    return true;
}

void Robot::calMoveTime()
{
    float xy = sqrt(pow(this->X - this->old_X, 2) + pow(this->Y - this->old_Y, 2));
    float xyz = sqrt(pow(xy, 2) + pow(this->Z - this->old_Z, 2));
    this->scurve_tool.p_target = xyz;
    this->scurve_tool.start();
}

bool Robot::checkSetSyncPathCmd(QString cmd)
{
    // SYNC (1, 2, 1.5)
    // SYNC (X, Y, Z)

    QRegularExpression rx("\\s*SYNC\\s*\\(([-]?\\d+\\.?\\d*),?\\s*([-]?\\d+\\.?\\d*)\\)|\\s*SYNC\\s*\\(([-]?\\d+\\.?\\d*),?\\s*([-]?\\d+\\.?\\d*),?\\s*([-]?\\d+\\.?\\d*)\\)");
    QRegularExpressionMatch match = rx.match(cmd);

    if (!match.hasMatch())
    {
        return false;
    }

    QStringList list = match.capturedTexts();
    if (list[1] != "") {
        path_vel = list[1].toFloat();
        path_angle = list[2].toFloat();

        path_angle = qDegreesToRadians(path_angle);

        // Calculate X and Y coordinates.
        double x = path_vel * qCos(path_angle);
        double y = path_vel * qSin(path_angle);

        sync_vector = QVector3D(x, y, 0);
    }

    // Extract the values of X, Y, and Z from the command string, if present
    if (list[4] != "")
    {
        float x = list[3].toFloat();
        float y = list[4].toFloat();
        float z = list[5].toFloat();
        sync_vector = QVector3D(x, y, z);
        path_vel = sync_vector.length();
        path_angle = path_vel > 0 ? qAcos(qBound(-1.0f, x / path_vel, 1.0f)) : 0;
    }

    // Print the results
//    qDebug() << "Speed: " << path_vel << ", Angle: " << qRadiansToDegrees(path_angle) << " degrees.";
    return true;
}

QString Robot::syncGcode(QString cmd)
{
    if (!cmd.contains("SYNC", Qt::CaseInsensitive))
        return cmd;

    const auto words = cmd.simplified().toUpper().split(' ');
    if (words.first() == "G01" || words.first() == "G1" || words.first() == "G0" ||
        words.first() == "G00")
    {
        const auto model = FirmwareMotion::model(robotModel);
        if (sync_vector.isNull() && model != FirmwareMotion::Model::X1 &&
            model != FirmwareMotion::Model::X2)
        {
            auto stationary = words;
            stationary.removeAll("SYNC");
            return stationary.join(' ');
        }
        const bool legacy =
            model == FirmwareMotion::Model::X1 || model == FirmwareMotion::Model::X2;
        FirmwareMotion::Pose from{{X, Y, Z}, W}, to = from, contact;
        auto rates = timingRates;
        rates.f = F;
        rates.a = legacy ? legacyAccel : A;
        rates.s = legacy ? legacyBegin : S;
        rates.e = E;
        rates.j = J;
        bool hasW = false;
        QStringList params;
        for (auto word : words.mid(1))
        {
            if (word == "SYNC")
                continue;
            bool ok = false;
            double n = word.mid(1).toDouble(&ok);
            if (!ok || !std::isfinite(n))
                return "error: invalid synchronous move";
            auto axis = word.front();
            if (axis == 'X' || axis == 'Y' || axis == 'Z')
            {
                int i = QStringLiteral("XYZ").indexOf(axis);
                to.xyz[i] = absoluteMode ? n : from.xyz[i] + n;
            }
            else if (axis == 'W')
            {
                to.w = absoluteMode || legacy ? n : from.w + n;
                hasW = true;
            }
            else if (axis == 'F')
                rates.f = n;
            else if (axis == 'A')
            {
                if (!legacy)
                    rates.a = n;
            }
            else if (axis == 'S')
            {
                if (!legacy)
                    rates.s = n;
            }
            else if (axis == 'E')
            {
                if (!legacy)
                    rates.e = n;
            }
            else if (axis == 'J')
            {
                if (!legacy)
                    rates.j = n;
            }
            else if (axis == 'U' || axis == 'V')
            {
                if ((absoluteMode ? n - (axis == 'U' ? U : V) : n) != 0)
                    return "error: coordinated U/V timing is unavailable for conveyor interception";
                if (!legacy)
                    params << word;
            }
            else
                return "error: unsupported synchronous move parameter";
            if (!legacy && QStringLiteral("ASEJ").contains(axis))
                params << word;
        }
        if (legacy)
            to.w = std::trunc(to.w);
        FirmwareMotion::Plan motion;
        if (!FirmwareMotion::intercept(model, from, to, sync_vector, rates, contact, motion))
            return "error: Conveyor intercept is unreachable; check robot pose, W duration and "
                   "belt speed";
        const auto endpoint = absoluteMode ? contact.xyz : contact.xyz - from.xyz;
        QString wire = QString("G01 X%1 Y%2 Z%3")
                           .arg(endpoint.x(), 0, 'g', 9)
                           .arg(endpoint.y(), 0, 'g', 9)
                           .arg(endpoint.z(), 0, 'g', 9);
        if (hasW)
            wire += QString(" W%1").arg(absoluteMode || legacy ? to.w : to.w - from.w);
        if (!params.isEmpty())
            wire += " " + params.join(' ');
        return wire + QString(" F%1").arg(rates.f);
    }
    else if (cmd.contains("G04"))
    {
        QRegularExpression rx("P(\\d+\\.?\\d*)");
        QRegularExpressionMatch dwellMatch = rx.match(cmd);

        if (dwellMatch.hasMatch())
        {
            QString matchText = dwellMatch.captured(1);
            float time_ms = matchText.toInt();

            float distance;
            float new_x, new_y;

            QVector3D moving = sync_vector * (float(time_ms) / 1000);
            new_x = X + moving.x();
            new_y = Y + moving.y();

//            isSyncDelay = true;

            return QString("G01 X%1 Y%2 F%3").arg(new_x).arg(new_y).arg(abs(path_vel));
        }
    }
    return cmd;
}

FirmwareMotion::State Robot::motionState() const
{
    QMutexLocker lock(&motionMutex);
    return positionEpoch == connectionEpoch() ? cachedMotion : FirmwareMotion::State{};
}

QString Robot::GetInfo()
{
    {
        QMutexLocker lock(&motionMutex);
        const auto model = FirmwareMotion::model(robotModel);
        auto rates = timingRates;
        rates.f=F; rates.a=A; rates.s=S; rates.e=E; rates.j=J;
        if (model == FirmwareMotion::Model::X1 || model == FirmwareMotion::Model::X2) {
            rates.a=legacyAccel; rates.s=legacyBegin;
        }
        cachedMotion={model,{{X,Y,Z},W},rates,absoluteMode};
    }
    jsonObject["id"] = ID();
    jsonObject["id_name"] = idName;
    jsonObject["home_x"] = home_X;
    jsonObject["home_y"] = home_Y;
    jsonObject["home_z"] = home_Z;
    jsonObject["home_w"] = home_W;
    jsonObject["home_u"] = home_U;
    jsonObject["home_v"] = home_V;

    jsonObject["x"] = X;
    jsonObject["y"] = Y;
    jsonObject["z"] = Z;
    jsonObject["w"] = W;
    jsonObject["u"] = U;
    jsonObject["v"] = V;

    jsonObject["F"] = F;
    jsonObject["A"] = A;
    jsonObject["S"] = S;
    jsonObject["E"] = E;
    jsonObject["J"] = J;

    QJsonDocument jsonDocument;
    jsonDocument.setObject(jsonObject);
    QString jsonString = jsonDocument.toJson(QJsonDocument::Indented);

    emit infoReady(jsonString);

    return jsonString;
}

void Robot::saveParaVar()
{
    QHash<QString, QVariant> values;
    values.insert(QString("%1.X").arg(idName), X);
    values.insert(QString("%1.Y").arg(idName), Y);
    values.insert(QString("%1.Z").arg(idName), Z);
    values.insert(QString("%1.W").arg(idName), W);
    values.insert(QString("%1.U").arg(idName), U);
    values.insert(QString("%1.V").arg(idName), V);
    values.insert(QString("%1.F").arg(idName), F);
    values.insert(QString("%1.A").arg(idName), A);
    values.insert(QString("%1.J").arg(idName), J);
    values.insert(QString("%1.OLD_X").arg(idName), old_X);
    values.insert(QString("%1.OLD_Y").arg(idName), old_Y);
    values.insert(QString("%1.OLD_Z").arg(idName), old_Z);
    VariableManager::instance().updateBatchScoped(
        ProjectName, values, VariableManager::Persistence::Runtime);
}

QString Robot::SetInput(int pin)
{
    QString gcode = QString("M07 I%1").arg(pin);
    QString state = SendGcode(gcode);
    QStringList paras = state.split(" ");
    for (QString para : paras)
    {
        if (para[0] == 'V') {
            return para.mid(1);
        }
    }

    return "";
}

void Robot::SetOutput(int pin, bool state)
{
    QString gcode;
    if (state != 0) {
        gcode = QString("M03 S%1").arg(pin);
    } else {
        gcode = QString("M05 S%1").arg(pin);
    }
    SendGcode(gcode);
}

void Robot::GoHome()
{
    SendGcode("G28");
    SendGcode("Position");
}

void Robot::Sleep(int time_ms=1000, bool sync=false)
{
    if (sync == false)
    {
        SendGcode(QString("G04 P%1").arg(time_ms));
    }
    else
    {
        float new_x, new_y;
        float old_F;

        QVector3D moving = sync_vector * (float(time_ms) / 1000);
        new_x = X + moving.x();
        new_y = Y + moving.y();
        old_F = F;
        Move(round(float(new_x)), round(float(new_y)), Unchanged, Unchanged, Unchanged, Unchanged, F, Unchanged, Unchanged, Unchanged, Unchanged, false, 0);
        F = old_F;
        scurve_tool.setMaxVel(F);
    }
}

void Robot::Move(float x, float y, float z, float w, float u, float v, float f, float a, float s, float e, float j, bool sync, float time_offset)
{
    QString gcode = "G01";
    if (sync)
    {
        QVector3D target(std::isfinite(x) ? x : (absoluteMode ? X : 0),
                         std::isfinite(y) ? y : (absoluteMode ? Y : 0),
                         std::isfinite(z) ? z : (absoluteMode ? Z : 0));
        if (!std::isfinite(time_offset) || std::abs(time_offset) > 30)
        {
            emit receivedMsg(idName, "error: invalid conveyor offset");
            return;
        }
        target += sync_vector * time_offset;
        gcode += QString(" X%1 Y%2 Z%3").arg(target.x()).arg(target.y()).arg(target.z());
        const float values[] = {w, u, v, f, a, s, e, j};
        const QString keys = "WUVFASEJ";
        for (int i = 0; i < 8; ++i)
            if (std::isfinite(values[i]))
                gcode += " " + keys.mid(i, 1) + QString::number(values[i]);
        const auto error = SendGcode(gcode + " SYNC");
        if (error.startsWith("error:"))
            emit Log(idName, error, 0);
        return;
    }
    const float values[] = {x, y, z, w, u, v, f, a, s, e, j};
    const QString keys = "XYZWUVFASEJ";
    for (int i = 0; i < keys.size(); ++i)
        if (std::isfinite(values[i]))
            gcode += " " + keys.mid(i, 1) + QString::number(values[i]);
    SendGcode(gcode);
}

void Robot::MoveStep(QString direction, float step) {
    direction = direction.toLower();
    if (direction == "left") {
        QString pos = "X" + QString::number(X - step);
        SendGcode("G01 " + pos);
    }
    else if (direction == "right") {
        QString pos = "X" + QString::number(X + step);
        SendGcode("G01 " + pos);
    }
    else if (direction == "forward") {
        QString pos = "Y" + QString::number(Y + step);
        SendGcode("G01 " + pos);
    }
    else if (direction == "backward") {
        QString pos = "Y" + QString::number(Y - step);
        SendGcode("G01 " + pos);
    }
    else if (direction == "up") {
        QString pos = "Z" + QString::number(Z + step);
        SendGcode("G01 " + pos);
    }
    else if (direction == "down") {
        QString pos = "Z" + QString::number(Z - step);
        SendGcode("G01 " + pos);
    }
}

void Robot::MovePoint(QVector3D point)
{
    Move(point.x(), point.y(), point.z());
}

void Robot::SetRobotModel(QString robot)
{
    if (robot != robotModel)
    {
        timingRates = FirmwareMotion::defaults(FirmwareMotion::model(robot));
        F = timingRates.f;
        A = timingRates.a;
        J = timingRates.j;
        S = timingRates.s;
        E = timingRates.e;
        legacyAccel = A;
        legacyBegin = S;
    }
    robotModel = robot;
}

bool Robot::checkJoggingCmd(QString cmd)
{
    QRegularExpression re("^\\s*jogging\\s*\\(\\s*([+-]?\\d+(?:\\.\\d+)?)\\s*,\\s*([+-]?\\d+(?:\\.\\d+)?)\\s*,\\s*([+-]?\\d+(?:\\.\\d+)?)\\s*\\)\\s*$");

    QRegularExpressionMatch match = re.match(cmd);
    if (!match.hasMatch()) {
        // The format is invalid.
        return false;
    }

    // Convert a successful match to a floating-point value.
    float x = match.captured(1).toDouble();
    float y = match.captured(2).toDouble();
    float z = match.captured(3).toDouble();

    StepVector.setX(x);
    StepVector.setY(y);
    StepVector.setZ(z);

    return true;
}



void Robot::ProcessNextMove()
{
    if (IsGcodeDone == false || StepVector == QVector3D(0,0,0))
        return;

    QVector3D desPoint = StepVector + QVector3D(X, Y, Z);
    MovePoint(desPoint);
}
