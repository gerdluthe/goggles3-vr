// SteamVR driver: the DJI Goggles 3 as a headset. SteamVR hands over the picture of each eye
// (driver direct mode), a page in the browser sends them to tinkerglass's PC Display on the goggles
// and returns the head attitude. The handling of driver direct mode follows ALVR (MIT License,
// Copyright (c) 2018-2019 polygraphene, 2020-2024 alvr-org).
//
// Built with mingw: the two methods of the SteamVR interface that return a structure are declared in
// openvr_driver.h with the hidden pointer spelled out, which is what MSVC does on x64.
//
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "server.h"
#include "video.h"
#include "head.h"
#include <shellapi.h>
#include <timeapi.h>
#include <cstdarg>

using namespace vr;
static const char *const SECTION = "driver_goggles3";
static const int PORT = 47830;
enum Mode { THREE_D, SHARP, SHARP_100 };     // side by side 1280x720 per eye; both eyes see one picture of 1920x1080, at 60 or 100 Hz

static void logf(const char *f, ...) {
    char b[600]; va_list a; va_start(a, f); int n = snprintf(b, sizeof b, "goggles3: "); vsnprintf(b + n, sizeof b - (size_t)n - 1, f, a); va_end(a);
    strcat(b, "\n"); if (VRDriverLog()) VRDriverLog()->Log(b);
}
static double seconds() { static LARGE_INTEGER f; LARGE_INTEGER t; if (!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return (double)t.QuadPart / (double)f.QuadPart; }

class Headset : public ITrackedDeviceServerDriver, public IVRDisplayComponent, public IVRDriverDirectModeComponent {
public:
    bool prepare(const std::string &dir) {
        auto *s = VRSettings(); EVRSettingsError e = VRSettingsError_None;
        fov_ = s->GetFloat(SECTION, "fovDiagonal", &e); if (e || fov_ < 20 || fov_ > 100) fov_ = 44;
        ipd_ = s->GetFloat(SECTION, "ipdMeters", &e); if (e || ipd_ < .04f || ipd_ > .09f) ipd_ = .063f;
        eye_ = s->GetFloat(SECTION, "eyeHeight", &e); if (e || eye_ < .5f || eye_ > 2.5f) eye_ = 1.7f;
        float p = s->GetFloat(SECTION, "predictionMs", &e); prediction_ = e || p < 0 || p > 100 ? 40 : p;
        float z = s->GetFloat(SECTION, "zoom", &e); zoom_ = e || !(z >= 1 && z <= 3) ? 1 : z;
        z = s->GetFloat(SECTION, "sharpness", &e); sharp_ = e || !(z >= 0 && z <= 1) ? .4f : z;
        bool f = s->GetBool(SECTION, "fineRender", &e); fine_ = started_ = e || f;
        int m = s->GetInt32(SECTION, "displayMode", &e); mode_ = e || m < 0 || m > 2 ? THREE_D : m;
        rate_ = mode_ == SHARP_100 ? 100 : 60;             // SteamVR learns the rate once, when the headset appears
        video_.setFlat(mode_ != THREE_D); video_.setZoom(zoom_); video_.setSharpness(sharp_);
        bool o = s->GetBool(SECTION, "openWindow", &e); open_ = e ? true : o;
        dir_ = dir;
        video_.log = [](const std::string &t) { logf("%s", t.c_str()); };
        video_.onPicture = [this](const uint8_t *p, size_t n, int w, int h) { picture(p, n, w, h); };
        server_.onMessage = [this](const uint8_t *d, size_t n) { message(d, n); };
        server_.onClient = [this](bool on) {
            { std::lock_guard<std::mutex> l(cm_); credits_ = 2; }
            logf(on ? "window connected" : "window disconnected");
            if (on) { char b[400]; snprintf(b, sizeof b, "{\"prediction\":%.0f,\"mode\":%d,\"zoom\":%d,\"rate\":%.0f,\"sharp\":%d,\"fine\":%d,\"fineNow\":%d,\"adapter\":\"%s\"}", prediction_.load(), mode_.load(), (int)(zoom_ * 100 + .5f), rate_, (int)(sharp_ * 100 + .5f), (int)fine_, (int)started_, clean(video_.adapter).c_str()); server_.text(b); }
        };
        if (!video_.start()) return false;
        if (!server_.start(PORT, dir + "\\resources\\index.html")) { logf("ERROR port %d is in use", PORT); video_.stop(); return false; }
        return true;
    }
    void close() {
        run_ = false;
        if (ticker_.joinable()) ticker_.join();
        server_.stop(); video_.stop();
    }

    // ---- device
    EVRInitError Activate(uint32_t id) override {
        auto *p = VRProperties(); auto c = p->TrackedDeviceToPropertyContainer(id);
        p->SetStringProperty(c, Prop_TrackingSystemName_String, "goggles3");
        p->SetStringProperty(c, Prop_ModelNumber_String, "DJI Goggles 3 (tinkerglass)");
        p->SetStringProperty(c, Prop_ManufacturerName_String, "goggles3-vr");
        p->SetStringProperty(c, Prop_RenderModelName_String, "generic_hmd");
        p->SetStringProperty(c, Prop_TrackingFirmwareVersion_String, VERSION);
        p->SetFloatProperty(c, Prop_UserIpdMeters_Float, ipd_);
        p->SetFloatProperty(c, Prop_UserHeadToEyeDepthMeters_Float, 0);
        p->SetFloatProperty(c, Prop_DisplayFrequency_Float, (float)rate_);
        p->SetFloatProperty(c, Prop_SecondsFromVsyncToPhotons_Float, 0);   // head.h predicts instead
        p->SetUint64Property(c, Prop_CurrentUniverseId_Uint64, 47830);
        p->SetUint64Property(c, Prop_GraphicsAdapterLuid_Uint64, video_.luid);
        p->SetBoolProperty(c, Prop_IsOnDesktop_Bool, false);
        p->SetBoolProperty(c, Prop_DriverDirectModeSendsVsyncEvents_Bool, false);   // PostPresent keeps the pace
        p->SetBoolProperty(c, Prop_DisplayDebugMode_Bool, false);
        p->SetBoolProperty(c, Prop_ContainsProximitySensor_Bool, true);
        p->SetBoolProperty(c, Prop_DriverProvidedChaperoneVisibility_Bool, false);
        char room[700];         // a floor, so that SteamVR asks for no room setup; seated zero is at the eyes
        snprintf(room, sizeof room, "{\"jsonid\":\"chaperone_info\",\"universes\":[{\"collision_bounds\":[[[-2,0,-2],[-2,2.5,-2],[-2,2.5,2],[-2,0,2]],[[-2,0,2],[-2,2.5,2],[2,2.5,2],[2,0,2]],"
            "[[2,0,2],[2,2.5,2],[2,2.5,-2],[2,0,-2]],[[2,0,-2],[2,2.5,-2],[-2,2.5,-2],[-2,0,-2]]],\"play_area\":[4,4],\"seated\":{\"translation\":[0,%d.%03d,0],\"yaw\":0},"
            "\"standing\":{\"translation\":[0,0,0],\"yaw\":0},\"time\":\"Sat Dec 26 12:00:00 2026\",\"universeID\":\"47830\"}],\"version\":5}", (int)eye_, (int)(eye_ * 1000) % 1000);
        p->SetStringProperty(c, Prop_DriverProvidedChaperoneJson_String, room);
        VRInputComponentHandle_t worn = 0;
        if (VRDriverInput()->CreateBooleanComponent(c, "/proximity", &worn) == VRInputError_None) VRDriverInput()->UpdateBooleanComponent(worn, true, 0);
        // SteamVR's own menu without a controller: point with the head, press a key or a button in the window.
        // SteamVR's bindings for a headset it does not know listen to neither input, so the profile brings its own.
        p->SetStringProperty(c, Prop_ControllerType_String, "goggles3_hmd");
        p->SetStringProperty(c, Prop_InputProfilePath_String, "{goggles3}/input/goggles3_profile.json");
        for (auto *k : {&menu_, &select_}) if (EVRInputError e = VRDriverInput()->CreateBooleanComponent(c, k->path, &k->handle)) logf("ERROR %s: %d", k->path, (int)e);
        index_ = id; eyes(); run_ = true; pace_ = seconds();
        ticker_ = std::thread([this] { tick(); });
        logf("headset active: mode %d, %.0f Hz, zoom %.2f, %.0f degrees, http://127.0.0.1:%d/", mode_.load(), rate_, zoom_.load(), fov_, PORT);
        return VRInitError_None;
    }
    void Deactivate() override { run_ = false; if (ticker_.joinable()) ticker_.join(); index_ = k_unTrackedDeviceIndexInvalid; }
    void EnterStandby() override {}
    void *GetComponent(const char *n) override {
        if (!strcmp(n, IVRDisplayComponent_Version)) return static_cast<IVRDisplayComponent *>(this);
        if (!strcmp(n, IVRDriverDirectModeComponent_Version)) return static_cast<IVRDriverDirectModeComponent *>(this);
        return nullptr;
    }
    void DebugRequest(const char *, char *out, uint32_t n) override { if (n) out[0] = 0; }
    DriverPose_t *GetPose(DriverPose_t *out) override { *out = pose(false); return out; }

    // ---- display
    void GetWindowBounds(int32_t *x, int32_t *y, uint32_t *w, uint32_t *h) override { *x = *y = 0; *w = 2560; *h = 720; }
    bool IsDisplayOnDesktop() override { return false; }
    bool IsDisplayRealDisplay() override { return false; }
    void GetRecommendedRenderTargetSize(uint32_t *w, uint32_t *h) override {        // more than the screen shows, for smooth edges and for the zoom. Asked once, when SteamVR starts
        float k = std::min((started_ ? 160 : 120) * zoom_, 200.f); *w = (uint32_t)k * 16; *h = (uint32_t)k * 9;
    }
    void GetEyeOutputViewport(EVREye e, uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h) override { *x = e == Eye_Left ? 0 : 1280; *y = 0; *w = 1280; *h = 720; }
    void GetProjectionRaw(EVREye, float *l, float *r, float *t, float *b) override {
        float d = tanf(fov_ / 2 * 3.14159265f / 180) / sqrtf(16 * 16 + 9 * 9); *r = 16 * d; *l = -*r; *b = 9 * d; *t = -*b;
    }
    DistortionCoordinates_t *ComputeDistortion(DistortionCoordinates_t *o, EVREye, float u, float v) override {
        o->rfRed[0] = o->rfGreen[0] = o->rfBlue[0] = u; o->rfRed[1] = o->rfGreen[1] = o->rfBlue[1] = v; return o;      // the goggles' optics need none
    }
    bool ComputeInverseDistortion(HmdVector2_t *o, EVREye, uint32_t, float u, float v) override { o->v[0] = u; o->v[1] = v; return true; }

    // ---- direct mode
    void CreateSwapTextureSet(uint32_t pid, const SwapTextureSetDesc_t *d, SwapTextureSet_t *o) override { video_.createSet(pid, d, o); }
    void DestroySwapTextureSet(SharedTextureHandle_t h) override { video_.destroySet(h); }
    void DestroyAllSwapTextureSets(uint32_t pid) override { video_.destroyAll(pid); }
    void GetNextSwapTextureSetIndex(SharedTextureHandle_t h[2], uint32_t (*i)[2]) override { video_.nextIndex(h, i); }
    void SubmitLayer(const SubmitLayerPerEye_t (&e)[2]) override { video_.submit(e); }
    void Present(SharedTextureHandle_t sync) override {
        bool take; { std::lock_guard<std::mutex> l(cm_); take = credits_ > 0 && server_.connected(); if (take) credits_--; }
        bool done = video_.present(sync, take); presents_++; if (done) pictures_++;
        if (!done && take) { std::lock_guard<std::mutex> l(cm_); credits_++; }
        if (!presented_.exchange(true)) logf("first picture from SteamVR");
    }
    void PostPresent(const Throttling_t *) override {
        double now = seconds(), step = 1 / (mode_ == SHARP_100 ? rate_ : 60);      // the 3D mode of the goggles ends at 60 Hz, even if SteamVR was started for 100
        pace_ += step; if (pace_ < now) pace_ = now; if (pace_ > now + step) pace_ = now + step;
        while ((now = seconds()) < pace_) { double left = pace_ - now; if (left > .002) Sleep((DWORD)((left - .001) * 1000)); else Sleep(0); }
    }

private:
    struct Key { const char *path; VRInputComponentHandle_t handle = 0; std::atomic<double> until{0}; bool down = false; };
    Key menu_{"/input/system/click"}, select_{"/input/select/click"};
    Video video_; Server server_; Head head_; std::string dir_;
    std::atomic<bool> run_{false}, presented_{false}; std::atomic<uint32_t> index_{k_unTrackedDeviceIndexInvalid}; std::atomic<double> prediction_{40};
    std::thread ticker_; std::mutex hm_, cm_; int credits_ = 2; double lastPose_ = 0, pace_ = 0; uint32_t seq_ = 0; bool open_ = true, live_ = false;
    std::atomic<int> mode_{THREE_D}; std::atomic<float> zoom_{1}, sharp_{.4f}; std::atomic<bool> fine_{true}; bool started_ = true; double rate_ = 60; std::atomic<int> presents_{0}, pictures_{0}; std::atomic<double> report_{0};
    float fov_ = 44, ipd_ = .063f, eye_ = 1.7f;

    static std::string clean(const std::string &s) { std::string r; for (char c : s) if ((unsigned char)c >= 32 && c != '"' && c != '\\') r += c; return r; }

    void eyes() {               // no distance between the eyes when both get the same picture
        uint32_t i = index_; if (i == k_unTrackedDeviceIndexInvalid) return;
        HmdMatrix34_t l{}, r{}; for (int k = 0; k < 3; k++) l.m[k][k] = r.m[k][k] = 1;
        if (mode_ == THREE_D) { l.m[0][3] = -ipd_ / 2; r.m[0][3] = ipd_ / 2; }
        VRServerDriverHost()->SetDisplayEyeToHead(i, l, r);
    }
    DriverPose_t pose(bool predict) {
        std::lock_guard<std::mutex> l(hm_);
        DriverPose_t p{}; p.qWorldFromDriverRotation.w = p.qDriverFromHeadRotation.w = 1;
        Quat q = head_.predict(predict ? prediction_ / 1000 : 0);
        p.qRotation = {q.w, q.x, q.y, q.z};
        const double neck[3] = {0, .075, -.08}; double at[3]; rotate(q, neck, at);     // the eyes swing around the neck
        for (int i = 0; i < 3; i++) p.vecPosition[i] = at[i] - neck[i];
        p.vecPosition[1] += eye_;
        p.result = TrackingResult_Running_OK; p.poseIsValid = p.deviceIsConnected = true;
        return p;
    }
    void push(bool predict) { uint32_t i = index_; if (i == k_unTrackedDeviceIndexInvalid) return; auto p = pose(predict); VRServerDriverHost()->TrackedDevicePoseUpdated(i, p, sizeof p); }

    // from the page: 1 pose (yaw, pitch, roll in degrees, goggles' clock in us), 2 a picture was taken, 3 prediction in ms, 4 click in SteamVR's menu, 5 open or close it, 6 mode, 7 zoom in percent, 8 sharpness in percent, 9 fine rendering
    void message(const uint8_t *d, size_t n) {
        double v[4];
        if (n == 33 && d[0] == 1) {
            memcpy(v, d + 1, 32); for (double x : v) if (!std::isfinite(x)) return;
            { std::lock_guard<std::mutex> l(hm_); head_.feed(v[0], v[1], v[2], v[3] * 1e-6); lastPose_ = seconds(); }
            push(true);
        } else if (n == 1 && d[0] == 2) { std::lock_guard<std::mutex> l(cm_); if (credits_ < 2) credits_++; }
        else if (n == 1 && d[0] == 4) select_.until = seconds() + .15;
        else if (n == 1 && d[0] == 5) menu_.until = seconds() + .15;
        else if (n == 9 && d[0] == 3) {
            memcpy(v, d + 1, 8); if (!(v[0] >= 0 && v[0] <= 100)) return;
            prediction_ = v[0]; VRSettings()->SetFloat(SECTION, "predictionMs", (float)v[0]);
        } else if (n == 9 && d[0] == 6) {
            memcpy(v, d + 1, 8); if (!(v[0] == THREE_D || v[0] == SHARP || v[0] == SHARP_100)) return;
            mode_ = (int)v[0]; video_.setFlat(mode_ != THREE_D); eyes(); VRSettings()->SetInt32(SECTION, "displayMode", mode_);
            logf("mode %d", mode_.load()); presents_ = pictures_ = 0; report_ = seconds() + 20;
        } else if (n == 9 && d[0] == 7) {
            memcpy(v, d + 1, 8); if (!(v[0] >= 100 && v[0] <= 300)) return;
            zoom_ = (float)v[0] / 100; video_.setZoom(zoom_); VRSettings()->SetFloat(SECTION, "zoom", zoom_);
        } else if (n == 9 && d[0] == 8) {
            memcpy(v, d + 1, 8); if (!(v[0] >= 0 && v[0] <= 100)) return;
            sharp_ = (float)v[0] / 100; video_.setSharpness(sharp_); VRSettings()->SetFloat(SECTION, "sharpness", sharp_);
        } else if (n == 9 && d[0] == 9) {
            memcpy(v, d + 1, 8); fine_ = v[0] == 1; VRSettings()->SetBool(SECTION, "fineRender", fine_);
        }
    }
    void picture(const uint8_t *p, size_t n, int w, int h16) {
        uint8_t h[16] = {'G', '3', 'V', 'F'}; uint32_t s = ++seq_, wh = (uint32_t)w | (uint32_t)h16 << 16; memcpy(h + 4, &s, 4); memcpy(h + 8, &wh, 4);
        server_.send(h, 16, p, n);
    }
    void tick() {
        GetAsyncKeyState(VK_SCROLL); GetAsyncKeyState(VK_PAUSE);      // forget what was pressed before
        double begin = seconds(); bool asked = false;
        while (run_) {
            Sleep(10);
            // whichever window has the focus. Pause goes up the moment it goes down, only the "was pressed" bit shows it
            if (GetAsyncKeyState(VK_SCROLL) & 0x8001) select_.until = std::max(select_.until.load(), seconds() + .1);
            if (GetAsyncKeyState(VK_PAUSE) & 0x8001) menu_.until = seconds() + .15;
            for (auto *k : {&menu_, &select_}) if (bool down = seconds() < k->until; down != k->down && k->handle) {
                k->down = down; EVRInputError e = VRDriverInput()->UpdateBooleanComponent(k->handle, down, 0);
                if (down || e) logf("%s pressed (%d)", k->path, (int)e);
            }
            if (double at = report_; at > 0 && seconds() > at) {       // for the window's log: does SteamVR still deliver after a change?
                report_ = 0; char b[160]; snprintf(b, sizeof b, "{\"note\":\"mode %d: SteamVR %.0f Hz, %d presents, %d pictures in 20 s\"}", mode_.load(), rate_, presents_.load(), pictures_.load());
                server_.text(b); logf("%s", b);
            }
            bool quiet; { std::lock_guard<std::mutex> l(hm_); quiet = seconds() - lastPose_ > .05; }
            if (quiet) push(false);
            // a window left open from last time connects by itself; otherwise open one
            if (open_ && !asked && seconds() - begin > 3) { asked = true; if (!server_.connected()) window(); }
        }
    }
    // A Chrome (or Edge) of its own: Windows would slow a browser window behind the simulator down,
    // and the switches against that only work for a freshly started browser.
    void window() {
        char local[MAX_PATH]; if (!GetEnvironmentVariableA("LOCALAPPDATA", local, sizeof local)) return;
        char args[1200]; snprintf(args, sizeof args, "--app=http://127.0.0.1:%d/ --user-data-dir=\"%s\\Goggles3VR\\browser\" --window-size=760,900 --no-first-run --no-default-browser-check "
            "--disable-backgrounding-occluded-windows --disable-renderer-backgrounding --disable-background-timer-throttling", PORT, local);
        for (const char *b : {"chrome.exe", "msedge.exe"})
            if ((INT_PTR)ShellExecuteA(nullptr, "open", b, args, nullptr, SW_SHOWNORMAL) > 32) { logf("opened %s", b); return; }
        logf("ERROR neither Chrome nor Edge found");
    }
};

class Provider : public IServerTrackedDeviceProvider {
public:
    EVRInitError Init(IVRDriverContext *c) override {
        VR_INIT_SERVER_DRIVER_CONTEXT(c);
        timeBeginPeriod(1);
        ETrackedPropertyError e; std::string dir = VRProperties()->GetStringProperty(c->GetDriverHandle(), Prop_InstallPath_String, &e);
        logf("version %s in %s", VERSION, dir.c_str());
        head_ = std::make_unique<Headset>();
        if (!head_->prepare(dir) || !VRServerDriverHost()->TrackedDeviceAdded("GOGGLES3-0001", TrackedDeviceClass_HMD, head_.get())) { head_->close(); head_.reset(); return VRInitError_Driver_Failed; }
        return VRInitError_None;
    }
    void Cleanup() override { if (head_) { head_->close(); head_.reset(); } timeEndPeriod(1); VR_CLEANUP_SERVER_DRIVER_CONTEXT(); }
    const char *const *GetInterfaceVersions() override { return k_InterfaceVersions; }
    void RunFrame() override { VREvent_t e; while (VRServerDriverHost()->PollNextEvent(&e, sizeof e)) {} }
    bool ShouldBlockStandbyMode() override { return true; }
    void EnterStandby() override {}
    void LeaveStandby() override {}
private:
    std::unique_ptr<Headset> head_;
};

extern "C" __declspec(dllexport) void *HmdDriverFactory(const char *name, int *rc) {
    static Provider p;
    if (!strcmp(name, IServerTrackedDeviceProvider_Version)) return static_cast<IServerTrackedDeviceProvider *>(&p);
    if (rc) *rc = VRInitError_Init_InterfaceNotFound;
    return nullptr;
}
