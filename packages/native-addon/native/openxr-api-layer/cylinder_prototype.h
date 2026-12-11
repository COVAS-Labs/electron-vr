#pragma once

#include <openxr/openxr.h>

#include <cmath>
#include <optional>

namespace electron_vr::openxr_layer {

inline std::optional<XrCompositionLayerCylinderKHR> MakePrototypeCylinder(const XrCompositionLayerQuad& quad) {
  constexpr float radius_meters = 2.0f;
  constexpr float full_turn = 6.283185307f;
  const float angle = quad.size.width / radius_meters;
  const float aspect_ratio = quad.size.width / quad.size.height;
  if (!(angle > 0.0f && angle < full_turn && aspect_ratio > 0.0f && std::isfinite(aspect_ratio))) {
    return std::nullopt;
  }

  XrCompositionLayerCylinderKHR cylinder{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
  cylinder.layerFlags = quad.layerFlags;
  cylinder.space = quad.space;
  cylinder.eyeVisibility = quad.eyeVisibility;
  cylinder.subImage = quad.subImage;
  cylinder.pose = quad.pose;
  cylinder.radius = radius_meters;
  cylinder.centralAngle = angle;
  cylinder.aspectRatio = aspect_ratio;

  // OpenXR places the origin on the cylinder's axis, not on the visible surface.
  // Offset by the quad's rotated +Z so the middle of the canvas stays put.
  const auto& q = quad.pose.orientation;
  cylinder.pose.position.x += radius_meters * (2.0f * (q.x * q.z + q.w * q.y));
  cylinder.pose.position.y += radius_meters * (2.0f * (q.y * q.z - q.w * q.x));
  cylinder.pose.position.z += radius_meters * (1.0f - 2.0f * (q.x * q.x + q.y * q.y));
  return cylinder;
}

}  // namespace electron_vr::openxr_layer
