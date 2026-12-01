#include "GScriptObjectSource.h"
#include <stdexcept>
#include "GcodeScript.h"
#include "GScriptSyntax.h"
#include "CellRecovery.h"
#include "CloudPointMapper.h"
#include "PluginExtensionRegistry.h"
#include "VariableManager.h"
#include "VisionScriptBridge.h"
#include <QTimer>
#include <QDir>
#include <QStandardPaths>
#include <QDateTime>
#include <QJsonDocument>
#include <QUuid>
#include <cmath>
#include <limits>
#include <stdexcept>
using GScriptSyntax::stripInlineComment;
namespace { constexpr float NULL_NUMBER = -6789; }

namespace { std::atomic<quint64> nextId{1};
quint64 nextVisionRequestId() { return nextId.fetch_add(1, std::memory_order_relaxed); } }

bool GcodeScript::findExeGcodeAndTransmit()
{
    currentGcodeEditorCursor = gcodeOrder;

    if (elapsedTimer.restart() > 50 && gcodeList.count() > 1)
        emit Moved(currentGcodeEditorCursor);

    prepareCurrentLine();

    if (shouldSkipLine()) return false;
    const QString first = currentLine.section(' ', 0, 0).toUpper();
    if (QRegularExpression("^(G[0-9]+|M[0-9]+|ROBOT[0-9]+|CONVEYOR[0-9]+|ENCODER[0-9]+|SLIDER[0-9]+|DEVICE[0-9]+|SYNC)$")
            .match(first).hasMatch() && first != "M98")
        collapseGcodeLine();
    if (!isRunning) return true;

//    processVARIABLE();

    // Existing user-defined functions retain precedence over primitives.
    const auto direct = GScriptSyntax::directCallStart(currentLine);
    const auto name = direct.captured(1);
    if (!name.isEmpty() && !functionDefinitions.contains(name.toUpper()) && GScriptAnalyzer::isPrimitive(name)) {
        const int open = direct.capturedEnd() - 1;
        if (!GScriptSyntax::endsWithCall(currentLine, open)) {
            faultExecution("A direct call must be a complete statement.");
            return true;
        }
        // Both syntaxes use the same argument handling and dispatch path.
        auto canonical = name.toLower();
        canonical.remove('_');
        const auto call = currentLine.mid(open);
        const bool bare = GScriptSyntax::isBareLegacyPrimitive(canonical) ||
            (canonical == "clearobjects" && call.mid(1, call.lastIndexOf(')') - 1).trimmed().isEmpty());
        currentLine = "M98 P" + name + (bare ? QString() : call);
    }

    // Cache string operations for better performance
    QStringList valuePairs = currentLine.split(' ', Qt::SkipEmptyParts);
    QString transmitGcode = currentLine;

    QString shortcutGcode;
    if (tryGenerateMoveShortcut(valuePairs, shortcutGcode)) {
        currentLine = shortcutGcode;
        valuePairs = currentLine.split(' ', Qt::SkipEmptyParts);
        transmitGcode = shortcutGcode;
    }

    const int valuePairsSize = valuePairs.size();

    if (valuePairsSize > 1 && isExplicitDeviceToken(valuePairs.first())) {
        handleSENT_TO_DEVICE(valuePairs, 0);
        return true;
    }

    if (isFunctionCall(currentLine)) {
        QStringList arguments;
        const QString name = parseFunctionCall(currentLine, arguments);
        return callFunction(name, arguments);
    }

    for (int i = 0; i < qMin(1, valuePairsSize); i++)
    {
        // Skip empty tokens (already handled by Qt::SkipEmptyParts above)
        const QString& currentToken = valuePairs[i];  // Use reference to avoid copy
        const QString currentCommand = currentToken.toUpper();

        //------------ VARIABLE ------------

        // #100 = 2
        // #100 = #100 + 2
        // #100 = #101 - #102

        if (!currentToken.isEmpty() && currentToken[0] == '#' && valuePairsSize > (i + 2))
        {
            if (valuePairs[i + 1] == "=")
            {
                QString rightExpression = currentLine.mid(currentLine.indexOf('=') + 1).trimmed();

                // Try treat right side as a function call first
                QStringList arguments;
                QString functionName = parseFunctionCall(rightExpression, arguments);
                if (!functionName.isEmpty())
                {
                    if (!functionDefinitions.contains(functionName))
                    {
                        preprocessGcodeScript();
                    }
                    if (functionDefinitions.contains(functionName))
                    {
                        // Handle function call with return value assignment
                        QString varName = currentToken.mid(1); // Remove #
                        callFunction(functionName, arguments, varName);
                        return false;
                    }
                }

                // Handle regular variable assignment
                if(valuePairs[i + 2].contains(".Map("))
                {
                    if (!rightExpression.isEmpty() && rightExpression[0] == '#')
                    {
                        QString matrix;
                        QString point;

                        int mapIndex = rightExpression.indexOf(".Map(");
                        int pointIndex = rightExpression.indexOf('(', mapIndex);
                        int pointIndex2 = rightExpression.indexOf(')', pointIndex);

                        if (pointIndex != -1)
                        {
                            matrix = rightExpression.mid(0, mapIndex);
                            point = rightExpression.mid(pointIndex + 1, pointIndex2 - pointIndex - 1);
                        }

                        if (matrix != "" && point != "")
                        {
                            QString matrixName = matrix;
                            QString pointName = point;
                            QStringList paras = pointName.split(',');
                            QVariant matrixVar = getValueAsQVariant(matrixName);
                            QPointF point;

                            // Robustly parse Map arguments: support variables and numeric expressions
                            QStringList args = splitArgsRespectingParens(pointName);
                            if (args.size() >= 2)
                            {
                                // Evaluate each component separately to allow '#var', literals, or expressions
                                QString xs = calculateExpressions(args[0]).trimmed();
                                QString ys = calculateExpressions(args[1]).trimmed();
                                point.setX(xs.toFloat());
                                point.setY(ys.toFloat());
                            }
                            else if (!pointName.isEmpty() && pointName[0] == '#')
                            {
                                if (pointName.contains("."))
                                {
                                    bool result;
                                    pointName.split('.')[1].toInt(&result);
                                    if (result == true)
                                    {
                                        point.setX(getValueAsQVariant(pointName + ".X").toFloat());
                                        point.setY(getValueAsQVariant(pointName + ".Y").toFloat());
                                    }
                                    else
                                    {
                                        // Try direct scalar variables
                                        point.setX(getValueAsQVariant(pointName).toFloat());
                                        point.setY(0.0);
                                    }
                                }
                                else
                                {
                                    QVariant pv = getValueAsQVariant(pointName);
                                    if (pv.canConvert<QPointF>())
                                        point = pv.value<QPointF>();
                                    else
                                    {
                                        // Fallback: try separate .X/.Y
                                        point.setX(getValueAsQVariant(pointName + ".X").toFloat());
                                        point.setY(getValueAsQVariant(pointName + ".Y").toFloat());
                                    }
                                }
                            }
                            else if (paras.count() > 1)
                            {
                                point.setX(calculateExpressions(paras[0]).toFloat());
                                point.setY(calculateExpressions(paras[1]).toFloat());
                            }
                            if (matrixVar.canConvert<QTransform>())
                            {
                                QTransform matrix = matrixVar.value<QTransform>();

                                point = matrix.map(point);

                                QString varName = currentToken.mid(1);
                                saveVariable(varName, point);

                                gcodeOrder++;
                                return false;
                            }
                            else if (matrixVar.canConvert<QMatrix>())
                            {
                                QMatrix matrix = matrixVar.value<QMatrix>();

                                point = matrix.map(point);

                                QString varName = currentToken.mid(1);
                                saveVariable(varName, point);

                                gcodeOrder++;
                                return false;
                            }
                            else if (matrixVar.canConvert<std::vector<double>>()) {
                                std::vector<double> matrixArray = matrixVar.value<std::vector<double>>();
                                if (matrixArray.size() == 9) {
                                    cv::Mat transformMatrix = cv::Mat(matrixArray).reshape(1, 3);
                                    // Convert QPointF to cv::Point2f.
                                    cv::Point2f cvInputPoint(point.x(), point.y());

                                    // Build the input point array.
                                    std::vector<cv::Point2f> inputPoints;
                                    inputPoints.push_back(cvInputPoint);

                                    // Allocate the output point array.
                                    std::vector<cv::Point2f> outputPoints;

                                    // Apply the perspective transformation.
                                    cv::perspectiveTransform(inputPoints, outputPoints, transformMatrix);

                                    // Retrieve the transformed point.
                                    cv::Point2f cvOutputPoint = outputPoints[0];

                                    // Convert cv::Point2f back to QPointF.
                                    QPointF outputPoint(cvOutputPoint.x, cvOutputPoint.y);

                                    QString varName = currentToken.mid(1);
                                    saveVariable(varName, outputPoint);

                                    gcodeOrder++;
                                    return false;
                                }
                            }
                            else if (matrixVar.type() == QVariant::String) {
                                // Try to parse "m11,m12,m21,m22,dx,dy"
                                QString s = matrixVar.toString().trimmed();
                                QStringList parts = s.split(',');
                                if (parts.size() == 6) {
                                    bool ok[6] = {false,false,false,false,false,false};
                                    double a = parts[0].toDouble(&ok[0]);
                                    double b = parts[1].toDouble(&ok[1]);
                                    double c = parts[2].toDouble(&ok[2]);
                                    double d = parts[3].toDouble(&ok[3]);
                                    double tx= parts[4].toDouble(&ok[4]);
                                    double ty= parts[5].toDouble(&ok[5]);
                                    if (ok[0]&&ok[1]&&ok[2]&&ok[3]&&ok[4]&&ok[5]) {
                                        QTransform matrix(a,b,0,
                                                          c,d,0,
                                                          tx,ty,1);
                                        point = matrix.map(point);

                                        QString varName = currentToken.mid(1);
                                        saveVariable(varName, point);

                                        gcodeOrder++;
                                        return false;
                                    }
                                }
                            }
                        }
                    }
                }
                if (rightExpression.contains("#GetObjectInArea"))
                {
                    QRegularExpressionMatch match = objectInAreaRegex.match(rightExpression);

                    if (match.hasMatch()) {
                        QString ref = match.captured(1);
                        QStringList paras = ref.split(',');
                        QString trackingID = paras.at(0).trimmed();
                        QStringList pair1 = paras.at(1).trimmed().split('=');
                        QStringList pair2 = paras.at(2).trimmed().split('=');

                        QString avaible_list = valuePairs[0];

                        float min = pair1.at(1).toFloat();
                        float max = pair2.at(1).toFloat();

                        int index = 0;

                        bool isXdirection = false;

                        if (ref.contains("X_MIN") && ref.contains("X_MAX"))
                        {
                            isXdirection = true;
                        }

                        transmitDeviceId = QString("tracking") + trackingID;
                        emit GetObjectsRequest(trackingID.toInt(), avaible_list, min, max, isXdirection);

                        gcodeOrder++;
                        return true;
                    }
                }
                else
                {
                    if (currentLine.contains("IsPicked"))
                    {
                        emit ChangeExternalVariable(currentLine);
                    }
                    return handleVARIABLE(valuePairs, i);

                }

            }

        }

        //------------ GOTO -----------

        if (currentCommand == "GOTO" && valuePairsSize > (i + 1))
        {
            return handleGOTO(valuePairs, i);
        }

        // --------------- JUMP (named label) ---------------------
        if (currentCommand == "JUMP" && valuePairsSize > (i + 1))
        {
            return handleJUMP(valuePairs, i);
        }

        // --------------- LABEL (no-op at runtime) ---------------------
        if (currentCommand == "LABEL")
        {
            gcodeOrder++;
            return false;
        }

        // --------------- IF-ELIF-ELSE-ENDIF ---------------------
        if (currentCommand == "IF")
        {
            return handleIF(valuePairs, i);
        }

        // --------------- ELIF ---------------------
        if (currentCommand == "ELIF")
        {
            return handleELIF(valuePairs, i);
        }

        // --------------- ELSE ---------------------
        if (currentCommand == "ELSE")
        {
            return handleELSE(valuePairs, i);
        }

        // --------------- ENDIF ---------------------
        if (currentCommand == "ENDIF")
        {
            return handleENDIF(valuePairs, i);
        }

        // --------------- FOR LOOPS ---------------------
        if (currentCommand == "FOR" && valuePairsSize > (i + 1))
        {
            return handleFOR(valuePairs, i);
        }

        // --------------- ENDFOR ---------------------
        if (currentCommand == "ENDFOR")
        {
            return handleENDFOR(valuePairs, i);
        }

        if (currentCommand == "WHILE")
            return handleWHILE(valuePairs, i);

        if (currentCommand == "ENDWHILE")
            return handleENDWHILE(valuePairs, i);

        if (currentCommand == "BREAK")
            return handleBREAK();

        if (currentCommand == "CONTINUE")
            return handleCONTINUE();

        if (currentCommand == "SWITCH")
            return handleSWITCH(valuePairs, i);

        if (currentCommand == "CASE")
            return handleCASE(valuePairs, i);

        if (currentCommand == "DEFAULT")
            return handleDEFAULT();

        if (currentCommand == "ENDSWITCH")
            return handleENDSWITCH();

        // --------------- FUNCTION DECLARATION ---------------------
        if (currentCommand == "FUNCTION" && valuePairsSize > (i + 1))
        {
            return handleFUNCTION(valuePairs, i);
        }

        // --------------- ENDFUNCTION ---------------------
        if (currentCommand == "ENDFUNCTION")
        {
            return handleENDFUNCTION(valuePairs, i);
        }

        // --------------- RETURN ---------------------
        if (currentCommand == "RETURN")
        {
            return handleRETURN(valuePairs, i);
        }

        if (currentCommand == "LOCAL")
            return handleLOCAL(valuePairs, i);

        // --------------- DEFINE SUBPROGRAM ------

        // N15 O2000
        // ....
        // N45 M99

        if (!currentCommand.isEmpty() && currentCommand[0] == 'O')
        {
            return handleDEFINE_SUBPROGRAM(valuePairs, i);
        }

        // --------------- CALL SUBPROGRAM --------

        // N50 M98 P2000



        if (currentCommand == "M98" && valuePairsSize > (i + 1))
        {
            QRegularExpressionMatch match = m98Regex.match(currentLine);

            if (match.hasMatch()) {
                QString functionName = match.captured(1);
                QString params = match.captured(2);

                if (!functionName.isEmpty() && functionName.at(0).toUpper() == 'P')
                    functionName.remove(0, 1);

                // Function names accept legacy underscore aliases (for example
                // send_gcode), but argument identifiers must remain untouched.
                functionName.remove('_');
                functionName = functionName.toLower();

                QStringList paramList;

                if (!params.isEmpty()) {
                    paramList = splitArgsRespectingParens(params);
                    for (QString &param : paramList) {
                        param = param.trimmed();
                    }
                }

                auto identifierParameter = [](QString value) {
                    value = value.trimmed();
                    if (value.size() >= 2 &&
                        ((value.startsWith('"') && value.endsWith('"')) ||
                         (value.startsWith('\'') && value.endsWith('\'')))) {
                        value = value.mid(1, value.size() - 2);
                    }
                    if (value.startsWith('#'))
                        value.remove(0, 1);
                    return value.trimmed();
                };

                auto textParameter = [this, &identifierParameter](QString value) {
                    value = value.trimmed();
                    if (value.size() >= 2 &&
                        ((value.startsWith('"') && value.endsWith('"')) ||
                         (value.startsWith('\'') && value.endsWith('\'')))) {
                        return value.mid(1, value.size() - 2);
                    }
                    if (value.startsWith('#')) {
                        // Use the expression resolver so vector/point members
                        // such as #Position.X are printable too.
                        return calculateExpressions(value).trimmed();
                    }
                    return value;
                };

                auto numericParameter = [this](const QString& value, double fallback) {
                    bool ok = false;
                    const double result = calculateExpressions(value).trimmed().toDouble(&ok);
                    return ok ? result : fallback;
                };

                auto integerParameter = [&](const QString& value, int minimum, int maximum) {
                    const double result = numericParameter(value, std::numeric_limits<double>::quiet_NaN());
                    if (!std::isfinite(result) || result < minimum || result > maximum || result != std::floor(result))
                        throw std::runtime_error("Object IDs and lease values must be bounded integers.");
                    return int(result);
                };

                // One script entry point, explicit source and owner-bound result.
                // Existing vision*/claimObject commands remain compatibility adapters.
                if (functionName == "objectclaim" || functionName == "objectrelease" ||
                    functionName == "objectcomplete") {
                    const bool claim = functionName == "objectclaim";
                    GScriptObjectSource::Source source;
                    if (paramList.size() < 2 || !GScriptObjectSource::parse(textParameter(paramList[0]), source)) {
                        faultExecution("Object source must be camera:<id> or tracking:<id>.", false); return true;
                    }
                    const QString result = identifierParameter(paramList[1]);
                    if (!QRegularExpression("^[A-Za-z_][A-Za-z0-9_]*(?:\\.[A-Za-z_][A-Za-z0-9_]*)*$").match(result).hasMatch()) {
                        faultExecution("Object result must be a variable prefix.", false); return true;
                    }
                    const QString endpoint = source.canonical;
                    if (claim) {
                        const int count = paramList.size();
                        if ((source.backend == GScriptObjectSource::Source::Camera && (count < 2 || count > 5)) ||
                            (source.backend == GScriptObjectSource::Source::Tracking && (count < 6 || count > 8))) {
                            faultExecution("Camera claim expects source, result[, algorithm, class, lease]; tracking claim expects source, result, minX, maxX, minY, maxY[, type, lease].", false); return true;
                        }
                        saveRuntimeVariable(result + ".Source", endpoint);
                        saveRuntimeVariable(result + ".SessionOwner", detectorOwner);
                        saveRuntimeVariable(result + ".Token", QString());
                        saveRuntimeVariable(result + ".UID", -1);
                        if (source.backend == GScriptObjectSource::Source::Camera) {
                            functionName = "visionclaim";
                            paramList[0] = source.id;
                        } else {
                            functionName = "claimobject";
                            paramList[0] = source.id;
                            paramList.insert(2, "\"" + detectorOwner + "\"");
                        }
                    } else {
                        if (paramList.size() != 2 ||
                            getValueAsQVariant("#" + result + ".Source").toString() != endpoint ||
                            getValueAsQVariant("#" + result + ".SessionOwner").toString() != detectorOwner ||
                            !getValueAsQVariant("#" + result + ".Found").toBool()) {
                            faultExecution("Object result belongs to another source/run, or no object was claimed.", false); return true;
                        }
                        const bool complete = functionName == "objectcomplete";
                        saveRuntimeVariable(result + ".Found", false);
                        if (source.backend == GScriptObjectSource::Source::Camera) {
                            functionName = complete ? "visioncomplete" : "visionrelease";
                            paramList = {source.id, "#" + result + ".Token"};
                        } else {
                            functionName = complete ? "completeobject" : "releaseobject";
                            paramList = {source.id, "#" + result + ".UID", "\"" + detectorOwner + "\""};
                        }
                    }
                }

                if(functionName.startsWith("pocket")) {
                    const bool frame=functionName=="pocketframe", setup=functionName=="pocketsetup", claim=functionName=="pocketclaim", refresh=functionName=="pocketrefresh", status=functionName=="pocketstatus";
                    const QHash<QString,int> counts{{"pocketsetup",12},{"pocketframe",14},{"pocketclaim",9},{"pocketrefresh",3},{"pocketcomplete",2},{"pocketrelease",2},{"pocketarm",1},{"pocketclear",1},{"pocketstatus",2}};
                    if(!counts.contains(functionName) || paramList.size()!=counts[functionName]) {faultExecution("Invalid pocket command argument count",false);return true;}
                    const auto name=textParameter(paramList[0]);QVariantMap arguments;
                    if(setup) {
                        const QStringList keys{"trackingId","pitch","datum","x","y","z","dx","dy","dz","travel","maxSpeed"};
                        for(int i=0;i<keys.size();++i) arguments[keys[i]]=numericParameter(paramList[i+1],std::numeric_limits<double>::quiet_NaN());
                    }
                    if(frame) {
                        arguments["robot"]=textParameter(paramList[1]);QJsonArray origin,rotation;
                        for(int i=2;i<14;++i) {const double n=numericParameter(paramList[i],std::numeric_limits<double>::quiet_NaN());if(!std::isfinite(n)){faultExecution("Pocket frame must be finite",false);return true;}if(i<5)origin.append(n);else rotation.append(n);}
                        arguments["transform"]=QJsonObject{{"origin",origin},{"rotation",rotation}}.toVariantMap();
                    }
                    if(claim) {
                        arguments["robot"]=textParameter(paramList[2]);const QStringList keys{"minX","maxX","minY","maxY","leadMs","leaseMs"};
                        for(int i=0;i<keys.size();++i) arguments[keys[i]]=numericParameter(paramList[i+3],std::numeric_limits<double>::quiet_NaN());
                    }
                    if(refresh || functionName=="pocketcomplete" || functionName=="pocketrelease") arguments["token"]=textParameter(paramList[1]);
                    detectorResultTarget=(claim||refresh||status)?identifierParameter(paramList[refresh?2:1]):QString();
                    if(!detectorResultTarget.isEmpty() && !QRegularExpression("^[A-Za-z_][A-Za-z0-9_]*(?:\\.[A-Za-z_][A-Za-z0-9_]*)*$").match(detectorResultTarget).hasMatch()) {faultExecution("Pocket result must be a variable prefix",false);return true;}
                    if(claim||refresh||status) {const auto empty=VisionScriptBridge::emptyResult();for(auto it=empty.cbegin();it!=empty.cend();++it)saveRuntimeVariable(detectorResultTarget+"."+it.key(),it.value());}
                    detectorRequestId=nextVisionRequestId();transmitDeviceId="objectdetector";transmitMsg="M98 P"+functionName;++pendingResponseToken;++gcodeOrder;
                    startPendingResponseTimeout(transmitDeviceId,transmitMsg,2000);emit DetectorRequest(detectorRequestId,detectorOwner,functionName,name,arguments);return true;
                }

                if(functionName=="visionprofile" || functionName=="visionmove" || functionName=="visionroute")
                {
                    const bool route = functionName=="visionroute";
                    if(paramList.size()!=(route?10:3)){faultExecution("Expected camera, robot and result, or camera, token and stage",false);return true;}
                    const bool profile=functionName=="visionprofile";
                    auto literal=[&](const QString& word){return word.startsWith('#')?getValueAsQVariant(word).toString():textParameter(word);};
                    QVariantMap args;
                    if (route) {
                        detectorResultTarget.clear();
                        args["robot"] = literal(paramList[1]);
                        const QStringList fields{"Hover","TravelFeed","ContactFeed","W","offsetX","offsetY","offsetZ","Rotate"};
                        for (int i=0;i<fields.size();++i)
                            args[fields[i]]=numericParameter(paramList[i+2],std::numeric_limits<double>::quiet_NaN());
                    } else if(profile){
                        args["robot"]=literal(paramList[1]);
                        detectorResultTarget=identifierParameter(paramList[2]);
                        if(!QRegularExpression("^[A-Za-z_][A-Za-z0-9_]*$").match(detectorResultTarget).hasMatch()){faultExecution("Invalid pick profile variable",false);return true;}
                    }else{
                        detectorResultTarget.clear();
                        args["token"]=literal(paramList[1]);args["stage"]=literal(paramList[2]);
                    }
                    detectorRequestId=nextVisionRequestId();transmitDeviceId="objectdetector";
                    transmitMsg="M98 P"+functionName;++pendingResponseToken;++gcodeOrder;
                    startPendingResponseTimeout(transmitDeviceId,transmitMsg,2000);
                    emit DetectorRequest(detectorRequestId,detectorOwner,functionName,literal(paramList[0]),args);
                    return true;
                }
                if (QStringList{"visionread", "visionobject", "visionwait", "visionclaim", "visionrelease",
                                "visioncomplete", "visionstart", "visionstop", "visionpick", "visionrefresh", "visionconveyor", "visionrobotframe", "visionqueue", "visionqueuereset"}.contains(functionName))
                {
                    const bool frame=functionName=="visionrobotframe", queue=functionName=="visionqueue", resetQueue=functionName=="visionqueuereset";
                    const bool pick = functionName == "visionpick", refresh = functionName == "visionrefresh",
                               conveyor = functionName == "visionconveyor";
                    const bool read = functionName == "visionread", wait = functionName == "visionwait",
                               claim = functionName == "visionclaim" || pick;
                    const bool object = functionName == "visionobject";
                    const bool target = read || wait || claim || object || refresh;
                    const bool control = functionName == "visionstart" || functionName == "visionstop";
                    const int minimum = frame ? 14 : queue ? 4 : resetQueue ? 1 : pick ? 7 : conveyor ? 4 : control ? 1 : (wait || object || refresh) ? 3 : 2;
                    const int maximum = pick ? 12 : claim ? 5 : conveyor ? 6 : minimum;
                    if (paramList.size() < minimum || paramList.size() > maximum) {
                        faultExecution("Invalid Object Detector command argument count.", false); return true;
                    }
                    const auto detectorText = [this, &textParameter](const QString& value) {
                        return value.startsWith('#') ? getValueAsQVariant(value).toString()
                                                     : textParameter(value);
                    };
                    const auto camera = detectorText(paramList[0]);
                    QVariantMap arguments;
                    // Resolve tokens before clearing a reused destination such as #Pick.
                    if (refresh) arguments["token"] = detectorText(paramList[1]);
                    detectorResultTarget = target ? identifierParameter(paramList[(object || refresh) ? 2 : 1]) : QString();
                    if (target && !QRegularExpression("^[A-Za-z_][A-Za-z0-9_]*(?:\\.[A-Za-z_][A-Za-z0-9_]*)*$").match(detectorResultTarget).hasMatch()) {
                        faultExecution("Object Detector result must be a variable prefix, for example #Vision.", false); return true;
                    }
                    if (target) {
                        const auto empty = VisionScriptBridge::emptyResult();
                        for (auto it = empty.begin(); it != empty.end(); ++it)
                            saveRuntimeVariable(detectorResultTarget + "." + it.key(), it.value());
                    }
                    int timeout = 2000;
                    if (object) {
                        const double index = numericParameter(paramList[1], -1);
                        if (!std::isfinite(index) || index < 0 || index > 299 || index != std::floor(index)) {
                            faultExecution("visionObject index must be an integer from 0 to 299.", false); return true;
                        }
                        arguments["index"] = int(index);
                    }
                    if (wait) {
                        const double duration = numericParameter(paramList[2], -1);
                        if (!std::isfinite(duration) || duration < 1 || duration > 120000) {
                            faultExecution("visionWait timeout must be 1..120000 ms.", false); return true;
                        }
                        arguments["timeoutMs"] = int(duration);
                        timeout = int(duration) + 500;
                    }
                    if (claim) {
                        const int base = pick ? 7 : 2;
                        arguments["algorithm"] = paramList.size() > base ? detectorText(paramList[base]) : "Blob";
                        const double type = paramList.size() > base + 1 ? numericParameter(paramList[base + 1], -2) : -1;
                        const double lease = paramList.size() > base + 2 ? numericParameter(paramList[base + 2], -1) : 5000;
                        if (!std::isfinite(type) || type < -1 || type > 10000 || type != std::floor(type) ||
                            !std::isfinite(lease) || lease < 100 || lease > 30000) {
                            faultExecution("visionClaim expects classId -1..10000 and lease 100..30000 ms.", false); return true;
                        }
                        arguments["classId"] = int(type); arguments["leaseMs"] = int(lease);
                    }
                    if (pick) {
                        arguments["robot"] = detectorText(paramList[2]);
                        const double lead=paramList.size()>10?numericParameter(paramList[10],-1):0;
                        if(!std::isfinite(lead)||lead<0||lead>30000){faultExecution("Pick lead time must be 0..30000 ms",false);return true;}
                        arguments["leadMs"]=lead;
                        arguments["anglePolicy"]=paramList.size()>11?integerParameter(paramList[11],0,2):0;
                        const QStringList names{"minX", "maxX", "minY", "maxY"};
                        for (int n = 0; n < 4; ++n) {
                            const double value = numericParameter(paramList[n + 3], std::numeric_limits<double>::quiet_NaN());
                            if (!std::isfinite(value)) { faultExecution("Pick bounds must be finite mm coordinates", false); return true; }
                            arguments[names[n]] = value;
                        }
                        if (arguments["minX"].toDouble() > arguments["maxX"].toDouble() ||
                            arguments["minY"].toDouble() > arguments["maxY"].toDouble()) {
                            faultExecution("Pick zone minimum must not exceed maximum", false); return true;
                        }
                    }
                    if (conveyor) {
                        const double tracking = numericParameter(paramList[1], -2);
                        const double dx = numericParameter(paramList[2], std::numeric_limits<double>::quiet_NaN());
                        const double dy = numericParameter(paramList[3], std::numeric_limits<double>::quiet_NaN());
                        if (!std::isfinite(tracking) || tracking < -1 || tracking > 999 || tracking != std::floor(tracking) ||
                            !std::isfinite(dx) || !std::isfinite(dy)) {
                            faultExecution("visionConveyor expects tracking ID (-1 for stationary) and direction X/Y", false); return true;
                        }
                        const double latency=paramList.size()>4?numericParameter(paramList[4],-1):0;
                        if(!std::isfinite(latency)||latency<0||latency>1000){faultExecution("Camera latency must be 0–1000 ms",false);return true;}
                        const double dz=paramList.size()>5?numericParameter(paramList[5],std::numeric_limits<double>::quiet_NaN()):0;
                        if(!std::isfinite(dz)){faultExecution("Conveyor direction Z must be finite",false);return true;}
                        arguments["directionZ"]=dz;
                        arguments["latencyMs"]=latency;
                        arguments["trackingId"] = int(tracking); arguments["directionX"] = dx; arguments["directionY"] = dy;
                    }
                    if(frame) {
                        arguments["robot"]=detectorText(paramList[1]);
                        QJsonArray origin,rotation;
                        for(int i=2;i<14;++i) {
                            const double value=numericParameter(paramList[i],std::numeric_limits<double>::quiet_NaN());
                            if(!std::isfinite(value)) {faultExecution("Robot frame coordinates must be finite",false);return true;}
                            if(i<5) origin.append(value);else rotation.append(value);
                        }
                        arguments["transform"]=QJsonObject{{"origin",origin},{"rotation",rotation}}.toVariantMap();
                    }
                    if(queue) {
                        const double travel=numericParameter(paramList[1],-1),age=numericParameter(paramList[2],-1),merge=numericParameter(paramList[3],-1);
                        if(!std::isfinite(travel)||travel<10||travel>100000||!std::isfinite(age)||age<1000||age>600000||age!=std::floor(age)||!std::isfinite(merge)||merge<.1||merge>50) {
                            faultExecution("visionQueue expects travel 10..100000 mm, age 1000..600000 ms, identity tolerance 0.1..50 mm",false);return true;
                        }
                        arguments["travelMm"]=travel;arguments["maxAgeMs"]=int(age);arguments["mergeMm"]=merge;
                    }
                    if (!target && !control && !conveyor && !frame && !queue && !resetQueue) arguments["token"] = detectorText(paramList[1]);
                    detectorRequestId = nextVisionRequestId();
                    transmitDeviceId = "objectdetector";
                    transmitMsg = "M98 P" + functionName;
                    ++pendingResponseToken;
                    ++gcodeOrder;
                    startPendingResponseTimeout(transmitDeviceId, transmitMsg, timeout);
                    emit DetectorRequest(detectorRequestId, detectorOwner, functionName, camera, arguments);
                    return true;
                }

                if (functionName == "send" || functionName == "sendgcode")
                {
                    if (paramList.size() < 2 || paramList.size() > 4) {
                        faultExecution("send requires: deviceId, command[, responseVariable[, timeoutMs]].");
                        return true;
                    }

                    const QString deviceId = textParameter(paramList[0]);
                    const QString command = textParameter(paramList[1]);
                    const QString responseVariable = paramList.size() > 2
                        ? identifierParameter(paramList[2]) : QString();
                    const double duration = paramList.size() > 3 ? numericParameter(paramList[3], -1) : 120000;
                    if (!std::isfinite(duration) || duration < 10 || duration > 86400000) {
                        faultExecution("send timeout must be 10..86400000 ms.");
                        return true;
                    }
                    const int timeoutMs = int(duration);
                    gcodeOrder++;
                    beginDeviceRequest(deviceId, command, timeoutMs, responseVariable);
                    return true;
                }

                if (functionName == "atomicadd") {
                    static const QRegularExpression variable(R"rx(^#[A-Za-z_0-9][A-Za-z0-9_.]*$)rx");
                    if (paramList.size() != 2 || !variable.match(paramList[0]).hasMatch()) {
                        faultExecution("atomicAdd requires #shared, delta.");
                        return true;
                    }
                    const auto target = identifierParameter(paramList[0]);
                    if ((!callStack.isEmpty() && callStack.top().locals.contains(target)) ||
                        !VariableManager::instance().addNumberScoped(ProjectName, target,
                            numericParameter(paramList[1], std::numeric_limits<double>::quiet_NaN()))) {
                        faultExecution("atomicAdd requires an initialized shared numeric variable and a valid delta.");
                        return true;
                    }
                    gcodeOrder++;
                    return false;
                }

                if (functionName == "compareexchange") {
                    static const QRegularExpression variable(R"rx(^#[A-Za-z_][A-Za-z0-9_.]*$)rx");
                    if (paramList.size() != 4 || !variable.match(paramList[0].trimmed()).hasMatch() ||
                        !variable.match(paramList[3].trimmed()).hasMatch()) {
                        faultExecution("compareExchange requires #shared, expected, desired, #changed.");
                        return true;
                    }
                    const QString shared = identifierParameter(paramList[0]);
                    const QString changed = identifierParameter(paramList[3]);
                    if ((!callStack.isEmpty() && callStack.top().locals.contains(shared)) ||
                        VariableManager::scopedKey(ProjectName, shared) == VariableManager::scopedKey(ProjectName, changed)) {
                        faultExecution("compareExchange requires a shared variable and a distinct result variable.");
                        return true;
                    }
                    const QString expected = calculateExpressions(paramList[1]);
                    const QString desired = calculateExpressions(paramList[2]);
                    const bool exchanged = VariableManager::instance().compareExchangeScoped(ProjectName, shared, expected, desired);
                    saveRuntimeVariable(changed, exchanged ? 1 : 0);
                    gcodeOrder++;
                    return false;
                }

                if (functionName == "assert")
                {
                    if (paramList.isEmpty() || paramList.size() > 2) {
                        faultExecution("assert requires: condition[, message].");
                        return true;
                    }
                    const bool passed = !qFuzzyIsNull(
                        static_cast<float>(numericParameter(paramList[0], 0.0)));
                    if (!passed) {
                        const QString message = paramList.size() > 1
                            ? textParameter(paramList[1]) : QStringLiteral("G-Script assertion failed.");
                        faultExecution(message.isEmpty()
                                           ? QStringLiteral("G-Script assertion failed.")
                                           : message,
                                       true);
                        return true;
                    }
                    gcodeOrder++;
                    return false;
                }

                if(functionName=="waitsignal"){
                    if(paramList.size()!=3){faultExecution("waitSignal expects signal name, state and timeout",false);return true;}
                    const QString name=paramList[0].startsWith('#')?getValueAsQVariant(paramList[0]).toString():textParameter(paramList[0]);
                    const auto state=numericParameter(paramList[1],-1);
                    if(!QRegularExpression("^[A-Za-z_][A-Za-z0-9_.]*$").match(name).hasMatch() || (state!=0 && state!=1)){
                        faultExecution("Invalid feedback signal or state",false);return true;
                    }
                    if(!getValueAsQVariant("#"+name).isValid()){faultExecution("Feedback signal has no reading: "+name,false);return true;}
                    paramList=QStringList{"#"+name+" == "+QString::number(int(state)),paramList[2],"10","Feedback timeout: "+name};
                    functionName="waituntil";
                }
                if (functionName == "waituntil")
                {
                    if (paramList.size() < 2 || paramList.size() > 5) {
                        faultExecution("waitUntil requires: condition, timeoutMs[, pollMs[, message[, resultVariable]]].");
                        return true;
                    }

                    const double timeout = numericParameter(paramList[1], -1);
                    const double poll = paramList.size() > 2 ? numericParameter(paramList[2], -1) : 20;
                    if (!std::isfinite(timeout) || timeout < 1 || timeout > 86400000 ||
                        !std::isfinite(poll) || poll < 5 || poll > 1000) {
                        faultExecution("waitUntil requires timeout 1..86400000 ms and poll 5..1000 ms.");
                        return true;
                    }
                    pendingConditionResult.clear();
                    if (paramList.size() == 5) {
                        static const QRegularExpression variable(R"rx(^#[A-Za-z_][A-Za-z0-9_.]*$)rx");
                        if (!variable.match(paramList[4].trimmed()).hasMatch()) {
                            faultExecution("waitUntil result must be a #variable.");
                            return true;
                        }
                        pendingConditionResult = identifierParameter(paramList[4]);
                        saveRuntimeVariable(pendingConditionResult, 0);
                    }
                    pendingConditionExpression = paramList[0].trimmed();
                    pendingConditionTimeoutMs = int(timeout);
                    pendingConditionPollMs = int(poll);
                    pendingConditionMessage = paramList.size() > 3 ? textParameter(paramList[3]) : QString();
                    pendingConditionToken = ++pendingResponseToken;
                    pendingConditionTimer.restart();
                    publishExecutionVariable("ActiveCondition", pendingConditionExpression);
                    setExecutionState(
                        ExecutionState::WaitingForCondition,
                        QString("Waiting for condition (timeout %1 ms)")
                            .arg(pendingConditionTimeoutMs));
                    gcodeOrder++;
                    QTimer::singleShot(0, this, &GcodeScript::pollPendingCondition);
                    return true;
                }

                // Unified handling: M98 PupdateTracking / PupdateTracking(0)
                if (functionName.startsWith("updatetracking"))
                {
                    int trackingId = 0;
                    if (!paramList.isEmpty()) {
                        trackingId = static_cast<int>(numericParameter(paramList.first(), 0));
                    } else {
                        // Support numeric suffix: PupdateTracking0
                        QRegularExpression rx("^updatetracking(\\d+)$");
                        QRegularExpressionMatch mm = rx.match(functionName);
                        if (mm.hasMatch()) trackingId = mm.captured(1).toInt();
                    }

                    transmitDeviceId = QString("tracking") + QString::number(trackingId);
                    transmitMsg = "M98 PupdateTracking";
                    pendingResponseToken++;
                    emit UpdateTrackingRequest(trackingId);
                    startPendingResponseTimeout(transmitDeviceId, transmitMsg, 1500);

                    gcodeOrder++;
                    return true;
                }

                // Unified handling: M98 PcaptureAndDetect / PcaptureAndDetect(0)
                if (functionName.startsWith("captureanddetect"))
                {
                    int trackingId = 0;
                    if (!paramList.isEmpty()) {
                        trackingId = static_cast<int>(numericParameter(paramList.first(), 0));
                    }

                    // Per-run routing state; it must not survive an application restart.
                    saveRuntimeVariable("Camera.TrackingID", trackingId);

                    transmitDeviceId = QString("vision") + QString::number(trackingId);
                    transmitMsg = "M98 PcaptureAndDetect";
                    pendingResponseToken++;
                    expectedVisionRequestId = nextVisionRequestId();
                    emit CaptureAndDetectRequest(expectedVisionRequestId, trackingId);
                    startPendingResponseTimeout(transmitDeviceId, transmitMsg, 5000);
                    gcodeOrder++;
                    return true;
                }

                // M98 PclaimObject(trackingId, resultName, owner,
                //                      minX, maxX, minY, maxY[, type[, leaseMs]])
                if (functionName == "claimobject")
                {
                    if (paramList.size() < 7 || paramList.size() > 9) {
                        emit LogMessage("claimObject requires: trackingId, resultName, owner, minX, maxX, minY, maxY[, type[, leaseMs]].");
                        finishExecution(true, "Invalid claimObject parameters.", true);
                        return true;
                    }

                    const int trackingId = integerParameter(paramList[0], 0, 999);
                    const QString resultName = identifierParameter(paramList[1]);
                    const QString owner = textParameter(paramList[2]);
                    const double minX = numericParameter(paramList[3], std::numeric_limits<double>::quiet_NaN());
                    const double maxX = numericParameter(paramList[4], std::numeric_limits<double>::quiet_NaN());
                    const double minY = numericParameter(paramList[5], std::numeric_limits<double>::quiet_NaN());
                    const double maxY = numericParameter(paramList[6], std::numeric_limits<double>::quiet_NaN());
                    if (!std::isfinite(minX) || !std::isfinite(maxX) || !std::isfinite(minY) || !std::isfinite(maxY) ||
                        std::abs(minX) > 1e6 || std::abs(maxX) > 1e6 || std::abs(minY) > 1e6 || std::abs(maxY) > 1e6 ||
                        minX > maxX || minY > maxY) {
                        faultExecution("Tracking claim requires ordered, finite bounds in millimetres.", false); return true;
                    }
                    const int typeFilter = paramList.size() > 7
                        ? integerParameter(paramList[7], -1, 10000) : -1;
                    const int leaseMs = paramList.size() > 8
                        ? integerParameter(paramList[8], 100, 30000) : 30000;

                    if (owner.trimmed().isEmpty()) { faultExecution("Invalid tracking owner.", false); return true; }
                    transmitDeviceId = QString("tracking%1:%2").arg(trackingId).arg(owner);
                    transmitMsg = "M98 PclaimObject";
                    pendingResponseToken++;
                    emit ClaimObjectRequest(trackingId, resultName, owner,
                                            minX, maxX, minY, maxY,
                                            typeFilter, leaseMs);
                    startPendingResponseTimeout(transmitDeviceId, transmitMsg, 1500);
                    gcodeOrder++;
                    return true;
                }

                // M98 PreleaseObject(trackingId, uid, owner)
                if (functionName == "releaseobject")
                {
                    if (paramList.size() < 3) {
                        emit LogMessage("releaseObject requires: trackingId, uid, owner.");
                        finishExecution(true, "Invalid releaseObject parameters.", true);
                        return true;
                    }

                    const int trackingId = integerParameter(paramList[0], 0, 999);
                    const int uid = integerParameter(paramList[1], 0, std::numeric_limits<int>::max());
                    const QString owner = textParameter(paramList[2]);

                    if (owner.trimmed().isEmpty()) { faultExecution("Invalid tracking owner.", false); return true; }
                    transmitDeviceId = QString("tracking%1:%2").arg(trackingId).arg(owner);
                    transmitMsg = "M98 PreleaseObject";
                    pendingResponseToken++;
                    emit ReleaseObjectRequest(trackingId, uid, owner);
                    startPendingResponseTimeout(transmitDeviceId, transmitMsg, 1500);
                    gcodeOrder++;
                    return true;
                }

                // M98 PcompleteObject(trackingId, uid, owner)
                if (functionName == "completeobject")
                {
                    if (paramList.size() < 3) {
                        emit LogMessage("completeObject requires: trackingId, uid, owner.");
                        finishExecution(true, "Invalid completeObject parameters.", true);
                        return true;
                    }

                    const int trackingId = integerParameter(paramList[0], 0, 999);
                    const int uid = integerParameter(paramList[1], 0, std::numeric_limits<int>::max());
                    const QString owner = textParameter(paramList[2]);

                    if (owner.trimmed().isEmpty()) { faultExecution("Invalid tracking owner.", false); return true; }
                    transmitDeviceId = QString("tracking%1:%2").arg(trackingId).arg(owner);
                    transmitMsg = "M98 PcompleteObject";
                    pendingResponseToken++;
                    emit CompleteObjectRequest(trackingId, uid, owner);
                    startPendingResponseTimeout(transmitDeviceId, transmitMsg, 1500);
                    gcodeOrder++;
                    return true;
                }

                if (functionName == "beltata") {
                    if (!paramList.isEmpty()) { faultExecution("beltAtA takes no arguments."); return true; }
                    verifyingBeltA = true;
                    gcodeOrder++;
                    beginDeviceRequest(ActiveDevice, "Position", 3000);
                    return true;
                }
                const bool beltCycle = functionName == "beltcycle";
                if (beltCycle || functionName == "delay")
                {
                    if (paramList.size() != 1) {
                        emit LogMessage("delay requires exactly one duration in milliseconds.");
                        finishExecution(true, "Invalid delay parameters.", true);
                        return true;
                    }

                    const double duration = numericParameter(paramList.first(), -1);
                    if (!std::isfinite(duration) || duration < 0 || duration > 86400000) {
                        faultExecution("delay duration must be 0..86400000 ms.");
                        return true;
                    }
                    if (beltCycle && !enterBeltCycle()) return true;
                    const int delayMs = int(duration);
                    gcodeOrder++;
                    const quint64 delayToken = ++pendingResponseToken;
                    setExecutionState(ExecutionState::WaitingForTimer,
                                      QString("Delay %1 ms").arg(delayMs));
                    QTimer::singleShot(delayMs, this, [this, delayToken, beltCycle]() {
                        if (!isRunning || pendingResponseToken != delayToken)
                            return;
                        if (beltCycle && !latchBeltCycle()) handleBREAK();
                        setExecutionState(ExecutionState::Running, "Program running");
                        TransmitNextGcode();
                    });
                    return true;
                }

                if (functionName == "addobject")
                {
                    QString listName = paramList.at(0);
                    QStringList objectInfo;
                    // Copy all parameters except the list name into the object payload.
                    objectInfo.append(paramList.mid(1));
                    QList<QStringList> objects;
                    objects.append(objectInfo);

                    emit AddObject(listName, objects);
                    gcodeOrder++;
                    return false;
                }

                if (functionName == "clearobjects" && currentLine.contains('(')) {
                    if (paramList.size() != 1) {
                        faultExecution("clearObjects requires exactly one list name.");
                        return true;
                    }
                    emit DeleteAllObjects(identifierParameter(paramList.first()));
                    ++gcodeOrder;
                    return false;
                }
                if (functionName == "resourcelock" || functionName == "resourceunlock") {
                    const bool acquire = functionName == "resourcelock";
                    if (paramList.size() != (acquire ? 2 : 1) || !recoveryStore) { faultExecution("Resource lock/unlock requires the cell coordinator and valid arguments.");return true; }
                    const auto name = paramList[0].startsWith('#') ? getValueAsQVariant(paramList[0]).toString() : textParameter(paramList[0]);
                    QString error;
                    if (!acquire) { if (!recoveryStore->unlockResource(detectorOwner,name,&error)) { faultExecution(error);return true; }++gcodeOrder;return false; }
                    const double timeout = numericParameter(paramList[1],-1);
                    if (!std::isfinite(timeout) || timeout < 10 || timeout > 120000 || timeout != std::floor(timeout)) { faultExecution("Resource timeout must be an integer from 10 to 120000 ms.");return true; }
                    const int result = recoveryStore->lockResource(detectorOwner,name,&error);
                    if (result < 0) {faultExecution(error);return true;}
                    if (result == 1) { ++gcodeOrder;return false; }
                    setExecutionState(ExecutionState::WaitingForCondition,"Waiting for shared resource: " + name);
                    publishExecutionVariable("ActiveCondition","resource:"+name);
                    const auto generation = executionGeneration;
                    const QDeadlineTimer deadline(qint64(timeout), Qt::PreciseTimer);
                    QTimer::singleShot(20,this,[this,name,deadline,generation]{pollResource(name,deadline,generation);});
                    return true;
                }
                if (functionName == "checkpoint") {
                    if (paramList.size() != 6) { faultExecution("checkpoint requires phase, cycle, UID, robot, tool and evidence.", false); return true; }
                    auto text = [&](int i) { return paramList[i].startsWith('#') ? getValueAsQVariant(paramList[i]).toString() : textParameter(paramList[i]); };
                    const double cycle = numericParameter(paramList[1], -1), tool = numericParameter(paramList[4], -1);
                    QJsonObject record{{"phase", text(0)}, {"cycle", cycle}, {"uid", text(2)}, {"robot", text(3)}, {"tool", tool}, {"evidence", text(5)}};
                    record["line"] = gcodeOrder + 1;
                    if (paramList[2].startsWith("#Auto_") && paramList[2].contains(".HeldUID")) {
                        const auto ns=paramList[2].left(paramList[2].indexOf(".HeldUID"));
                        for(const auto& poseName:QStringList{"source","destination"}) {
                            const auto phase=record["phase"].toString();
                            const bool picking=phase=="approaching" || phase=="gripping" || phase=="gripped";
                            if ((poseName=="source") != picking) continue;
                            QJsonObject pose;const auto prefix=poseName=="source"?"S":"D";
                            for(const auto& axis:QStringList{"X","Y","Z","W","U","V"}) {
                                bool ok=false;const double value=getValueAsQVariant(ns+"."+prefix+axis).toDouble(&ok);
                                if(ok&&std::isfinite(value))pose[axis]=value;
                            }
                            record[poseName]=pose;
                        }
                    }
                    QString error;
                    if (!recoveryStore) { faultExecution("This program requires the cell checkpoint service.", false); return true; }
                    if (!recoveryStore->checkpoint(detectorOwner, record, &error)) { faultExecution(error, false); return true; }
                    auto event = record; event["owner"] = detectorOwner; event["worker"] = ID; event["sourceSha256"] = cycleSourceDigest;
                    emit CheckpointSaved(event);
                    ++gcodeOrder; return false;
                }
                if (functionName == "cycleevent") {
                    if (paramList.size() != 5) {
                        faultExecution("cycleEvent requires phase, cycle, UID, robot and evidence.");
                        return true;
                    }
                    auto value = [&](int index) {
                        return paramList[index].startsWith('#') ? getValueAsQVariant(paramList[index]).toString()
                                                                 : textParameter(paramList[index]);
                    };
                    const auto phase = value(0), uid = value(2), robot = value(3), evidence = value(4);
                    const double cycle = numericParameter(paramList[1], -1);
                    if (!QStringList{"acquired", "gripped", "placed", "verified", "rejected"}.contains(phase) ||
                        !QStringList{"sensor", "timed", "dry-run", "vision", "simulation"}.contains(evidence) ||
                        !std::isfinite(cycle) || cycle < 0 || cycle > 1000000000 || cycle != std::floor(cycle) ||
                        uid.size() > 128 || !QRegularExpression("^robot(?:[0-9]|[12][0-9]|3[01])$").match(robot).hasMatch()) {
                        faultExecution("Invalid cycleEvent phase, cycle, UID, robot or evidence.");
                        return true;
                    }
                    emit CycleEvent({{"phase", phase}, {"cycle", cycle}, {"uid", uid}, {"robot", robot},
                                     {"evidence", evidence}, {"owner", detectorOwner}, {"worker", ID},
                                     {"sourceSha256", cycleSourceDigest}});
                    ++gcodeOrder;
                    return false;
                }
                if (functionName == "logmessage" && currentLine.contains('(')) {
                    if (paramList.size() != 1) {
                        faultExecution("logMessage requires exactly one message.");
                        return true;
                    }
                    emit LogMessage(textParameter(paramList.first()));
                    ++gcodeOrder;
                    return false;
                }
                if (functionName == "deleteobject" && currentLine.contains('(')) {
                    if (paramList.size() != 1) {
                        faultExecution("deleteObject requires exactly one object index.");
                        return true;
                    }
                    emit DeleteObject(static_cast<int>(numericParameter(paramList.first(), -1)));
                    ++gcodeOrder;
                    return false;
                }

                PluginExtensionRegistry& extensions =
                    PluginExtensionRegistry::instance();
                if (extensions.hasGScriptPrimitive(functionName)) {
                    PluginGScriptPrimitive descriptor;
                    for (const PluginGScriptPrimitive& candidate :
                         extensions.gscriptPrimitives()) {
                        if (candidate.name == functionName) {
                            descriptor = candidate;
                            break;
                        }
                    }
                    if (paramList.size() < descriptor.minimumArguments ||
                        paramList.size() > descriptor.maximumArguments) {
                        faultExecution(
                            QString("Plugin primitive %1 expects %2 to %3 arguments; received %4.")
                                .arg(functionName)
                                .arg(descriptor.minimumArguments)
                                .arg(descriptor.maximumArguments)
                                .arg(paramList.size()),
                            true);
                        return true;
                    }

                    QString resultVariable;
                    QVariantList arguments;
                    for (int argumentIndex = 0;
                         argumentIndex < paramList.size(); ++argumentIndex) {
                        const QString raw = paramList.at(argumentIndex).trimmed();
                        if (argumentIndex == descriptor.resultArgument) {
                            resultVariable = identifierParameter(raw);
                            static const QRegularExpression resultVariablePattern(
                                QStringLiteral("^[A-Za-z_][A-Za-z0-9_.]*$"));
                            if (!resultVariablePattern.match(resultVariable).hasMatch()) {
                                faultExecution(
                                    QString("Plugin primitive %1 requires a result variable at argument %2.")
                                        .arg(functionName)
                                        .arg(argumentIndex + 1));
                                return true;
                            }
                            continue;
                        }

                        if (raw.size() >= 2 &&
                            ((raw.startsWith('"') && raw.endsWith('"')) ||
                             (raw.startsWith('\'') && raw.endsWith('\'')))) {
                            arguments.append(raw.mid(1, raw.size() - 2));
                        } else if (raw.startsWith('#')) {
                            arguments.append(getValueAsQVariant(raw));
                        } else {
                            bool numeric = false;
                            const QString evaluated = calculateExpressions(raw).trimmed();
                            const double number = evaluated.toDouble(&numeric);
                            arguments.append(numeric ? QVariant(number) : QVariant(raw));
                        }
                    }

                    QVariant result;
                    QString error;
                    if (!extensions.executeGScriptPrimitive(
                            functionName, arguments, &result, &error)) {
                        faultExecution(
                            QString("Plugin primitive %1 failed: %2")
                                .arg(functionName,
                                     error.isEmpty()
                                         ? QStringLiteral("unknown plugin error")
                                         : error),
                            true);
                        return true;
                    }
                    if (!resultVariable.isEmpty())
                        saveVariable(resultVariable, result);
                    gcodeOrder++;
                    return false;
                }
            }

            if (!valuePairs[i + 1].isEmpty() && valuePairs[i + 1].at(0).toUpper() == 'P')
            {
                QString subProName = valuePairs[i + 1].mid(1);
                subProName = subProName.remove("_").toLower();

                // PclearObjects = P_clear_object = PClearObject = ...

                if (subProName == "clearobjects")
                {
                    // M98 PclearObjects listName
                    if (valuePairs.size() > (i + 2))
                    {
                        QString listName = valuePairs[i + 2];
                        emit DeleteAllObjects(listName);
                    }
                    else
                    {
                        emit DeleteAllObjects();
                    }
                    gcodeOrder++;
                    return false;
                }

                if (subProName == "deletefirstobject")
                {
                    emit DeleteObject(0);
                    gcodeOrder++;
                    return false;
                }

                if (subProName == "deleteobject")
                {
                    int pos1 = subProName.indexOf("(") + 1;
                    int pos2 = subProName.lastIndexOf(")");
                    int value = subProName.mid(pos1, pos2 - pos1).toInt();

                    emit DeleteObject(value);
                    gcodeOrder++;
                    return false;
                }

                if (subProName == "pausecamera")
                {
                    emit PauseCamera();
                    gcodeOrder++;
                    return false;
                }

                if (subProName == "capturecamera")
                {
                    emit CaptureCamera();
                    gcodeOrder++;
                    return false;
                }

                if (subProName == "resumecamera")
                {
                    emit ResumeCamera();
                    gcodeOrder++;
                    return false;
                }

                if (subProName.startsWith("logmessage"))
                {
                    // M98 PlogMessage("Hello World")
                    // M98 PlogMessage "Hello World"

                    QString message;

                    // Find the message part
                    int startIndex = currentLine.indexOf("logmessage", 0, Qt::CaseInsensitive);
                    if (startIndex != -1) {
                        QString remaining = currentLine.mid(startIndex + 10).trimmed(); // Skip "logmessage"

                        // Handle different formats
                        if (remaining.startsWith("(") && remaining.endsWith(")")) {
                            // Format: PlogMessage("message")
                            message = remaining.mid(1, remaining.length() - 2);
                        } else if (remaining.startsWith("\"") && remaining.endsWith("\"")) {
                            // Format: PlogMessage "message"
                            message = remaining.mid(1, remaining.length() - 2);
                        } else {
                            // Format: PlogMessage message
                            message = remaining;
                        }
                    }

                    // If we have remaining parameters, append them
                    if (valuePairs.size() > (i + 2)) {
                        for (int j = i + 2; j < valuePairs.size(); j++) {
                            if (!message.isEmpty()) message += " ";
                            message += valuePairs[j];
                        }
                    }

                    emit LogMessage(message);
                    gcodeOrder++;
                    return false;
                }

                if (subProName == "syncconveyor")
                {
                    IsConveyorSync = true;
                    gcodeOrder++;
                    return false;
                }

                if (subProName == "stopsyncconveyor")
                {
                    IsConveyorSync = false;
                    gcodeOrder++;
                    return false;
                }

                if (subProName.contains("delay") == true)
                {
                    int pos1 = subProName.indexOf("(") + 1;
                    int pos2 = subProName.lastIndexOf(")");
                    QString valueS = subProName.mid(pos1, pos2 - pos1);

                    const unsigned long delayMs = valueS.toULong();
                    gcodeOrder++;
                    const quint64 delayToken = ++pendingResponseToken;
                    setExecutionState(ExecutionState::WaitingForTimer,
                                      QString("Delay %1 ms").arg(delayMs));
                    QTimer::singleShot(delayMs, this, [this, delayToken]() {
                        if (!isRunning || pendingResponseToken != delayToken)
                            return;
                        setExecutionState(ExecutionState::Running, "Program running");
                        TransmitNextGcode();
                    });
                    return true;
                }

                // P_update_tracking = Pupdatetracking = PupdateTracking = P_updateTracking(0)
                if (subProName.contains("updatetracking") == true)
                {
                    QString valueS = "0";
                    if (subProName.contains("("))
                    {
                        int pos1 = subProName.indexOf("(") + 1;
                        int pos2 = subProName.lastIndexOf(")");
                        valueS = subProName.mid(pos1, pos2 - pos1);
                    }
                    else
                    {
                        int pos = subProName.indexOf("tracking") + 8;
                        if (pos < subProName.count())
                        {
                            valueS = subProName.mid(pos);
                        }
                    }

                    transmitDeviceId = QString("tracking") + valueS;
                    transmitMsg = "M98 PupdateTracking";
                    pendingResponseToken++;
                    emit UpdateTrackingRequest(valueS.toInt());
                    startPendingResponseTimeout(transmitDeviceId, transmitMsg, 1500);

                    gcodeOrder++;
                    return true;
                }

                // P_capture_and_detect = Pcaptureanddetect = PcaptureAndDetect
                if (subProName.contains("captureanddetect") == true)
                {
                    // Optional parameter: captureanddetect(n)
                    int trackingId = 0;
                    if (subProName.contains("("))
                    {
                        int pos1 = subProName.indexOf("(") + 1;
                        int pos2 = subProName.lastIndexOf(")");
                        trackingId = subProName.mid(pos1, pos2 - pos1).toInt();
                    }

                    // Per-run routing state; it must not survive an application restart.
                    saveRuntimeVariable("Camera.TrackingID", trackingId);

                    transmitDeviceId = QString("vision") + QString::number(trackingId);
                    transmitMsg = "M98 PcaptureAndDetect";
                    pendingResponseToken++;
                    expectedVisionRequestId = nextVisionRequestId();
                    emit CaptureAndDetectRequest(expectedVisionRequestId, trackingId);
                    startPendingResponseTimeout(transmitDeviceId, transmitMsg, 5000);

                    gcodeOrder++;
                    return true;
                }

                //QString funcName = "sendExternalMCU";

                if (subProName.contains("send") == true)
                {
                    int pos1 = subProName.indexOf("\"") + 1;
                    int pos2 = subProName.lastIndexOf("\"");
                    QString msg = subProName.mid(pos1, pos2 - pos1);

                    pos1 = subProName.indexOf("send") + 4;
                    pos2 = subProName.indexOf('(');
                    QString deviceName = subProName.mid(pos1, pos2 - pos1);

                    SendMsgToDevice(deviceName, msg);

                    gcodeOrder++;
                    return false;
                }


                if (subProName.contains("sendGcode") == true)
                {
                    int pos1 = subProName.indexOf("\"") + 1;
                    int pos2 = subProName.lastIndexOf("\"");
                    QString msg = subProName.mid(pos1, pos2 - pos1);

                    pos1 = subProName.indexOf("sendGcode") + 4;
                    pos2 = subProName.indexOf('(');
                    QString deviceName = subProName.mid(pos1, pos2 - pos1);

                    SendMsgToDevice(deviceName, msg);

                    gcodeOrder++;
                    return true;
                }

                for (int order = 0; order < gcodeList.size(); order++)
                {
                    QString candidate = gcodeList.at(order).trimmed();
                    candidate.remove(QRegularExpression("^N\\d+\\s+",
                        QRegularExpression::CaseInsensitiveOption));
                    const QString candidateToken = candidate.section(
                        QRegularExpression("\\s+"), 0, 0).remove('_').toLower();
                    if (candidateToken == QString("o") + subProName)
                    {
                        if (returnPointerOrder + 1 >= 20) {
                            faultExecution("Subprogram call depth exceeds the limit of 20.");
                            return true;
                        }
                        returnPointerOrder++;
                        returnSubProPointer[returnPointerOrder] = gcodeOrder;

                        gcodeOrder = order + 1;

                        //TransmitNextGcode();

                        return false;
                    }
                }

                faultExecution(QString("Undefined M98 macro or subprogram: P%1.")
                                   .arg(subProName), true);
                return true;
            }

            if (!valuePairs[i + 1].isEmpty() && valuePairs[i + 1].at(0) == 'F')
            {
                QString subProName = valuePairs[i + 1].mid(1);
            }
        }

        if (currentCommand == "M99")
        {
            if (returnPointerOrder < 0) {
                faultExecution("M99 has no active subprogram call.");
                return true;
            }
            gcodeOrder = returnSubProPointer[returnPointerOrder] + 1;
            returnPointerOrder--;
            return false;
        }

        if (currentCommand == "SYNC")
        {
            if (valuePairs.size() < i + 3) {
                faultExecution("SYNC requires a robot and velocity vector: " + currentLine);
                return true;
            }
            QString target = valuePairs[i + 1];
            if (target.contains("robot") && valuePairs.count() > i + 2)
            {
                QString vector = "";
                for (int j = i + 2; j < valuePairs.count(); j++)
                {
                    vector += valuePairs.at(j);
                }

                if (vector.at(0) == '#')
                {
                    QVector3D val = getValueAsQVariant(vector).value<QVector3D>();
                    vector = QString("(%1, %2, %3)")
                            .arg(val.x())
                            .arg(val.y())
                            .arg(val.z());
                }

                SendMsgToDevice(target, QString("SYNC ") + vector);

                gcodeOrder++;

                return true;
            }
        }

        if (currentCommand == "SELECT")
        {
            const QString selectedDevice = valuePairs[i + 1].trimmed().toLower();
            if (selectedDevice.contains("robot"))
                DefaultRobot = selectedDevice;
            else if (selectedDevice.contains("conveyor"))
                DefaultConveyor = selectedDevice;
            else if (selectedDevice.contains("encoder"))
                DefaultEncoder = selectedDevice;
            else if (selectedDevice.contains("slider"))
                DefaultSlider = selectedDevice;
            else if (selectedDevice.contains("device"))
                DefaultDevice = selectedDevice;
            ActiveDevice = selectedDevice;
            publishExecutionVariable("SelectedDevice", ActiveDevice);

            gcodeOrder++;

            return false;
        }

        //device0 msg;

        for (int j = 0; j < deviceNames.count(); j++)
        {
            if (currentToken.contains(deviceNames[j]))
            {
                handleSENT_TO_DEVICE(valuePairs, 0);
                return true;
            }
        }
    } // End of main for loop

    // Check for standalone function calls
    if (isFunctionCall(currentLine))
    {
        QStringList arguments;
        QString functionName = parseFunctionCall(currentLine, arguments);

        if (!functionName.isEmpty() && functionDefinitions.contains(functionName))
        {
            callFunction(functionName, arguments);
            return false;
        }
        else
        {
            faultExecution(QString("Undefined function call: %1.").arg(functionName));
            return true;
        }
    }

    // Check for function call assignment: #var = functionName(args)
    if (currentLine.contains("=") && !currentLine.contains("IF") && !currentLine.contains("FOR"))
    {
        QStringList parts = currentLine.split('=');
        if (parts.size() == 2)
        {
            QString leftPart = parts[0].trimmed();
            QString rightPart = parts[1].trimmed();

            // Try parse as function call regardless of spacing
            QStringList arguments;
            QString functionName = parseFunctionCall(rightPart, arguments);
            if (!functionName.isEmpty())
            {
                if (!functionDefinitions.contains(functionName))
                    preprocessGcodeScript();
                if (functionDefinitions.contains(functionName))
                {
                    if (leftPart.startsWith("#"))
                        leftPart = leftPart.mid(1);
                    callFunction(functionName, arguments, leftPart);
                    return false;
                }
            }
        }
    }

    // Check for simple function call (standalone)
    {
        QStringList arguments;
        QString functionName = parseFunctionCall(currentLine, arguments);
        if (!functionName.isEmpty())
        {
            if (!functionDefinitions.contains(functionName))
                preprocessGcodeScript();
            if (functionDefinitions.contains(functionName))
            {
                callFunction(functionName, arguments);
                return false;
            }
            else
            {
                faultExecution("Undefined function: " + functionName);
                return true;
            }
        }
    }

    return handleGCODE(transmitGcode);
}

