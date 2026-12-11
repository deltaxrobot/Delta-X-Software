TEMPLATE = subdirs
CONFIG += ordered

SUBDIRS += \
    update_release \
    app_storage_paths \
    cell_scene \
    mouse_jog \
    motion_time \
    phone_camera \
    drawing \
    cli_transport \
    cli_integration \
    ui_theme \
    control_plane \
    device_state \
    gscript_analyzer \
    gscript_formatter \
    gscript_functions \
    gscript_expression \
    gscript_program_index \
    gscript_templates \
    position_variable \
    plugin_host_bridge \
    phone_control_dialog \
    block_programming \
    variable_manager \
    tracking_claim \
    vision_pipeline \
    vision_workflow \
    filter_worker \
    calibration_core \
    lens_calibration \
    detector_tools_dialog \
    xy_calibration_editor \
    program_find_bar \
    device_pages \
    geometry_page \
    vision_page \
    program_code_page \
    worker_thread_shutdown \
    external_vision_process \
    socket_vision_protocol \
    gscript_runtime \
    plugin_contract \
    plugin_manager \
    industrial_camera_optional_runtime

control_plane.file = $$PWD/control_plane/control_plane.pro
update_release.file = $$PWD/update_release/update_release.pro
app_storage_paths.file = $$PWD/app_storage_paths/app_storage_paths.pro
cell_scene.file = $$PWD/cell_scene/cell_scene.pro
mouse_jog.file = $$PWD/mouse_jog/mouse_jog.pro
motion_time.file = $$PWD/motion_time/motion_time.pro
phone_camera.file = $$PWD/phone_camera/phone_camera.pro
drawing.file = $$PWD/drawing/drawing.pro
cli_transport.file = $$PWD/cli_transport/cli_transport.pro
cli_integration.file = $$PWD/cli_integration/cli_integration.pro
ui_theme.file = $$PWD/ui_theme/ui_theme.pro
device_state.file = $$PWD/device_state/device_state.pro
gscript_analyzer.file = $$PWD/gscript_analyzer/gscript_analyzer.pro
gscript_formatter.file = $$PWD/gscript_formatter/gscript_formatter.pro
gscript_functions.file = $$PWD/gscript_functions/gscript_functions.pro
gscript_expression.file = $$PWD/gscript_expression/gscript_expression.pro
gscript_program_index.file = $$PWD/gscript_program_index/gscript_program_index.pro
gscript_templates.file = $$PWD/gscript_templates/gscript_templates.pro
position_variable.file = $$PWD/position_variable/position_variable.pro
plugin_host_bridge.file = $$PWD/plugin_host_bridge/plugin_host_bridge.pro
phone_control_dialog.file = $$PWD/phone_control_dialog/phone_control_dialog.pro
block_programming.file = $$PWD/block_programming/block_programming.pro
variable_manager.file = $$PWD/variable_manager/variable_manager.pro
tracking_claim.file = $$PWD/tracking_claim/tracking_claim.pro
vision_pipeline.file = $$PWD/vision_pipeline/vision_pipeline.pro
vision_workflow.file = $$PWD/vision_workflow/vision_workflow.pro
filter_worker.file = $$PWD/filter_worker/filter_worker.pro
calibration_core.file = $$PWD/calibration_core/calibration_core.pro
lens_calibration.file = $$PWD/lens_calibration/lens_calibration.pro
detector_tools_dialog.file = $$PWD/detector_tools_dialog/detector_tools_dialog.pro
xy_calibration_editor.file = $$PWD/xy_calibration_editor/xy_calibration_editor.pro
program_find_bar.file = $$PWD/program_find_bar/program_find_bar.pro
device_pages.file = $$PWD/device_pages/device_pages.pro
geometry_page.file = $$PWD/geometry_page/geometry_page.pro
vision_page.file = $$PWD/vision_page/vision_page.pro
program_code_page.file = $$PWD/program_code_page/program_code_page.pro
worker_thread_shutdown.file = $$PWD/worker_thread_shutdown/worker_thread_shutdown.pro
external_vision_process.file = $$PWD/external_vision_process/external_vision_process.pro
socket_vision_protocol.file = $$PWD/socket_vision_protocol/socket_vision_protocol.pro
gscript_runtime.file = $$PWD/gscript_runtime/gscript_runtime.pro
plugin_contract.file = $$PWD/plugin_contract/plugin_contract.pro
plugin_manager.file = $$PWD/plugin_manager/plugin_manager.pro
industrial_camera_optional_runtime.file = \
    $$PWD/industrial_camera_optional_runtime/industrial_camera_optional_runtime.pro
