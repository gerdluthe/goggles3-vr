// Stands in for vrserver and vrcompositor: loads the driver, activates it and presents pictures.
#include <winsock2.h>
#include <windows.h>
#include <d3d11.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
#include <openvr_driver.h>
using namespace vr;
static std::string dir; static std::atomic<ITrackedDeviceServerDriver *> dev{nullptr};
static std::atomic<int> poses{0}; static DriverPose_t last;
struct Host : IVRServerDriverHost {
    bool TrackedDeviceAdded(const char *n, ETrackedDeviceClass c, ITrackedDeviceServerDriver *d) override { printf("added %s class %d\n", n, c); dev = d; return true; }
    void TrackedDevicePoseUpdated(uint32_t, const DriverPose_t &p, uint32_t n) override { if (n != sizeof p) printf("BAD pose size\n"); last = p; poses++; }
    void VsyncEvent(double) override {} void VendorSpecificEvent(uint32_t, EVREventType, const VREvent_Data_t &, double) override {}
    bool IsExiting() override { return false; } bool PollNextEvent(VREvent_t *, uint32_t) override { return false; }
    void GetRawTrackedDevicePoses(float, TrackedDevicePose_t *, uint32_t) override {} void RequestRestart(const char *, const char *, const char *, const char *) override {}
    uint32_t GetFrameTimings(Compositor_FrameTiming *, uint32_t) override { return 0; }
    void SetDisplayEyeToHead(uint32_t, const HmdMatrix34_t &l, const HmdMatrix34_t &r) override { printf("eyes %.4f %.4f\n", l.m[0][3], r.m[0][3]); }
    void SetDisplayProjectionRaw(uint32_t, const HmdRect2_t &, const HmdRect2_t &) override {} void SetRecommendedRenderTargetSize(uint32_t, uint32_t, uint32_t) override {}
} host;
struct Props : IVRProperties {
    ETrackedPropertyError ReadPropertyBatch(PropertyContainerHandle_t, PropertyRead_t *b, uint32_t n) override {
        for (uint32_t i = 0; i < n; i++) { b[i].unRequiredBufferSize = (uint32_t)dir.size() + 1; b[i].unTag = k_unStringPropertyTag; if (b[i].unBufferSize < dir.size() + 1) { b[i].eError = TrackedProp_BufferTooSmall; return TrackedProp_BufferTooSmall; } memcpy(b[i].pvBuffer, dir.c_str(), dir.size() + 1); b[i].eError = TrackedProp_Success; } return TrackedProp_Success; }
    ETrackedPropertyError WritePropertyBatch(PropertyContainerHandle_t, PropertyWrite_t *b, uint32_t n) override {
        for (uint32_t i = 0; i < n; i++) if (b[i].unTag == k_unStringPropertyTag) printf("prop %d = %s\n", b[i].prop, (char *)b[i].pvBuffer); return TrackedProp_Success; }
    const char *GetPropErrorNameFromEnum(ETrackedPropertyError) override { return ""; } PropertyContainerHandle_t TrackedDeviceToPropertyContainer(TrackedDeviceIndex_t) override { return 5; }
} props;
struct Sett : IVRSettings {
    std::map<std::string, float> f;
    const char *GetSettingsErrorNameFromEnum(EVRSettingsError) override { return ""; } void SetBool(const char *, const char *, bool, EVRSettingsError *) override {} void SetInt32(const char *, const char *k, int32_t v, EVRSettingsError *) override { printf("setting %s = %d\n", k, v); }
    void SetFloat(const char *, const char *k, float v, EVRSettingsError *) override { printf("setting %s = %.1f\n", k, v); f[k] = v; } void SetString(const char *, const char *, const char *, EVRSettingsError *) override {}
    bool GetBool(const char *, const char *k, EVRSettingsError *e) override { if (e) *e = VRSettingsError_None; return !strcmp(k, "fineRender") && !getenv("COARSE"); }
    int32_t GetInt32(const char *, const char *, EVRSettingsError *e) override { if (e) *e = VRSettingsError_None; const char *m = getenv("MODE"); return m ? atoi(m) : 0; } float GetFloat(const char *, const char *, EVRSettingsError *e) override { if (e) *e = VRSettingsError_UnsetSettingHasNoDefault; return 0; }
    void GetString(const char *, const char *, char *v, uint32_t, EVRSettingsError *) override { *v = 0; } void RemoveSection(const char *, EVRSettingsError *) override {} void RemoveKeyInSection(const char *, const char *, EVRSettingsError *) override {}
} sett;
struct Logger : IVRDriverLog { void Log(const char *m) override { printf("LOG %s", m); fflush(stdout); } } logger;
struct Input : IVRDriverInput {
    EVRInputError CreateBooleanComponent(PropertyContainerHandle_t, const char *n, VRInputComponentHandle_t *h) override { static int k = 0; printf("input %s\n", n); *h = ++k; return VRInputError_None; }
    EVRInputError UpdateBooleanComponent(VRInputComponentHandle_t h, bool v, double) override { printf("input %d = %d\n", (int)h, v); return VRInputError_None; }
    EVRInputError CreateScalarComponent(PropertyContainerHandle_t, const char *, VRInputComponentHandle_t *, EVRScalarType, EVRScalarUnits) override { return VRInputError_None; } EVRInputError UpdateScalarComponent(VRInputComponentHandle_t, float, double) override { return VRInputError_None; }
    EVRInputError CreateHapticComponent(PropertyContainerHandle_t, const char *, VRInputComponentHandle_t *) override { return VRInputError_None; }
    EVRInputError CreateSkeletonComponent(PropertyContainerHandle_t, const char *, const char *, const char *, EVRSkeletalTrackingLevel, const VRBoneTransform_t *, uint32_t, VRInputComponentHandle_t *) override { return VRInputError_None; }
    EVRInputError UpdateSkeletonComponent(VRInputComponentHandle_t, EVRSkeletalMotionRange, const VRBoneTransform_t *, uint32_t) override { return VRInputError_None; }
    EVRInputError CreatePoseComponent(PropertyContainerHandle_t, const char *, VRInputComponentHandle_t *) override { return VRInputError_None; } EVRInputError UpdatePoseComponent(VRInputComponentHandle_t, const HmdMatrix34_t *, double) override { return VRInputError_None; }
    EVRInputError CreateEyeTrackingComponent(PropertyContainerHandle_t, const char *, VRInputComponentHandle_t *) override { return VRInputError_None; } EVRInputError UpdateEyeTrackingComponent(VRInputComponentHandle_t, const VREyeTrackingData_t *, double) override { return VRInputError_None; }
} input;
struct Ctx : IVRDriverContext {
    void *GetGenericInterface(const char *n, EVRInitError *e) override {
        if (e) *e = VRInitError_None; std::string s = n;
        if (s == IVRServerDriverHost_Version) return (IVRServerDriverHost *)&host; if (s == IVRProperties_Version) return (IVRProperties *)&props; if (s == IVRSettings_Version) return (IVRSettings *)&sett;
        if (s == IVRDriverLog_Version) return (IVRDriverLog *)&logger; if (s == IVRDriverInput_Version) return (IVRDriverInput *)&input; return (void *)this; }
    DriverHandle_t GetDriverHandle() override { return 1; }
} ctx;

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    dir = argv[1]; int secs = argc > 2 ? atoi(argv[2]) : 20; double quietFrom = argc > 4 ? atof(argv[3]) : 1e9, quietTo = argc > 4 ? atof(argv[4]) : 1e9;   // no layers in between, as while a scene loads
    HMODULE lib = LoadLibraryA((dir + "\\bin\\win64\\driver_goggles3.dll").c_str()); if (!lib) { printf("load %lu\n", GetLastError()); return 1; }
    auto fac = (void *(*)(const char *, int *))(void *)GetProcAddress(lib, "HmdDriverFactory"); int rc = 0;
    auto *p = (IServerTrackedDeviceProvider *)fac(IServerTrackedDeviceProvider_Version, &rc);
    EVRInitError e = p->Init(&ctx); printf("Init %d\n", e); if (e) return 1;
    ITrackedDeviceServerDriver *d = dev; printf("Activate %d\n", d->Activate(0));
    auto *disp = (IVRDisplayComponent *)d->GetComponent(IVRDisplayComponent_Version); auto *dm = (IVRDriverDirectModeComponent *)d->GetComponent(IVRDriverDirectModeComponent_Version);
    float l, r, t, b; disp->GetProjectionRaw(Eye_Left, &l, &r, &t, &b); uint32_t w, h; disp->GetRecommendedRenderTargetSize(&w, &h); if (const char *k = getenv("SCALE")) { w = w * atoi(k) / 100; h = h * atoi(k) / 100; } printf("projection %.4f %.4f %.4f %.4f render %ux%u\n", l, r, t, b, w, h);
    IVRDriverDirectModeComponent::SwapTextureSetDesc_t sd{w, h, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 1}, od{512, 512, DXGI_FORMAT_R8G8B8A8_UNORM, 1};
    IVRDriverDirectModeComponent::SwapTextureSet_t eye[2], over; dm->CreateSwapTextureSet(77, &sd, &eye[0]); dm->CreateSwapTextureSet(77, &sd, &eye[1]); dm->CreateSwapTextureSet(78, &od, &over);
    if (!eye[1].rSharedTextureHandles[2]) return 1;
    auto fill = [](SharedTextureHandle_t th, uint32_t w, uint32_t h, auto px) { auto *t = (ID3D11Texture2D *)(uintptr_t)th; ID3D11Device *v; t->GetDevice(&v); ID3D11DeviceContext *c; v->GetImmediateContext(&c); std::vector<uint32_t> m(w * h); for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) m[y * w + x] = px(x, y); c->UpdateSubresource(t, 0, nullptr, m.data(), w * 4, 0); c->Release(); v->Release(); };
    // left blue, right red, a white bar 40 px further right for the left eye; upper left corner green. Alpha 0, as apps deliver it
    for (int s = 0; s < 2; s++) for (int i = 0; i < 3; i++) fill(eye[s].rSharedTextureHandles[i], w, h, [&](uint32_t x, uint32_t y) -> uint32_t { if (x < 200 && y < 200) return 0x0000ff00; uint32_t c = 900 + (s ? 0 : 60); if (x >= c && x < c + 60) return 0x00ffffff; if (x >= 300 && x < 700 && y >= 300 && y < 500) return x < 500 ? 0x00606060 : 0x00909090; if (x >= 300 && x < 700 && y >= 600 && y < 800) return x & 1 ? 0x00ffffff : 0; return s ? 0x001f1f7a : 0x00783a0b; });
    for (int i = 0; i < 3; i++) fill(over.rSharedTextureHandles[i], 512, 512, [](uint32_t x, uint32_t y) -> uint32_t { return x > 384 && y > 384 ? 0x80ffffff : 0; });   // half white, lower right
    bool empty = getenv("EMPTY") != nullptr;
    LARGE_INTEGER f, a, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a); int n = 0, ps = 0; double next = 1, worst = 0, prev = 0;
    for (;;) {
        uint32_t ix[2]; SharedTextureHandle_t hs[2] = {eye[0].rSharedTextureHandles[0], eye[1].rSharedTextureHandles[0]}; dm->GetNextSwapTextureSetIndex(hs, &ix);
        IVRDriverDirectModeComponent::SubmitLayerPerEye_t le[2]{}; for (int s = 0; s < 2; s++) { le[s].hTexture = eye[s].rSharedTextureHandles[ix[s]]; le[s].bounds = {0, 0, 1, 1}; }
        bool quiet = prev >= quietFrom && prev < quietTo;
        if (!quiet) dm->SubmitLayer(le);
        for (int s = 0; s < 2; s++) le[s].hTexture = over.rSharedTextureHandles[0];
        if (!quiet) dm->SubmitLayer(le);
        if (empty) dm->Present(0);                       // a present without layers before every real one
        dm->Present(0); IVRDriverDirectModeComponent::Throttling_t th{}; dm->PostPresent(&th); p->RunFrame(); n++;
        QueryPerformanceCounter(&c); double now = double(c.QuadPart - a.QuadPart) / f.QuadPart; if (now - prev > worst) worst = now - prev; prev = now;
        if (now > next) { const auto &q = last.qRotation; double yaw = std::atan2(2 * (q.w * q.y + q.x * q.z), 1 - 2 * (q.x * q.x + q.y * q.y)) * 57.2958; printf("t=%.0f presents/s %d poses/s %d longest %.1f ms  yaw(left+) %.1f  pos %.3f %.3f %.3f valid %d\n", now, n, poses - ps, worst * 1000, yaw, last.vecPosition[0], last.vecPosition[1], last.vecPosition[2], last.poseIsValid); n = 0; ps = poses; worst = 0; next += 1; }
        if (now > secs) break;
    }
    DriverPose_t g; memset(&g, 0, sizeof g); d->GetPose(&g); printf("GetPose w=%.3f connected %d\n", g.qRotation.w, g.deviceIsConnected);
    dm->DestroyAllSwapTextureSets(77); dm->DestroySwapTextureSet(over.rSharedTextureHandles[1]); d->Deactivate(); p->Cleanup(); printf("clean exit\n"); return 0;
}