void GcodeScript::processVARIABLE()
{
    QList<QChar> endCharList = {']', '=', '+', '-', '*', '/', '^', '%', ' ', '\n'};

    QString varName = "";
    bool isImporting = false;
    QString newLine = "";

    for (int i = 0; i < currentLine.length(); i++)
    {
        if (i < currentLine.length() && currentLine[i] == '#')
            isImporting = true;
        if (i < currentLine.length() - 1)
        {
            if (endCharList.contains(currentLine[i + 1]))
            {
                isImporting = false;
                QVariant varValue = getValueAsQVariant(varName);

            }
            else if (currentLine[i + 1] == '(')
            {
                QString paraLine = currentLine.mid(i + 1, currentLine.indexOf(')') - i);
                QStringList paras = paraLine.split(',');

                processFUNCTION(varName, paras);
            }
        }

        if (isImporting == true && i < currentLine.length())
            varName += currentLine[i];
        else if (i < currentLine.length())
            newLine += currentLine[i];
    }

    currentLine = newLine;
}

QString GcodeScript::processFUNCTION(QString funcName, QStringList paras)
{
    return "";
}

bool GcodeScript::handleGOTO(QList<QString> valuePairs, int i)
{
    bool isNumber;
    int goID = valuePairs[i + 1].toInt(&isNumber, 10);

    if (isNumber) {
        return handleGOTO_Optimized(goID);  // Use optimized O(1) version
    }

    return false;
}

