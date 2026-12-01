#pragma once
#include "MultiCameraVision.h"
namespace VisionRecipe
{
// Recipes contain detector/inspection settings and embedded templates, never source or calibration.
bool save(const QString& path, const MultiVision::Config& config, QString* error);
bool load(const QString& path, const MultiVision::Config& camera, const QString& assetDirectory,
          MultiVision::Config* result, QString* error);
} // namespace VisionRecipe
