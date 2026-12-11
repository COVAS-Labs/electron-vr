#pragma once

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <vector>

namespace electron_vr::openxr_layer {

inline bool HasEnabledExtension(const XrInstanceCreateInfo* info, const char* name) {
  for (uint32_t index = 0; index < info->enabledExtensionCount; ++index) {
    if (info->enabledExtensionNames[index] != nullptr && std::strcmp(info->enabledExtensionNames[index], name) == 0) return true;
  }
  return false;
}

template <typename Log>
XrResult CreateInstanceWithCylinderPrototype(const XrInstanceCreateInfo* info,
    const XrApiLayerNextInfo& next, const XrApiLayerCreateInfo& downstream_info, XrInstance* instance,
    bool& cylinder_enabled, const Log& log) {
  constexpr const char* extension = XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME;
  const bool requested_by_host = HasEnabledExtension(info, extension);
  std::vector<const char*> requested_extensions;
  XrInstanceCreateInfo modified_info = *info;
  bool add_extension = false;
  if (requested_by_host) {
    log("extension already requested by host", XR_SUCCESS);
  } else {
    PFN_xrVoidFunction function = nullptr;
    XrResult query = next.nextGetInstanceProcAddr(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", &function);
    if (XR_SUCCEEDED(query) && function == nullptr) query = XR_ERROR_FUNCTION_UNSUPPORTED;
    if (XR_SUCCEEDED(query)) {
      const auto enumerate = reinterpret_cast<PFN_xrEnumerateInstanceExtensionProperties>(function);
      uint32_t count = 0;
      query = enumerate(nullptr, 0, &count, nullptr);
      if (XR_SUCCEEDED(query) && count > 0) {
        std::vector<XrExtensionProperties> extensions(count, {XR_TYPE_EXTENSION_PROPERTIES});
        query = enumerate(nullptr, count, &count, extensions.data());
        if (XR_SUCCEEDED(query) && count <= extensions.size()) {
          add_extension = std::any_of(extensions.begin(), extensions.begin() + count, [](const auto& candidate) {
            return std::strcmp(candidate.extensionName, extension) == 0;
          });
        }
      }
    }
    log(XR_FAILED(query) ? "extension query failed; probing support during instance creation" :
      add_extension ? "extension advertised" : "extension unavailable; using flat overlay", query);
    if (XR_FAILED(query)) add_extension = true;
    if (add_extension) {
      for (uint32_t index = 0; index < info->enabledExtensionCount; ++index) {
        requested_extensions.push_back(info->enabledExtensionNames[index]);
      }
      requested_extensions.push_back(extension);
      modified_info.enabledExtensionCount = static_cast<uint32_t>(requested_extensions.size());
      modified_info.enabledExtensionNames = requested_extensions.data();
    }
  }

  XrResult result = next.nextCreateApiLayerInstance(&modified_info, &downstream_info, instance);
  if (add_extension && result == XR_ERROR_EXTENSION_NOT_PRESENT) {
    log("extension rejected at instance creation; retrying without it", result);
    return next.nextCreateApiLayerInstance(info, &downstream_info, instance);
  }
  if (requested_by_host || add_extension) {
    cylinder_enabled = XR_SUCCEEDED(result);
    log(cylinder_enabled ? "extension enabled" : "instance creation failed", result);
  }
  return result;
}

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

struct CylinderSubmissionState {
  bool reported = false;
  bool rejected = false;
};

template <typename Log>
XrResult SubmitPrototypeOverlay(PFN_xrEndFrame end_frame, XrSession session, const XrFrameEndInfo& info,
    const XrCompositionLayerQuad& quad, bool cylinder_enabled, CylinderSubmissionState& state, const Log& log) {
  const auto cylinder = cylinder_enabled && !state.rejected && info.layerCount > 0
    ? MakePrototypeCylinder(quad) : std::nullopt;
  std::vector<const XrCompositionLayerBaseHeader*> layers;
  if (info.layerCount > 0) layers.assign(info.layers, info.layers + info.layerCount);
  layers.push_back(cylinder ? reinterpret_cast<const XrCompositionLayerBaseHeader*>(&*cylinder)
                            : reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad));
  XrFrameEndInfo modified = info;
  modified.layerCount = static_cast<uint32_t>(layers.size());
  modified.layers = layers.data();
  const XrResult result = end_frame(session, &modified);
  if (cylinder && (XR_FAILED(result) || !state.reported)) {
    state.rejected = XR_FAILED(result);
    state.reported = true;
    // xrEndFrame must not be submitted twice for the same frame.
    log(state.rejected ? "cylinder rejected; next frame uses flat overlay" : "cylinder accepted at xrEndFrame", result);
  }
  return result;
}

}  // namespace electron_vr::openxr_layer