bool GcodeScript::handleIF(QList<QString> valuePairs, int i)
{
    // Extract condition between IF and THEN (if present)
    QString upperLine = currentLine.toUpper();
    int ifPos = upperLine.indexOf("IF");
    int thenPos = GScriptSyntax::keywordPosition(currentLine, "THEN", ifPos + 2);
    QString conditionStr;
    if (ifPos != -1 && thenPos != -1)
        conditionStr = currentLine.mid(ifPos + 2, thenPos - (ifPos + 2)).trimmed();
    else if (ifPos != -1)
        conditionStr = currentLine.mid(ifPos + 2).trimmed();
    else
        conditionStr = valuePairs.size() > i + 1 ? valuePairs[i + 1] : "";

    bool conditionResult = evaluateCondition(conditionStr);

    // Check if there's a single-line THEN statement
    QString statement;
    if (thenPos != -1)
        statement = currentLine.mid(thenPos + 4).trimmed();

    // Create new IF block state
    IfBlockState newBlock(conditionResult, conditionResult, gcodeOrder);
    ifBlockStack.push(newBlock);

    if (!statement.isEmpty())
    {
        // Single-line IF THEN statement (backward compatibility)
        if (conditionResult)
        {
            currentLine = statement;
            ifBlockStack.pop(); // Remove the IF block as it's completed
            return findExeGcodeAndTransmit();
        }
        else
        {
            // A single-line IF is complete even when its condition is false.
            ifBlockStack.pop();
            gcodeOrder++;
            return false;
        }
    }
    else
    {
        // Multi-line IF block
        if (!conditionResult)
        {
            // Skip to next ELIF, ELSE, or ENDIF
            skipToNextConditional();
        }
        else
        {
            // Continue to next line to execute IF block
            gcodeOrder++;
        }
        return false;
    }
}

