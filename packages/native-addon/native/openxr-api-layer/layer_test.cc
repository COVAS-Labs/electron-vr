#define XR_NO_PROTOTYPES
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D12

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_platform.h>

#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "../openxr_api_layer_protocol.h"
#include "cylinder_prototype.h"

namespace {

using Microsoft::WRL::ComPtr;

constexpr char kLayerName[] = "XR_APILAYER_ELECTRON_VR_overlay";

XrInstance g_instance = (XrInstance)0x1001;
XrSession g_session = (XrSession)0x2001;
const XrFrameEndInfo* g_forwarded_frame = nullptr;
uint32_t g_create_instance_calls = 0;
uint32_t g_destroy_instance_calls = 0;
uint32_t g_create_session_calls = 0;
uint32_t g_destroy_session_calls = 0;
uint32_t g_end_frame_calls = 0;
bool g_advertise_cylinder = false;
bool g_reject_cylinder = false;
bool g_enumeration_available = true;
bool g_reject_null_instance_enumeration = false;
std::vector<uint32_t> g_cylinder_requests;

bool Expect(bool condition, const char* message) {
  if (condition) return true;
  std::cerr << "FAILED: " << message << std::endl;
  return false;
}

XrResult XRAPI_CALL StubDestroyInstance(XrInstance instance) {
  if (instance != g_instance) return XR_ERROR_HANDLE_INVALID;
  ++g_destroy_instance_calls;
  return XR_SUCCESS;
}

XrResult XRAPI_CALL StubGetSystemProperties(XrInstance, XrSystemId, XrSystemProperties* properties) {
  if (properties == nullptr) return XR_ERROR_VALIDATION_FAILURE;
  properties->graphicsProperties.maxLayerCount = 16;
  return XR_SUCCESS;
}

XrResult XRAPI_CALL StubCreateSession(XrInstance instance, const XrSessionCreateInfo*, XrSession* session) {
  if (instance != g_instance || session == nullptr) return XR_ERROR_VALIDATION_FAILURE;
  ++g_create_session_calls;
  *session = g_session;
  return XR_SUCCESS;
}

XrResult XRAPI_CALL StubDestroySession(XrSession session) {
  if (session != g_session) return XR_ERROR_HANDLE_INVALID;
  ++g_destroy_session_calls;
  return XR_SUCCESS;
}

XrResult XRAPI_CALL StubEnumerateReferenceSpaces(XrSession, uint32_t capacity, uint32_t* count, XrReferenceSpaceType* spaces) {
  if (count == nullptr) return XR_ERROR_VALIDATION_FAILURE;
  *count = 2;
  if (capacity >= 2 && spaces != nullptr) {
    spaces[0] = XR_REFERENCE_SPACE_TYPE_VIEW;
    spaces[1] = XR_REFERENCE_SPACE_TYPE_LOCAL;
  }
  return XR_SUCCESS;
}

XrResult XRAPI_CALL StubCreateReferenceSpace(XrSession, const XrReferenceSpaceCreateInfo*, XrSpace*) {
  return XR_ERROR_FEATURE_UNSUPPORTED;
}

XrResult XRAPI_CALL StubDestroySpace(XrSpace) { return XR_SUCCESS; }

XrResult XRAPI_CALL StubEnumerateSwapchainFormats(XrSession, uint32_t, uint32_t* count, int64_t*) {
  if (count != nullptr) *count = 0;
  return XR_SUCCESS;
}

XrResult XRAPI_CALL StubCreateSwapchain(XrSession, const XrSwapchainCreateInfo*, XrSwapchain*) {
  return XR_ERROR_FEATURE_UNSUPPORTED;
}

XrResult XRAPI_CALL StubDestroySwapchain(XrSwapchain) { return XR_SUCCESS; }

XrResult XRAPI_CALL StubEnumerateSwapchainImages(
    XrSwapchain, uint32_t, uint32_t* count, XrSwapchainImageBaseHeader*) {
  if (count != nullptr) *count = 0;
  return XR_SUCCESS;
}

XrResult XRAPI_CALL StubAcquireSwapchainImage(
    XrSwapchain, const XrSwapchainImageAcquireInfo*, uint32_t*) {
  return XR_ERROR_FEATURE_UNSUPPORTED;
}

XrResult XRAPI_CALL StubWaitSwapchainImage(XrSwapchain, const XrSwapchainImageWaitInfo*) {
  return XR_ERROR_FEATURE_UNSUPPORTED;
}

XrResult XRAPI_CALL StubReleaseSwapchainImage(XrSwapchain, const XrSwapchainImageReleaseInfo*) {
  return XR_ERROR_FEATURE_UNSUPPORTED;
}

XrResult XRAPI_CALL StubEndFrame(XrSession session, const XrFrameEndInfo* frame) {
  if (session != g_session) return XR_ERROR_HANDLE_INVALID;
  ++g_end_frame_calls;
  g_forwarded_frame = frame;
  return XR_SUCCESS;
}

XrResult XRAPI_CALL StubEnumerateExtensions(const char* layer, uint32_t capacity,
    uint32_t* count, XrExtensionProperties* extensions) {
  if (layer != nullptr || count == nullptr) return XR_ERROR_VALIDATION_FAILURE;
  *count = g_advertise_cylinder ? 1 : 0;
  if (*count != 0 && capacity > 0) {
    if (extensions == nullptr || extensions[0].type != XR_TYPE_EXTENSION_PROPERTIES) return XR_ERROR_VALIDATION_FAILURE;
    std::strcpy(extensions[0].extensionName, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
    extensions[0].extensionVersion = XR_KHR_composition_layer_cylinder_SPEC_VERSION;
  }
  return XR_SUCCESS;
}

XrResult XRAPI_CALL StubGetInstanceProcAddr(
    XrInstance instance,
    const char* name,
    PFN_xrVoidFunction* function) {
  if (name == nullptr || function == nullptr) return XR_ERROR_VALIDATION_FAILURE;
  if (instance == XR_NULL_HANDLE && g_reject_null_instance_enumeration &&
      std::strcmp(name, "xrEnumerateInstanceExtensionProperties") == 0) {
    return XR_ERROR_HANDLE_INVALID;
  }
  if (g_enumeration_available && std::strcmp(name, "xrEnumerateInstanceExtensionProperties") == 0) {
    *function = reinterpret_cast<PFN_xrVoidFunction>(StubEnumerateExtensions);
    return XR_SUCCESS;
  }
  struct Entry {
    const char* name;
    PFN_xrVoidFunction function;
  };
  const Entry entries[] = {
    {"xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction>(StubDestroyInstance)},
    {"xrGetSystemProperties", reinterpret_cast<PFN_xrVoidFunction>(StubGetSystemProperties)},
    {"xrCreateSession", reinterpret_cast<PFN_xrVoidFunction>(StubCreateSession)},
    {"xrDestroySession", reinterpret_cast<PFN_xrVoidFunction>(StubDestroySession)},
    {"xrEnumerateReferenceSpaces", reinterpret_cast<PFN_xrVoidFunction>(StubEnumerateReferenceSpaces)},
    {"xrCreateReferenceSpace", reinterpret_cast<PFN_xrVoidFunction>(StubCreateReferenceSpace)},
    {"xrDestroySpace", reinterpret_cast<PFN_xrVoidFunction>(StubDestroySpace)},
    {"xrEnumerateSwapchainFormats", reinterpret_cast<PFN_xrVoidFunction>(StubEnumerateSwapchainFormats)},
    {"xrCreateSwapchain", reinterpret_cast<PFN_xrVoidFunction>(StubCreateSwapchain)},
    {"xrDestroySwapchain", reinterpret_cast<PFN_xrVoidFunction>(StubDestroySwapchain)},
    {"xrEnumerateSwapchainImages", reinterpret_cast<PFN_xrVoidFunction>(StubEnumerateSwapchainImages)},
    {"xrAcquireSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(StubAcquireSwapchainImage)},
    {"xrWaitSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(StubWaitSwapchainImage)},
    {"xrReleaseSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(StubReleaseSwapchainImage)},
    {"xrEndFrame", reinterpret_cast<PFN_xrVoidFunction>(StubEndFrame)},
  };
  for (const Entry& entry : entries) {
    if (std::strcmp(name, entry.name) == 0) {
      *function = entry.function;
      return XR_SUCCESS;
    }
  }
  *function = nullptr;
  return XR_ERROR_FUNCTION_UNSUPPORTED;
}

XrResult XRAPI_CALL StubCreateApiLayerInstance(
    const XrInstanceCreateInfo* info,
    const XrApiLayerCreateInfo* layer_info,
    XrInstance* instance) {
  if (instance == nullptr || layer_info == nullptr || layer_info->nextInfo != nullptr) {
    return XR_ERROR_VALIDATION_FAILURE;
  }
  ++g_create_instance_calls;
  uint32_t cylinders = 0;
  bool has_graphics = false;
  for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
    const char* name = info->enabledExtensionNames[i];
    if (std::strcmp(name, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME) == 0) ++cylinders;
    if (std::strcmp(name, XR_KHR_D3D12_ENABLE_EXTENSION_NAME) == 0) has_graphics = true;
  }
  g_cylinder_requests.push_back(cylinders);
  if (!has_graphics) return XR_ERROR_VALIDATION_FAILURE;
  if (g_reject_cylinder && cylinders != 0) return XR_ERROR_EXTENSION_NOT_PRESENT;
  *instance = g_instance;
  return XR_SUCCESS;
}

std::wstring LayerPath() {
  std::vector<wchar_t> path(32768);
  const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  std::wstring executable(path.data(), length);
  const size_t separator = executable.find_last_of(L"\\/");
  return executable.substr(0, separator + 1) + L"electron_vr_openxr_layer.dll";
}

bool TestCylinderGeometry() {
  XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
  quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
  quad.space = reinterpret_cast<XrSpace>(0x3001);
  quad.subImage.swapchain = reinterpret_cast<XrSwapchain>(0x4001);
  quad.subImage.imageRect.extent = {1920, 1080};
  quad.pose = {{0.0f, std::sqrt(0.5f), 0.0f, std::sqrt(0.5f)}, {-2.0f, 1.4f, 0.0f}};
  quad.size = {2.4f, 1.35f};
  const auto cylinder = electron_vr::openxr_layer::MakePrototypeCylinder(quad);
  if (!Expect(cylinder.has_value(), "valid 16:9 canvas produces a cylinder")) return false;
  const auto close = [](float actual, float expected) { return std::abs(actual - expected) < 0.0001f; };
  bool passed = Expect(
    close(cylinder->centralAngle * (180.0f / 3.14159265f), 68.75494f),
    "default 2.4 m canvas covers about 69 degrees on the 2 m cylinder");
  passed &= Expect(close(cylinder->pose.position.x, 0.0f) && close(cylinder->pose.position.y, 1.4f) &&
    close(cylinder->pose.position.z, 0.0f), "yaw rotates axis offset so the canvas midpoint stays fixed");
  passed &= Expect(close(cylinder->radius * cylinder->centralAngle / cylinder->aspectRatio, quad.size.height),
    "curving the canvas also preserves its height");
  passed &= Expect(cylinder->space == quad.space && cylinder->layerFlags == quad.layerFlags &&
    cylinder->subImage.swapchain == quad.subImage.swapchain, "cylinder reuses the tracked space and transparent texture");
  quad.size.height = 0.0f;
  passed &= Expect(!electron_vr::openxr_layer::MakePrototypeCylinder(quad),
    "invalid aspect ratio falls back to the quad");
  return passed;
}

bool TestCylinderNegotiation(const XrNegotiateApiLayerRequest& request, XrInstanceCreateInfo info,
    const XrApiLayerCreateInfo& layer_info) {
  bool passed = true;
  std::strcpy(info.applicationInfo.applicationName, "Elite Dangerous (EDVR)");
  const std::wstring dll = LayerPath();
  const std::wstring marker = dll.substr(0, dll.find_last_of(L"\\/") + 1) + L"cylinder-prototype.enabled";
  if (!Expect(GetFileAttributesW(marker.c_str()) == INVALID_FILE_ATTRIBUTES, "test marker does not already exist")) return false;

  const auto test_instance = [&](const char* description, const std::vector<uint32_t>& expected) {
    g_cylinder_requests.clear();
    XrInstance instance = XR_NULL_HANDLE;
    const XrResult result = request.createApiLayerInstance(&info, &layer_info, &instance);
    passed &= Expect(result == XR_SUCCESS && g_cylinder_requests == expected, description);
    if (XR_SUCCEEDED(result)) {
      PFN_xrVoidFunction function = nullptr;
      if (request.getInstanceProcAddr(instance, "xrDestroyInstance", &function) == XR_SUCCESS && function != nullptr) {
        passed &= Expect(reinterpret_cast<PFN_xrDestroyInstance>(function)(instance) == XR_SUCCESS,
          "destroy test instance");
      } else {
        passed &= Expect(false, "resolve xrDestroyInstance for test instance");
      }
    }
  };
  g_advertise_cylinder = true;
  test_instance("default path does not request the available cylinder extension", {0});
  const HANDLE marker_file = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (!Expect(marker_file != INVALID_HANDLE_VALUE, "test can create an opt-in beside the DLL")) return false;
  CloseHandle(marker_file);
  test_instance("prototype requests the advertised extension alongside existing extensions", {1});
  g_reject_cylinder = true;
  test_instance("a rejected addition retries with the original instance info", {1, 0});
  g_reject_cylinder = false;
  g_advertise_cylinder = false;
  test_instance("unavailable extension leaves the instance untouched", {0});
  g_advertise_cylinder = true;
  g_reject_null_instance_enumeration = true;
  test_instance("a null-instance enumeration failure probes the extension during instance creation", {1});
  g_reject_cylinder = true;
  test_instance("a null-instance query failure falls back when the runtime rejects the extension", {1, 0});
  g_reject_cylinder = false;
  g_reject_null_instance_enumeration = false;
  g_enumeration_available = false;
  test_instance("a layer hiding enumeration probes the extension during instance creation", {1});
  const char* extensions[] = {XR_KHR_D3D12_ENABLE_EXTENSION_NAME, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME};
  info.enabledExtensionCount = 2;
  info.enabledExtensionNames = extensions;
  test_instance("an extension already requested by ED-UP is not appended again", {1});
  passed &= Expect(DeleteFileW(marker.c_str()), "remove the marker created by this test");
  return passed;
}

}  // namespace

int wmain() {
  bool passed = true;
  HMODULE layer = LoadLibraryW(LayerPath().c_str());
  passed &= Expect(layer != nullptr, "API-layer DLL loads");
  if (layer == nullptr) return 1;

  const auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(
    GetProcAddress(layer, "xrNegotiateLoaderApiLayerInterface"));
  passed &= Expect(negotiate != nullptr, "negotiation export exists");
  if (negotiate == nullptr) {
    FreeLibrary(layer);
    return 1;
  }

  XrNegotiateLoaderInfo loader_info{};
  loader_info.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
  loader_info.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
  loader_info.structSize = sizeof(loader_info);
  loader_info.minInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
  loader_info.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
  loader_info.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
  loader_info.maxApiVersion = XR_CURRENT_API_VERSION;

  XrNegotiateApiLayerRequest request{};
  request.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST;
  request.structVersion = XR_API_LAYER_INFO_STRUCT_VERSION;
  request.structSize = sizeof(request);

  passed &= Expect(
    XR_FAILED(negotiate(&loader_info, "XR_APILAYER_INVALID", &request)),
    "negotiation rejects a different layer name");
  passed &= Expect(
    negotiate(&loader_info, kLayerName, &request) == XR_SUCCESS,
    "negotiation accepts the supported loader interface");
  passed &= Expect(request.getInstanceProcAddr != nullptr, "negotiation returns xrGetInstanceProcAddr");
  passed &= Expect(request.createApiLayerInstance != nullptr, "negotiation returns xrCreateApiLayerInstance");

  XrApiLayerNextInfo next_info{};
  next_info.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO;
  next_info.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION;
  next_info.structSize = sizeof(next_info);
  std::strncpy(next_info.layerName, "XR_APILAYER_INVALID", sizeof(next_info.layerName) - 1);
  next_info.nextGetInstanceProcAddr = StubGetInstanceProcAddr;
  next_info.nextCreateApiLayerInstance = StubCreateApiLayerInstance;

  XrApiLayerCreateInfo layer_info{};
  layer_info.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO;
  layer_info.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION;
  layer_info.structSize = sizeof(layer_info);
  layer_info.nextInfo = &next_info;

  XrInstanceCreateInfo instance_info{XR_TYPE_INSTANCE_CREATE_INFO};
  std::strncpy(instance_info.applicationInfo.applicationName, "electron-vr-ci", XR_MAX_APPLICATION_NAME_SIZE - 1);
  instance_info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
  const char* extensions[] = {XR_KHR_D3D12_ENABLE_EXTENSION_NAME};
  instance_info.enabledExtensionCount = 1;
  instance_info.enabledExtensionNames = extensions;
  XrInstance instance = XR_NULL_HANDLE;
  passed &= Expect(
    XR_FAILED(request.createApiLayerInstance(&instance_info, &layer_info, &instance)) && g_create_instance_calls == 0,
    "instance creation rejects a mismatched layer chain node");
  std::memset(next_info.layerName, 0, sizeof(next_info.layerName));
  std::strncpy(next_info.layerName, kLayerName, sizeof(next_info.layerName) - 1);
  passed &= Expect(
    request.createApiLayerInstance(&instance_info, &layer_info, &instance) == XR_SUCCESS,
    "layer chains instance creation");
  passed &= Expect(instance == g_instance && g_create_instance_calls == 1, "downstream instance is preserved");

  PFN_xrVoidFunction function = nullptr;
  passed &= Expect(
    request.getInstanceProcAddr(instance, "xrCreateSession", &function) == XR_SUCCESS && function != nullptr,
    "layer exposes intercepted xrCreateSession");
  const auto create_session = reinterpret_cast<PFN_xrCreateSession>(function);
  ComPtr<IDXGIFactory4> factory;
  ComPtr<IDXGIAdapter> warp_adapter;
  ComPtr<ID3D12Device> d3d12_device;
  ComPtr<ID3D12CommandQueue> d3d12_queue;
  passed &= Expect(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))), "creates DXGI factory for D3D12 WARP test");
  passed &= Expect(factory != nullptr && SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp_adapter))), "finds WARP adapter");
  passed &= Expect(warp_adapter != nullptr && SUCCEEDED(D3D12CreateDevice(
    warp_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d3d12_device))), "creates D3D12 WARP device");
  D3D12_COMMAND_QUEUE_DESC queue_desc{};
  queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  passed &= Expect(d3d12_device != nullptr && SUCCEEDED(d3d12_device->CreateCommandQueue(
    &queue_desc, IID_PPV_ARGS(&d3d12_queue))), "creates D3D12 direct command queue");
  XrGraphicsBindingD3D12KHR graphics_binding{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
  graphics_binding.device = d3d12_device.Get();
  graphics_binding.queue = d3d12_queue.Get();
  XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
  session_info.next = &graphics_binding;
  session_info.systemId = 1;
  XrSession session = XR_NULL_HANDLE;
  passed &= Expect(create_session(instance, &session_info, &session) == XR_SUCCESS, "D3D12 session creation passes through");
  passed &= Expect(session == g_session && g_create_session_calls == 1, "downstream session is preserved");
  const std::wstring host_mapping_name = std::wstring(electron_vr::openxr_layer::kHostPresenceMappingPrefix) +
    std::to_wstring(GetCurrentProcessId());
  HANDLE host_mapping = OpenFileMappingW(
    FILE_MAP_READ, FALSE, host_mapping_name.c_str());
  passed &= Expect(host_mapping != nullptr, "compatible session publishes host presence");
  const auto* host = host_mapping == nullptr ? nullptr : static_cast<const electron_vr::openxr_layer::HostPresence*>(
    MapViewOfFile(host_mapping, FILE_MAP_READ, 0, 0, sizeof(electron_vr::openxr_layer::HostPresence)));
  passed &= Expect(host != nullptr && host->hello.process_id == GetCurrentProcessId() &&
    host->hello.graphics_api == electron_vr::openxr_layer::GraphicsApi::kD3D12 &&
    std::strcmp(host->hello.application_name, "electron-vr-ci") == 0,
    "host presence identifies the OpenXR application and graphics API");
  if (host != nullptr) UnmapViewOfFile(host);
  if (host_mapping != nullptr) CloseHandle(host_mapping);

  function = nullptr;
  request.getInstanceProcAddr(instance, "xrEndFrame", &function);
  const auto end_frame = reinterpret_cast<PFN_xrEndFrame>(function);
  XrFrameEndInfo frame{XR_TYPE_FRAME_END_INFO};
  frame.displayTime = 123;
  frame.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  passed &= Expect(end_frame(session, &frame) == XR_SUCCESS, "frame submission passes through");
  passed &= Expect(g_end_frame_calls == 1 && g_forwarded_frame == &frame, "no-companion frame is forwarded unchanged");

  function = nullptr;
  request.getInstanceProcAddr(instance, "xrDestroySession", &function);
  passed &= Expect(
    reinterpret_cast<PFN_xrDestroySession>(function)(session) == XR_SUCCESS && g_destroy_session_calls == 1,
    "session destruction passes through");
  host_mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, host_mapping_name.c_str());
  passed &= Expect(host_mapping == nullptr, "session destruction clears host presence");
  if (host_mapping != nullptr) CloseHandle(host_mapping);

  function = nullptr;
  request.getInstanceProcAddr(instance, "xrDestroyInstance", &function);
  passed &= Expect(
    reinterpret_cast<PFN_xrDestroyInstance>(function)(instance) == XR_SUCCESS && g_destroy_instance_calls == 1,
    "instance destruction passes through");

  passed &= TestCylinderGeometry();
  passed &= TestCylinderNegotiation(request, instance_info, layer_info);
  FreeLibrary(layer);
  if (passed) std::cout << "OpenXR API-layer negotiation and pass-through tests passed." << std::endl;
  return passed ? 0 : 1;
}
