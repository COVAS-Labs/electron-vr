#define XR_NO_PROTOTYPES
#define XR_USE_GRAPHICS_API_VULKAN

#include <dlfcn.h>
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>

#include "../openxr_api_layer_protocol_linux.h"
#include "cylinder_prototype.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <chrono>
#include <thread>
#include <poll.h>

namespace {
constexpr char kLayerName[] = "XR_APILAYER_ELECTRON_VR_overlay";
XrInstance g_instance = reinterpret_cast<XrInstance>(0x1001);
XrSession g_session = reinterpret_cast<XrSession>(0x2001);
const XrFrameEndInfo* g_frame = nullptr;
std::vector<bool> g_cylinder_requests;
bool g_reject_cylinder = false;

#define STUB(name, signature) XrResult XRAPI_CALL name signature { return XR_SUCCESS; }
STUB(DestroyInstance, (XrInstance))
STUB(DestroySession, (XrSession))
STUB(DestroySpace, (XrSpace))
STUB(DestroySwapchain, (XrSwapchain))
STUB(CreateReferenceSpace, (XrSession, const XrReferenceSpaceCreateInfo*, XrSpace*))
STUB(CreateSwapchain, (XrSession, const XrSwapchainCreateInfo*, XrSwapchain*))
STUB(AcquireImage, (XrSwapchain, const XrSwapchainImageAcquireInfo*, uint32_t*))
STUB(WaitImage, (XrSwapchain, const XrSwapchainImageWaitInfo*))
STUB(ReleaseImage, (XrSwapchain, const XrSwapchainImageReleaseInfo*))

XrResult XRAPI_CALL CreateSession(XrInstance, const XrSessionCreateInfo*, XrSession* session) { *session = g_session; return XR_SUCCESS; }
XrResult XRAPI_CALL GetSystemProperties(XrInstance, XrSystemId, XrSystemProperties* properties) { properties->graphicsProperties.maxLayerCount = 16; return XR_SUCCESS; }
XrResult XRAPI_CALL GetInstanceProperties(XrInstance, XrInstanceProperties* properties) {
  std::strcpy(properties->runtimeName, "host-runtime-test");
  properties->runtimeVersion = XR_MAKE_VERSION(7, 5, 3);
  return XR_SUCCESS;
}
XrResult XRAPI_CALL EnumerateSpaces(XrSession, uint32_t capacity, uint32_t* count, XrReferenceSpaceType* types) { *count = 0; (void)capacity; (void)types; return XR_SUCCESS; }
XrResult XRAPI_CALL EnumerateFormats(XrSession, uint32_t, uint32_t* count, int64_t*) { *count = 0; return XR_SUCCESS; }
XrResult XRAPI_CALL EnumerateImages(XrSwapchain, uint32_t, uint32_t* count, XrSwapchainImageBaseHeader*) { *count = 0; return XR_SUCCESS; }
XrResult XRAPI_CALL EndFrame(XrSession, const XrFrameEndInfo* frame) { g_frame = frame; return XR_SUCCESS; }
XrResult XRAPI_CALL EnumerateExtensions(const char*, uint32_t capacity, uint32_t* count,
    XrExtensionProperties* extensions) {
  *count = 1;
  if (capacity > 0) std::strcpy(extensions[0].extensionName, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
  return XR_SUCCESS;
}

XrResult XRAPI_CALL Gipa(XrInstance, const char* name, PFN_xrVoidFunction* output) {
  struct Entry { const char* name; PFN_xrVoidFunction function; };
  const Entry entries[] = {
    {"xrEnumerateInstanceExtensionProperties", reinterpret_cast<PFN_xrVoidFunction>(EnumerateExtensions)},
    {"xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction>(DestroyInstance)}, {"xrGetSystemProperties", reinterpret_cast<PFN_xrVoidFunction>(GetSystemProperties)},
    {"xrGetInstanceProperties", reinterpret_cast<PFN_xrVoidFunction>(GetInstanceProperties)},
    {"xrCreateSession", reinterpret_cast<PFN_xrVoidFunction>(CreateSession)}, {"xrDestroySession", reinterpret_cast<PFN_xrVoidFunction>(DestroySession)},
    {"xrEnumerateReferenceSpaces", reinterpret_cast<PFN_xrVoidFunction>(EnumerateSpaces)}, {"xrCreateReferenceSpace", reinterpret_cast<PFN_xrVoidFunction>(CreateReferenceSpace)},
    {"xrDestroySpace", reinterpret_cast<PFN_xrVoidFunction>(DestroySpace)}, {"xrEnumerateSwapchainFormats", reinterpret_cast<PFN_xrVoidFunction>(EnumerateFormats)},
    {"xrCreateSwapchain", reinterpret_cast<PFN_xrVoidFunction>(CreateSwapchain)}, {"xrDestroySwapchain", reinterpret_cast<PFN_xrVoidFunction>(DestroySwapchain)},
    {"xrEnumerateSwapchainImages", reinterpret_cast<PFN_xrVoidFunction>(EnumerateImages)}, {"xrAcquireSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(AcquireImage)},
    {"xrWaitSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(WaitImage)}, {"xrReleaseSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(ReleaseImage)},
    {"xrEndFrame", reinterpret_cast<PFN_xrVoidFunction>(EndFrame)}};
  for (const auto& entry : entries) if (!std::strcmp(name, entry.name)) { *output = entry.function; return XR_SUCCESS; }
  return XR_ERROR_FUNCTION_UNSUPPORTED;
}
XrResult XRAPI_CALL CreateInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layer, XrInstance* instance) {
  if (layer->nextInfo != nullptr) return XR_ERROR_VALIDATION_FAILURE;
  const bool requests_cylinder = electron_vr::openxr_layer::HasEnabledExtension(info, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
  g_cylinder_requests.push_back(requests_cylinder);
  if (requests_cylinder && g_reject_cylinder) return XR_ERROR_EXTENSION_NOT_PRESENT;
  *instance = g_instance;
  return XR_SUCCESS;
}
bool Expect(bool value, const char* message) { if (!value) std::cerr << "FAILED: " << message << '\n'; return value; }

bool TestCylinderNegotiation(const XrNegotiateApiLayerRequest& request, const XrInstanceCreateInfo& create,
    const XrApiLayerCreateInfo& layer) {
  constexpr char opt_in[] = "ELECTRON_VR_OPENXR_CYLINDER_PROTOTYPE";
  const auto test_instance = [&](const std::vector<bool>& expected, const char* message) {
    g_cylinder_requests.clear();
    XrInstance instance = XR_NULL_HANDLE;
    const auto result = request.createApiLayerInstance(&create, &layer, &instance);
    bool passed = Expect(result == XR_SUCCESS && g_cylinder_requests == expected, message);
    if (XR_SUCCEEDED(result)) {
      PFN_xrVoidFunction destroy = nullptr;
      passed &= Expect(request.getInstanceProcAddr(instance, "xrDestroyInstance", &destroy) == XR_SUCCESS &&
        destroy && reinterpret_cast<PFN_xrDestroyInstance>(destroy)(instance) == XR_SUCCESS, "destroys cylinder test instance");
    }
    return passed;
  };
  if (!Expect(unsetenv(opt_in) == 0, "can clear the cylinder opt-in")) return false;
  bool passed = test_instance({false}, "Linux does not request the cylinder by default");
  if (!Expect(setenv(opt_in, "1", 1) == 0, "can enable the cylinder opt-in")) return false;
  passed &= test_instance({true}, "Linux opt-in requests the advertised cylinder");
  g_reject_cylinder = true;
  passed &= test_instance({true, false}, "Linux retries instance creation without a rejected addition");
  g_reject_cylinder = false;
  return Expect(unsetenv(opt_in) == 0, "restores flat mode") && passed;
}

bool TestCylinderSubmission() {
  using namespace electron_vr::openxr_layer;
  XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  const auto* layer = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
  XrFrameEndInfo frame{XR_TYPE_FRAME_END_INFO};
  frame.layerCount = 1;
  frame.layers = &layer;
  XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
  quad.size = {2.4f, 1.35f};
  quad.pose.orientation.w = 1.0f;
  quad.subImage.swapchain = reinterpret_cast<XrSwapchain>(0x4001);
  static std::vector<XrStructureType> submitted_shapes;
  const auto submit = [](XrSession, const XrFrameEndInfo* info) {
    if (info->layerCount != 2 || info->layers[0]->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION)
      return XR_ERROR_VALIDATION_FAILURE;
    const auto* overlay = info->layers[1];
    submitted_shapes.push_back(overlay->type);
    if (overlay->type == XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR) {
      const auto* cylinder = reinterpret_cast<const XrCompositionLayerCylinderKHR*>(overlay);
      return cylinder->subImage.swapchain == reinterpret_cast<XrSwapchain>(0x4001)
        ? XR_ERROR_LAYER_INVALID : XR_ERROR_VALIDATION_FAILURE;
    }
    return XR_SUCCESS;
  };
  CylinderSubmissionState state;
  const auto log = [](const char*, XrResult) {};
  bool passed = Expect(SubmitPrototypeOverlay(submit, g_session, frame, quad, true, state, log) == XR_ERROR_LAYER_INVALID &&
    submitted_shapes == std::vector<XrStructureType>{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR},
    "cylinder reuses the flat texture and does not resubmit a rejected frame");
  passed &= Expect(SubmitPrototypeOverlay(submit, g_session, frame, quad, true, state, log) == XR_SUCCESS &&
    submitted_shapes == std::vector<XrStructureType>{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR, XR_TYPE_COMPOSITION_LAYER_QUAD},
    "the next frame uses the quad after cylinder rejection");
  return passed;
}

bool TestAbstractCompanionAddress() {
  sockaddr_un address{};
  const socklen_t base_length = electron_vr::openxr_layer_linux::MakeSocketAddress(&address);
  const std::string suffix = "-test-" + std::to_string(getpid());
  const size_t used = base_length - offsetof(sockaddr_un, sun_path);
  if (address.sun_family != AF_UNIX || address.sun_path[0] != '\0' ||
      used + suffix.size() > sizeof(address.sun_path)) return Expect(false, "uses a per-user abstract socket");
  std::memcpy(address.sun_path + used, suffix.data(), suffix.size());
  const socklen_t length = base_length + suffix.size();

  const int server = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  if (server < 0) return Expect(false, "creates abstract socket server");
  const bool listening = bind(server, reinterpret_cast<sockaddr*>(&address), length) == 0 && listen(server, 1) == 0;
  const int client = listening ? socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0) : -1;
  const bool connected = client >= 0 && connect(client, reinterpret_cast<sockaddr*>(&address), length) == 0;
  const int peer = connected ? accept4(server, nullptr, nullptr, SOCK_CLOEXEC) : -1;
  ucred credentials{};
  socklen_t credentials_size = sizeof(credentials);
  const bool authenticated = peer >= 0 &&
    getsockopt(peer, SOL_SOCKET, SO_PEERCRED, &credentials, &credentials_size) == 0 &&
    credentials.uid == geteuid();
  if (peer >= 0) close(peer);
  if (client >= 0) close(client);
  close(server);
  return Expect(authenticated, "connects to abstract companion socket with matching UID");
}

bool TestHostPresence() {
  using namespace electron_vr::openxr_layer_linux;
  sockaddr_un address{};
  const socklen_t length = MakeHostSocketAddress(&address, getpid());
  const int client = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  if (client < 0) return false;
  const bool connected = connect(client, reinterpret_cast<sockaddr*>(&address), length) == 0;
  pollfd descriptor{client, POLLIN, 0};
  HostPresence presence{};
  const bool received = connected && poll(&descriptor, 1, 500) > 0 &&
    recv(client, &presence, sizeof(presence), MSG_TRUNC) == sizeof(presence);
  close(client);
  return Expect(received && presence.hello.header.type == MessageType::kHostPresence &&
    presence.hello.header.byte_size == sizeof(presence) && presence.hello.process_id == getpid() &&
    std::strcmp(presence.runtime_name, "host-runtime-test") == 0 &&
    presence.runtime_version == XR_MAKE_VERSION(7, 5, 3) && presence.session_started_at_ms > 0,
    "discovers actual host runtime without opening a companion connection");
}
}  // namespace

int main(int argc, char** argv) {
  bool passed = true;
  passed &= TestAbstractCompanionAddress();
  void* library = dlopen("./libelectron_vr_openxr_layer.so", RTLD_NOW | RTLD_LOCAL);
  const char* load_error = library == nullptr ? dlerror() : nullptr;
  passed &= Expect(library != nullptr, load_error ? load_error : "loads Linux API layer"); if (!library) return 1;
  auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(dlsym(library, "xrNegotiateLoaderApiLayerInterface"));
  XrNegotiateLoaderInfo loader{XR_LOADER_INTERFACE_STRUCT_LOADER_INFO, 1, sizeof(loader), 1, 1, XR_MAKE_VERSION(1,0,0), XR_CURRENT_API_VERSION};
  XrNegotiateApiLayerRequest request{XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST, 1, sizeof(request)};
  passed &= Expect(negotiate && negotiate(&loader, kLayerName, &request) == XR_SUCCESS, "negotiates Linux layer");
  XrApiLayerNextInfo next{XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO, 1, sizeof(next)};
  std::strncpy(next.layerName, kLayerName, sizeof(next.layerName)-1); next.nextGetInstanceProcAddr = Gipa; next.nextCreateApiLayerInstance = CreateInstance;
  XrApiLayerCreateInfo layer{XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO, 1, sizeof(layer)}; layer.nextInfo = &next;
  XrInstanceCreateInfo create{XR_TYPE_INSTANCE_CREATE_INFO}; std::strncpy(create.applicationInfo.applicationName, "linux-ci", XR_MAX_APPLICATION_NAME_SIZE-1);
  passed &= TestCylinderNegotiation(request, create, layer);
  passed &= TestCylinderSubmission();
  XrInstance instance = XR_NULL_HANDLE; passed &= Expect(request.createApiLayerInstance(&create, &layer, &instance) == XR_SUCCESS, "chains instance");
  PFN_xrVoidFunction function = nullptr; request.getInstanceProcAddr(instance, "xrCreateSession", &function);
  XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO}; session_info.systemId = 1; XrSession session = XR_NULL_HANDLE;
  passed &= Expect(reinterpret_cast<PFN_xrCreateSession>(function)(instance, &session_info, &session) == XR_SUCCESS, "unsupported binding passes through");
  request.getInstanceProcAddr(instance, "xrEndFrame", &function); XrFrameEndInfo frame{XR_TYPE_FRAME_END_INFO};
  passed &= Expect(reinterpret_cast<PFN_xrEndFrame>(function)(session, &frame) == XR_SUCCESS && g_frame == &frame, "no companion forwards frame unchanged");
  request.getInstanceProcAddr(instance, "xrDestroySession", &function); reinterpret_cast<PFN_xrDestroySession>(function)(session);
  XrGraphicsBindingVulkanKHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
  session_info.next = &binding;
  for (int iteration = 0; iteration < 2; ++iteration) {
    request.getInstanceProcAddr(instance, "xrCreateSession", &function);
    passed &= Expect(reinterpret_cast<PFN_xrCreateSession>(function)(instance, &session_info, &session) == XR_SUCCESS,
      "creates supported host session");
    passed &= TestHostPresence();
    if (argc == 3 && std::string(argv[1]) == "--host-seconds" && iteration == 0) {
      std::cout << "HOST_READY " << getpid() << std::endl;
      std::this_thread::sleep_for(std::chrono::seconds(std::stoi(argv[2])));
    }
    request.getInstanceProcAddr(instance, "xrDestroySession", &function);
    reinterpret_cast<PFN_xrDestroySession>(function)(session);
    using namespace electron_vr::openxr_layer_linux;
    sockaddr_un address{};
    const socklen_t length = MakeHostSocketAddress(&address, getpid());
    const int client = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    passed &= Expect(client >= 0 && connect(client, reinterpret_cast<sockaddr*>(&address), length) != 0,
      "host discovery disappears after session destruction");
    if (client >= 0) close(client);
  }
  request.getInstanceProcAddr(instance, "xrDestroyInstance", &function); reinterpret_cast<PFN_xrDestroyInstance>(function)(instance);
  dlclose(library); if (passed) std::cout << "Linux OpenXR API-layer tests passed.\n"; return passed ? 0 : 1;
}