bool GcodeScript::handleVARIABLE(QList<QString> valuePairs, int i)
{

    QString varName = valuePairs.at(i).mid(1);
    QString expression = currentLine.mid(currentLine.indexOf("=") + 2);
    QString trimmedStr = expression;

    const QString literal = expression.trimmed();
    if (literal.size() >= 2 &&
        ((literal.startsWith('"') && literal.endsWith('"')) ||
         (literal.startsWith('\'') && literal.endsWith('\'')))) {
        saveTypedVariable(varName, literal.mid(1, literal.size() - 2));
        gcodeOrder++;
        return false;
    }

    if (QRegularExpression("^#[A-Za-z_][A-Za-z0-9_]*(?:\\.[A-Za-z_][A-Za-z0-9_]*)*$").match(literal).hasMatch()) {
        saveTypedVariable(varName, getValueAsQVariant(literal));
        ++gcodeOrder;
        return false;
    }
    trimmedStr = trimmedStr.replace(" ", "");
    QRegularExpression rx("\\((-?\\d+(?:\\.\\d+)?),(-?\\d+(?:\\.\\d+)?),?(-?\\d+(?:\\.\\d+)?)?\\)");
    QRegularExpressionMatch match = rx.match(trimmedStr);

    // TODO: Preserve a consistent link between the two point representations.
    if (trimmedStr.startsWith("(") && match.hasMatch())
    {
        QString x = match.captured(1);
        QString y = match.captured(2);
        QString z = match.captured(3);

//        saveVariable(varName + ".X", calculateExpressions(x));
//        saveVariable(varName + ".Y", calculateExpressions(y));



        if (!z.isEmpty()) {
//            saveVariable(varName + ".Z", calculateExpressions(z));
            saveVariable(varName, QVector3D(calculateExpressions(x).toFloat(), calculateExpressions(y).toFloat(), calculateExpressions(z).toFloat()));
        }
        else
        {
            saveVariable(varName, QPointF(calculateExpressions(x).toFloat(), calculateExpressions(y).toFloat()));
        }
    }
    else
    {
        QString newVarValue = calculateExpressions(expression);

        saveVariable(varName, newVarValue);
    }

    gcodeOrder++;
    return false;
}

