#pragma once

#include <QJsonArray>
#include <QJsonObject>

namespace McpCatalog {
struct Tool {
    QString name;
    QString command;
    QString description;
    QJsonObject properties;
    QJsonArray required;
    bool readOnly;

    QJsonObject schema() const
    {
        return {{"name", name}, {"description", description},
                {"inputSchema", QJsonObject{{"type", "object"}, {"properties", properties},
                                            {"required", required}, {"additionalProperties", false}}},
                {"annotations", QJsonObject{{"readOnlyHint", readOnly}, {"openWorldHint", !readOnly}}}};
    }

    QString validate(const QJsonObject& args) const
    {
        for (const auto& key : required)
            if (!args.contains(key.toString()))
                return QStringLiteral("Missing argument: %1").arg(key.toString());
        for (auto it = args.begin(); it != args.end(); ++it) {
            if (!properties.contains(it.key()))
                return QStringLiteral("Unknown argument: %1").arg(it.key());
            const auto property = properties.value(it.key()).toObject();
            const auto type = property.value("type").toString();
            if (type == "integer") {
                const int n = it.value().toInt(-1);
                if (!it.value().isDouble() || n != it.value().toDouble() ||
                    n < property.value("minimum").toInt() ||
                    (property.contains("maximum") && n > property.value("maximum").toInt()))
                    return QStringLiteral("Invalid integer: %1").arg(it.key());
            } else if (type == "object") {
                if (!it.value().isObject()) return QStringLiteral("Expected object: %1").arg(it.key());
            } else if (type == "number") {
                if (!it.value().isDouble()) return QStringLiteral("Expected number: %1").arg(it.key());
            } else if (!it.value().isString() || it.value().toString().trimmed().isEmpty() ||
                       (property.contains("maxLength") && it.value().toString().size() > property.value("maxLength").toInt())) {
                return QStringLiteral("Invalid text: %1").arg(it.key());
            }
            if (property.contains("enum") && !property.value("enum").toArray().contains(it.value()))
                return QStringLiteral("Unsupported value: %1").arg(it.key());
        }
        return {};
    }
};

// Register AI-facing operations here, beside the desktop IPC handlers. The
// installed CLI retrieves this catalog and never embeds a copy of its tools.
inline const QList<Tool>& tools()
{
    const static QJsonObject project{{"type", "string"}, {"description", "Open project ID from get_status."}};
    const static QJsonObject source{{"type", "string"}, {"description", "Complete UTF-8 G-Script source."}};
    const static QJsonObject key{{"type","string"},{"maxLength",256}};
    const static QJsonObject device{{"type","string"},{"description","Exact inventory ID, e.g. robot0."},{"maxLength",64}};
    const static QJsonObject index{{"type","integer"},{"minimum",0}};
    const static QJsonObject number{{"type","number"}};
    const static QJsonObject job{{"type","string"},{"description","Unique 12-80 character command ID. Reuse only for the same operation."},{"maxLength",80}};
    const static QList<Tool> catalog{
        {"get_status", "status", "List open projects, device connection status, cell state and G-Script workers.",
         {}, {}, true},
        {"validate_gscript", "analyze", "Check G-Script syntax and return line diagnostics without running it.",
         {{"source", source}}, {"source"}, true},
        {"connect_robot", "connect-robot", "Request the desktop's automatic connection to the selected robot. Check status for completion.",
         {{"project", project}}, {"project"}, false},
        {"run_gscript", "run", "Run G-Script in an open project and wait for the result. It can move hardware. Obtain operator approval before calling.",
         {{"project", project}, {"source", source},
          {"thread", QJsonObject{{"type", "integer"}, {"minimum", 0},
                                {"description", "Existing worker index from get_status."}}}},
         {"project", "source", "thread"}, false},
        {"stop_gscript", "stop", "Request Stop for an active externally started script run. Find its runId in get_status.",
         {{"runId", QJsonObject{{"type", "string"}, {"description", "Active run ID from get_status."}}}},
         {"runId"}, false},
        {"get_reference", "reference", "Discover built-in and installed G-Script primitives (including vision and tracking), plugin devices and callable plugin services.", {}, {}, true},
        {"create_project", "create-project", "Create a project in the running desktop and return its ID. Use when get_status has no open projects.", {}, {}, false},
        {"call_plugin_service", "plugin", "Invoke a published method of an installed trusted plugin. Discover services via get_reference; side effects depend on the provider.",
         {{"service",key},{"method",key},{"input",QJsonObject{{"type","object"}}}}, {"service","method"}, false},
        {"get_devices","project-api","Read project inventory, connection state, cameras and broker status.",{{"project",project}},{"project"},true},
        {"list_ports","project-api","List local serial ports and Windows USB camera identities without opening them.",{{"project",project}},{"project"},true},
        {"manage_usb_camera","project-api","Register a Windows USB camera by identity from list_ports, or connect/disconnect/remove a registered USB camera by project camera ID. Poll get_vision.",
         {{"project",project},{"action",QJsonObject{{"type","string"},{"enum",QJsonArray{"register","connect","disconnect","remove"}}}},
          {"camera",QJsonObject{{"type","string"},{"maxLength",1024}}}},{"project","action","camera"},false},
        {"manage_device","project-api","Add, restore, remove, connect or disconnect a serial inventory device by ID. For connect, supply a serial port or supported address. Poll get_devices.",
         {{"project",project},{"device",device},{"action",QJsonObject{{"type","string"},{"enum",QJsonArray{"add","remove","connect","disconnect"}}}},
          {"address",key},{"baudrate",QJsonObject{{"type","integer"},{"minimum",1},{"maximum",4000000}}}},{"project","device","action"},false},
        {"send_device_command","project-api","Submit one G/M command to a connected device through the command broker. May move hardware. Poll get_command_status.",
         {{"project",project},{"device",device},{"gcode",key},{"commandId",job}},{"project","device","gcode","commandId"},false},
        {"get_command_status","project-api","Read completion or failure of a device command by ID.",{{"project",project},{"commandId",job}},{"project","commandId"},true},
        {"list_variables","project-api","Page through project variable names. Optional prefix is relative to the project; use nextOffset for more.",
         {{"project",project},{"prefix",key},{"offset",index}},{"project"},true},
        {"get_variable","project-api","Read a scoped variable, tracking field or device telemetry by relative name.",
         {{"project",project},{"key",key}},{"project","key"},true},
        {"set_numeric_variable","project-api","Tune an existing persistent numeric variable only if it still has the expected value. Runtime telemetry is not writable.",
         {{"project",project},{"key",key},{"expected",number},{"value",number}},{"project","key","expected","value"},false},
        {"add_worker","project-api","Add a G-Script worker without replacing an operator draft.",{{"project",project}},{"project"},false},
        {"stop_worker","project-api","Request a software Stop for a worker, including one started by the desktop. Not a hardware emergency stop.",
         {{"project",project},{"thread",index}},{"project","thread"},false},
        {"get_program","project-api","Read the draft G-Script source for a project worker without selecting it.",
         {{"project",project},{"thread",index}},{"project","thread"},true},
        {"edit_program","project-api","Replace an idle worker's draft (not its file). Read get_program first and pass its revision to avoid overwriting intervening edits.",
         {{"project",project},{"thread",index},{"revision",key},{"source",source}},{"project","thread","revision","source"},false},
        {"save_program","project-api","Save the reviewed draft to its current file or a NEW absolute .gcode/.gscript file. Does not execute it.",
         {{"project",project},{"thread",index},{"revision",key},{"path",QJsonObject{{"type","string"},{"maxLength",4096}}}},{"project","thread","revision"},false},
        {"get_vision","project-api","Read detector source, available cameras, preview, mapping and tracking state.",{{"project",project}},{"project"},true},
        {"get_vision_frame","project-api","Return the last raw frame from the selected detector source as a JPEG preview (max 960 px). Cached, not a new exposure; check ageMs.",
         {{"project",project}},{"project"},true},
        {"get_tracking","project-api","Read a tracking list's health and a page of tracked objects (coordinates in mm). Use nextOffset to continue.",
         {{"project",project},{"tracking",index},{"offset",index}},{"project","tracking"},true},
        {"set_scene_pose","project-api","Set an existing device's 3D layout pose, in mm and degrees. Does not move hardware; rejects unsaved layout edits.",
         {{"project",project},{"device",device},{"x",number},{"y",number},{"z",number},{"roll",number},{"pitch",number},{"yaw",number}},
         {"project","device","x","y","z","roll","pitch","yaw"},false},
        {"get_drawing_settings","project-api","Read current drawing dimensions, conversion, plane and output settings.",{{"project",project}},{"project"},true},
        {"set_drawing_settings","project-api","Apply drawing parameter changes using names from get_drawing_settings. Unknown or invalid fields reject the entire update.",
         {{"project",project},{"changes",QJsonObject{{"type","object"}}}},{"project","changes"},false},
        {"import_drawing","project-api","Replace the project's drawing paths from an absolute SVG/DXF file or convert a raster image with current settings. Does not run the robot.",
         {{"project",project},{"path",QJsonObject{{"type","string"},{"maxLength",4096}}}},{"project","path"},false},
        {"generate_drawing_program","project-api","Generate G-Script from current drawing paths and plane settings for inspection. Does not change an editor or execute the program.",
         {{"project",project}},{"project"},true},
        {"set_vision_mode","project-api","Switch the configured detector to stopped, preview or tracking. Tracking requires a connected source and valid calibration.",
         {{"project",project},{"mode",QJsonObject{{"type","string"},{"enum",QJsonArray{"stopped","preview","tracking"}}}}},{"project","mode"},false},
        {"set_vision_source","project-api","Route the detector to a registered camera ID or media (images/video).",
         {{"project",project},{"source",key}},{"project","source"},false},
        {"open_vision_media","project-api","Open a local image/video in the detector media source and start preview (not tracking).",
         {{"project",project},{"path",QJsonObject{{"type","string"},{"maxLength",4096}}}},{"project","path"},false}
    };
    return catalog;
}
}