bool GcodeScript::handleDEFINE_SUBPROGRAM(QList<QString> valuePairs, int i)
{
    for (int order = gcodeOrder + 1; order < gcodeList.size(); order++)
    {
        if (gcodeList[order].indexOf("M99") > -1)
        {
            gcodeOrder = order + 1;
            return false;
        }
    }
    return false;
}

bool GcodeScript::handleGCODE(QString transmitGcode)
{
    // If homing (G28) is requested, set gate to wait for Position response
    {
        QString t = transmitGcode.trimmed().toUpper();
        if (t.startsWith("G28")) {
            waitForHomePosition = true;
        }
    }
    if (isConveyorGcode(transmitGcode))
    {
        gcodeOrder++;
        SendMsgToDevice(DefaultConveyor, transmitGcode);
        return true;
    }

    else if (isSlidingGcode(transmitGcode))
    {
        gcodeOrder++;
        SendMsgToDevice(DefaultSlider, transmitGcode);
        return true;
    }

    else if (isEncoderGcode(transmitGcode))
    {
        gcodeOrder++;
        SendMsgToDevice(DefaultEncoder, transmitGcode);
        return true;
    }
    else
    {
        SendMsgToDevice(ActiveDevice.isEmpty() ? DefaultRobot : ActiveDevice, transmitGcode);
        gcodeOrder += 1;
        return true;
    }

    false;
}

void GcodeScript::handleSENT_TO_DEVICE(QList<QString> valuePairs, int i)
{
    if (valuePairs.size() <= i + 1) {
        faultExecution("Explicit device command requires a command payload.");
        return;
    }
    QString msg = valuePairs[i + 1];

    QString deviceName = valuePairs.at(i).trimmed().toLower();
    for (int j = i + 2; j < valuePairs.count(); j++)
    {
        msg += QString(" ") + valuePairs[j];
    }

    if (deviceName.contains("robot"))
        DefaultRobot = deviceName;
    else if (deviceName.contains("conveyor"))
        DefaultConveyor = deviceName;
    else if (deviceName.contains("encoder"))
        DefaultEncoder = deviceName;
    else if (deviceName.contains("slider"))
        DefaultSlider = deviceName;
    else if (deviceName.contains("device"))
        DefaultDevice = deviceName;

    ActiveDevice = deviceName;

    SendMsgToDevice(deviceName, msg);

    gcodeOrder++;
}

void GcodeScript::buildLineNumberCache()
{
    if (lineNumberCacheValid) return;  // Already built

    lineNumberCache.clear();
    for (int i = 0; i < gcodeList.size(); i++) {
        const QStringList tokens = gcodeList[i].split(' ', Qt::SkipEmptyParts);
        if (!tokens.isEmpty() && tokens[0].startsWith('N', Qt::CaseInsensitive)) {
            bool ok;
            int lineNum = tokens[0].mid(1).toInt(&ok);
            if (ok) {
                lineNumberCache[lineNum] = i;
            }
        }
    }
    lineNumberCacheValid = true;
}

// Optimized GOTO handler using cached line numbers - O(1) instead of O(n)
bool GcodeScript::handleGOTO_Optimized(int goID)
{
    buildLineNumberCache();  // Ensure cache is built

    auto it = lineNumberCache.find(goID);
    if (it != lineNumberCache.end()) {
        jumpToLine(it.value());
        return false;
    }
    return false;  // Line not found
}
