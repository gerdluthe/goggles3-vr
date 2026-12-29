// The compositor's layers for both eyes -> one NV12 picture in main memory: side by side (3D), or the
// left eye alone at the full size of the goggles' screens (flat).
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <wrl/client.h>
#include <openvr_driver.h>

template <class T> using Com = Microsoft::WRL::ComPtr<T>;

static const char SHADERS[] = R"(
cbuffer C : register(b0) { float4 uv; float4 k; };        // k: sharpness, one pixel in x and y, 1 = two eyes side by side
Texture2D t : register(t0); SamplerState s : register(s0);
struct V { float4 p : SV_Position; float2 u : TEXCOORD0; };
V vs(uint i : SV_VertexID) { float2 c = float2(i & 1, i >> 1); V o; o.p = float4(c.x * 2 - 1, 1 - c.y * 2, 0, 1); o.u = lerp(uv.xy, uv.zw, c); return o; }
// Four taps cover up to 4x4 texels for each pixel, so that a finely rendered picture shrinks without flicker; at 1:1 they fall together.
float4 layer(V i) : SV_Target {
  float2 size; t.GetDimensions(size.x, size.y); float2 dx = ddx(i.u), dy = ddy(i.u);
  float a = .25 * saturate(length(dx * size) - 1), b = .25 * saturate(length(dy * size) - 1); dx *= a; dy *= b;
  return (t.Sample(s, i.u + dx + dy) + t.Sample(s, i.u + dx - dy) + t.Sample(s, i.u - dx + dy) + t.Sample(s, i.u - dx - dy)) / 4; }
float Y(float2 u) { return dot(t.Sample(s, u).rgb, float3(.2126, .7152, .0722)); }
// Contrast-adaptive sharpening (after AMD's FidelityFX CAS) of the brightness: strong on soft edges, little where it would clip.
float4 luma(V i) : SV_Target {
  float c = Y(i.u);
  if (k.x > 0) {
    float lo = k.w * step(.5, i.u.x) * .5, hi = 1 - k.w * step(i.u.x, .5) * .5;      // never across the line between the eyes
    float l = Y(float2(max(i.u.x - k.y, lo + k.y / 2), i.u.y)), r = Y(float2(min(i.u.x + k.y, hi - k.y / 2), i.u.y));
    float u = Y(i.u - float2(0, k.z)), d = Y(i.u + float2(0, k.z));
    float mn = min(c, min(min(l, r), min(u, d))), mx = max(c, max(max(l, r), max(u, d)));
    float w = -.2 * k.x * sqrt(saturate(min(mn, 1 - mx) / max(mx, .001)));
    c = saturate((c + w * (l + r + u + d)) / (1 + 4 * w));
  }
  return (16 + 219 * c) / 255; }
float4 chroma(V i) : SV_Target { float3 c = t.Sample(s, i.u).rgb; float y = dot(c, float3(.2126, .7152, .0722));
  return float4((128 + 224 * (c.b - y) / 1.8556) / 255, (128 + 224 * (c.r - y) / 1.5748) / 255, 0, 1); }
)";

class Video {
public:
    static constexpr int SLOTS = 3, LAYERS = 16;
    static int width(bool flat) { return flat ? 1920 : 2560; }
    static int height(bool flat) { return flat ? 1080 : 720; }
    using Set = vr::IVRDriverDirectModeComponent::SwapTextureSet_t;
    using Desc = vr::IVRDriverDirectModeComponent::SwapTextureSetDesc_t;
    using Eye = vr::IVRDriverDirectModeComponent::SubmitLayerPerEye_t;
    std::function<void(const std::string &)> log;
    std::function<void(const uint8_t *, size_t, int, int)> onPicture;   // on the reader thread
    uint64_t luid = 0; std::string adapter;

    bool start() {
        // vrcompositor uses the first adapter and cannot open textures of another one
        Com<IDXGIFactory1> f; Com<IDXGIAdapter1> a;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&f))) || FAILED(f->EnumAdapters1(0, &a))) return fail("no graphics adapter");
        DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d); memcpy(&luid, &d.AdapterLuid, 8);
        char name[256]; WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof name, nullptr, nullptr); adapter = name;
        D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0}, got;
        HRESULT hr = D3D11CreateDevice(a.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, want, 2, D3D11_SDK_VERSION, &dev_, &got, &ctx_);
        if (FAILED(hr)) hr = D3D11CreateDevice(a.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, want + 1, 1, D3D11_SDK_VERSION, &dev_, &got, &ctx_);
        if (FAILED(hr)) return fail("D3D11CreateDevice", hr);
        Com<ID3D10Multithread> mt; if (SUCCEEDED(ctx_.As(&mt))) mt->SetMultithreadProtected(TRUE);
        if (!shaders() || !targets(out_[0], width(false), height(false)) || !targets(out_[1], width(true), height(true)) || !states()) return false;
        run_ = true; reader_ = std::thread([this] { read(); });
        log("graphics adapter: " + adapter);
        return true;
    }
    void stop() {
        { std::lock_guard<std::mutex> l(qm_); if (!run_) return; run_ = false; }
        qcv_.notify_all(); if (reader_.joinable()) reader_.join();
        std::lock_guard<std::mutex> l(m_); sets_.clear(); sync_.Reset(); views_.clear();
    }

    void createSet(uint32_t pid, const Desc *d, Set *out) {
        std::lock_guard<std::mutex> l(m_);
        memset(out, 0, sizeof *out);
        auto s = std::make_shared<Textures>(); s->pid = pid;
        D3D11_TEXTURE2D_DESC t{};
        t.Width = d->nWidth; t.Height = d->nHeight; t.MipLevels = t.ArraySize = 1; t.Format = (DXGI_FORMAT)d->nFormat;
        t.SampleDesc.Count = d->nSampleCount ? d->nSampleCount : 1; t.Usage = D3D11_USAGE_DEFAULT; t.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        bool depth = t.Format == DXGI_FORMAT_R32G8X24_TYPELESS || t.Format == DXGI_FORMAT_R32_TYPELESS || t.Format == DXGI_FORMAT_R24G8_TYPELESS || t.Format == DXGI_FORMAT_R16_TYPELESS;
        t.BindFlags = depth ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        for (int i = 0; i < 3; i++) {
            Com<IDXGIResource> r;
            HRESULT hr = dev_->CreateTexture2D(&t, nullptr, &s->tex[i]);
            if (SUCCEEDED(hr)) hr = s->tex[i].As(&r);
#ifdef TEST_IN_PROCESS                                     // Wine shares no textures: the test takes the pointer
            if (SUCCEEDED(hr)) s->handle[i] = (HANDLE)s->tex[i].Get();
#else
            if (SUCCEEDED(hr)) hr = r->GetSharedHandle(&s->handle[i]);
#endif
            if (FAILED(hr)) { memset(out, 0, sizeof *out); fail("swap textures", hr); return; }
            out->rSharedTextureHandles[i] = (vr::SharedTextureHandle_t)(uintptr_t)s->handle[i];
        }
        for (auto h : s->handle) sets_[h] = s;
        char b[160]; snprintf(b, sizeof b, "textures for process %u: %ux%u, format %u, %u sample(s)", pid, d->nWidth, d->nHeight, d->nFormat, t.SampleDesc.Count); log(b);
    }
    void destroySet(vr::SharedTextureHandle_t h) {
        std::lock_guard<std::mutex> l(m_);
        auto it = sets_.find((HANDLE)(uintptr_t)h); if (it == sets_.end()) return;
        auto s = it->second; forget(*s);
    }
    void destroyAll(uint32_t pid) {
        std::lock_guard<std::mutex> l(m_);
        std::vector<std::shared_ptr<Textures>> gone;
        for (auto &e : sets_) if (e.second->pid == pid && e.first == e.second->handle[0]) gone.push_back(e.second);
        for (auto &s : gone) forget(*s);
        sync_.Reset(); syncHandle_ = nullptr;
    }
    void nextIndex(vr::SharedTextureHandle_t h[2], uint32_t (*out)[2]) {
        std::lock_guard<std::mutex> l(m_);
        Textures *prev = nullptr;
        for (int e = 0; e < 2; e++) {
            auto it = sets_.find((HANDLE)(uintptr_t)h[e]); if (it == sets_.end()) { (*out)[e] = 0; continue; }
            if (it->second.get() != prev) it->second->index = (it->second->index + 1) % 3;   // one set for both eyes advances once
            (*out)[e] = (uint32_t)it->second->index; prev = it->second.get();
        }
    }
    void submit(const Eye (&e)[2]) { std::lock_guard<std::mutex> l(m_); if (n_ < LAYERS) { layers_[n_][0] = e[0]; layers_[n_][1] = e[1]; n_++; } }

    void setFlat(bool on) { std::lock_guard<std::mutex> l(m_); flat_ = on; }
    void setZoom(float z) { std::lock_guard<std::mutex> l(m_); zoom_ = z; }

    void setSharpness(float x) { std::lock_guard<std::mutex> l(m_); sharp_ = x; }

    // wanted: somebody can take a picture now
    bool present(vr::SharedTextureHandle_t sync, bool wanted) {
        std::lock_guard<std::mutex> l(m_);
        int n = n_; n_ = 0;
        HANDLE h = (HANDLE)(uintptr_t)sync;
        if (h && h != syncHandle_) { sync_.Reset(); syncHandle_ = h; if (FAILED(dev_->OpenSharedResource(h, IID_PPV_ARGS(&sync_)))) { sync_.Reset(); syncHandle_ = nullptr; } }
        // the compositor has finished the layers once this is ours; it must be taken even for a skipped picture
        Com<IDXGIKeyedMutex> km; if (sync_) sync_.As(&km);
        if (km && km->AcquireSync(0, 10) != S_OK) return false;
        bool ok = false;
        if (wanted && n) {
            int slot = -1;
            { std::lock_guard<std::mutex> q(qm_); for (int i = 0; i < SLOTS; i++) if (!busy_[i]) { slot = i; busy_[i] = true; break; } }
            if (slot >= 0) {
                Target &t = out_[flat_]; compose(t, n); convert(t, slot); of_[slot] = &t; ctx_->Flush(); ok = true;
                { std::lock_guard<std::mutex> q(qm_); queue_.push_back(slot); } qcv_.notify_one();
            }
        }
        if (km) km->ReleaseSync(0);
        return ok;
    }

private:
    struct Textures { uint32_t pid; Com<ID3D11Texture2D> tex[3]; HANDLE handle[3]{}; int index = 0; };
    struct Target {
        int w = 0, h = 0; Com<ID3D11Texture2D> pic, y, uv, sy[SLOTS], suv[SLOTS];
        Com<ID3D11RenderTargetView> picSrgb, picRaw, yv, uvv; Com<ID3D11ShaderResourceView> picSrv;
    };
    struct View { Com<ID3D11ShaderResourceView> v; bool srgb; };
    Com<ID3D11Device> dev_; Com<ID3D11DeviceContext> ctx_;
    Com<ID3D11VertexShader> vs_; Com<ID3D11PixelShader> layer_, luma_, chroma_; Com<ID3D11SamplerState> samp_; Com<ID3D11BlendState> blend_; Com<ID3D11RasterizerState> raster_; Com<ID3D11Buffer> cb_;
    Target out_[2], *of_[SLOTS]{}; bool flat_ = false; float zoom_ = 1, sharp_ = 0; Com<ID3D11Texture2D> resolve_;
    std::mutex m_, qm_; std::condition_variable qcv_; std::vector<int> queue_; bool busy_[SLOTS]{}; bool run_ = false; std::thread reader_;
    std::map<HANDLE, std::shared_ptr<Textures>> sets_; std::map<HANDLE, View> views_; Com<ID3D11Texture2D> sync_; HANDLE syncHandle_ = nullptr;
    Eye layers_[LAYERS][2]; int n_ = 0;

    bool fail(const char *what, HRESULT hr = 0) { char b[200]; snprintf(b, sizeof b, "ERROR %s (0x%08lx)", what, (unsigned long)hr); log(b); return false; }
    void forget(Textures &s) { for (auto h : s.handle) { views_.erase(h); } for (auto h : s.handle) sets_.erase(h); }

    bool shaders() {
        HMODULE lib = LoadLibraryA("d3dcompiler_47.dll"); auto compile = lib ? (pD3DCompile)(void *)GetProcAddress(lib, "D3DCompile") : nullptr;
        if (!compile) return fail("d3dcompiler_47.dll");
        auto build = [&](const char *fn, const char *target, Com<ID3DBlob> &out) {
            Com<ID3DBlob> err; HRESULT hr = compile(SHADERS, sizeof SHADERS - 1, nullptr, nullptr, nullptr, fn, target, 0, 0, &out, &err);
            if (FAILED(hr)) { if (err) log(std::string((char *)err->GetBufferPointer(), err->GetBufferSize())); fail(fn, hr); }
            return SUCCEEDED(hr);
        };
        Com<ID3DBlob> b;
        if (!build("vs", "vs_4_0", b) || FAILED(dev_->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vs_))) return fail("vertex shader");
        struct { const char *n; Com<ID3D11PixelShader> *p; } ps[] = {{"layer", &layer_}, {"luma", &luma_}, {"chroma", &chroma_}};
        for (auto &p : ps) { b.Reset(); if (!build(p.n, "ps_4_0", b) || FAILED(dev_->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, p.p->ReleaseAndGetAddressOf()))) return fail("pixel shader"); }
        return true;
    }
    Com<ID3D11Texture2D> tex(int w, int h, DXGI_FORMAT f, bool staging) {
        D3D11_TEXTURE2D_DESC t{}; t.Width = w; t.Height = h; t.MipLevels = t.ArraySize = t.SampleDesc.Count = 1; t.Format = f;
        if (staging) { t.Usage = D3D11_USAGE_STAGING; t.CPUAccessFlags = D3D11_CPU_ACCESS_READ; } else t.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        Com<ID3D11Texture2D> r; HRESULT hr = dev_->CreateTexture2D(&t, nullptr, &r); if (FAILED(hr)) fail("texture", hr); return r;
    }
    bool targets(Target &o, int W, int H) {
        o.w = W; o.h = H;
        o.pic = tex(W, H, DXGI_FORMAT_R8G8B8A8_TYPELESS, false); o.y = tex(W, H, DXGI_FORMAT_R8_UNORM, false); o.uv = tex(W / 2, H / 2, DXGI_FORMAT_R8G8_UNORM, false);
        if (!o.pic || !o.y || !o.uv) return false;
        for (int i = 0; i < SLOTS; i++) { o.sy[i] = tex(W, H, DXGI_FORMAT_R8_UNORM, true); o.suv[i] = tex(W / 2, H / 2, DXGI_FORMAT_R8G8_UNORM, true); if (!o.sy[i] || !o.suv[i]) return false; }
        D3D11_RENDER_TARGET_VIEW_DESC r{}; r.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        r.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; HRESULT hr = dev_->CreateRenderTargetView(o.pic.Get(), &r, &o.picSrgb);
        r.Format = DXGI_FORMAT_R8G8B8A8_UNORM; if (SUCCEEDED(hr)) hr = dev_->CreateRenderTargetView(o.pic.Get(), &r, &o.picRaw);
        D3D11_SHADER_RESOURCE_VIEW_DESC s{}; s.Format = DXGI_FORMAT_R8G8B8A8_UNORM; s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; s.Texture2D.MipLevels = 1;
        if (SUCCEEDED(hr)) hr = dev_->CreateShaderResourceView(o.pic.Get(), &s, &o.picSrv);
        if (SUCCEEDED(hr)) hr = dev_->CreateRenderTargetView(o.y.Get(), nullptr, &o.yv);
        if (SUCCEEDED(hr)) hr = dev_->CreateRenderTargetView(o.uv.Get(), nullptr, &o.uvv);
        return SUCCEEDED(hr) || fail("render targets", hr);
    }
    bool states() {
        HRESULT hr = S_OK; D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX; sd.ComparisonFunc = D3D11_COMPARISON_NEVER; sd.MaxAnisotropy = 1;
        if (SUCCEEDED(hr)) hr = dev_->CreateSamplerState(&sd, &samp_);
        D3D11_BLEND_DESC bd{}; auto &t = bd.RenderTarget[0]; t.BlendEnable = TRUE; t.SrcBlend = D3D11_BLEND_SRC_ALPHA; t.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; t.BlendOp = t.BlendOpAlpha = D3D11_BLEND_OP_ADD; t.SrcBlendAlpha = D3D11_BLEND_ONE; t.DestBlendAlpha = D3D11_BLEND_ZERO; t.RenderTargetWriteMask = 15;
        if (SUCCEEDED(hr)) hr = dev_->CreateBlendState(&bd, &blend_);
        D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
        if (SUCCEEDED(hr)) hr = dev_->CreateRasterizerState(&rd, &raster_);
        D3D11_BUFFER_DESC cd{}; cd.ByteWidth = 32; cd.Usage = D3D11_USAGE_DEFAULT; cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        if (SUCCEEDED(hr)) hr = dev_->CreateBuffer(&cd, nullptr, &cb_);
        return SUCCEEDED(hr) || fail("render states", hr);
    }
    static DXGI_FORMAT typed(DXGI_FORMAT f) {
        switch (f) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM_SRGB; case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT; default: return f;
        }
    }
    static bool linear(DXGI_FORMAT f) {     // the shader reads linear light: write through the sRGB view
        return f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB || f == DXGI_FORMAT_R16G16B16A16_FLOAT || f == DXGI_FORMAT_R11G11B10_FLOAT;
    }
    ID3D11ShaderResourceView *view(HANDLE h, bool &srgb) {
        auto it = sets_.find(h); if (it == sets_.end()) return nullptr;
        int i = 0; while (i < 2 && it->second->handle[i] != h) i++;
        ID3D11Texture2D *t = it->second->tex[i].Get(); D3D11_TEXTURE2D_DESC d; t->GetDesc(&d);
        DXGI_FORMAT f = typed(d.Format); srgb = linear(f);
        if (d.SampleDesc.Count > 1) {         // resolved anew every picture
            D3D11_TEXTURE2D_DESC r{}; if (resolve_) resolve_->GetDesc(&r);
            if (r.Width != d.Width || r.Height != d.Height || r.Format != f) { resolve_ = tex((int)d.Width, (int)d.Height, f, false); resolveView_.Reset(); if (!resolve_ || FAILED(dev_->CreateShaderResourceView(resolve_.Get(), nullptr, &resolveView_))) return nullptr; }
            ctx_->ResolveSubresource(resolve_.Get(), 0, t, 0, f); return resolveView_.Get();
        }
        auto v = views_.find(h); if (v != views_.end()) return v->second.v.Get();
        D3D11_SHADER_RESOURCE_VIEW_DESC s{}; s.Format = f; s.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; s.Texture2D.MipLevels = 1;
        Com<ID3D11ShaderResourceView> n; HRESULT hr = dev_->CreateShaderResourceView(t, &s, &n); if (FAILED(hr)) { fail("layer view", hr); return nullptr; }
        views_[h] = {n, srgb}; return n.Get();
    }
    Com<ID3D11ShaderResourceView> resolveView_;
    void quad(ID3D11PixelShader *ps, ID3D11ShaderResourceView *src, ID3D11RenderTargetView *dst, float x, float y, float w, float h, const float uv[4], const float *k = nullptr) {
        ID3D11ShaderResourceView *none = nullptr; ctx_->PSSetShaderResources(0, 1, &none);
        ctx_->OMSetRenderTargets(1, &dst, nullptr);
        D3D11_VIEWPORT v{x, y, w, h, 0, 1}; ctx_->RSSetViewports(1, &v);
        const float c[8] = {uv[0], uv[1], uv[2], uv[3], k ? k[0] : 0, k ? k[1] : 0, k ? k[2] : 0, k ? k[3] : 0}; ctx_->UpdateSubresource(cb_.Get(), 0, nullptr, c, 0, 0);
        ctx_->PSSetShader(ps, nullptr, 0); ctx_->PSSetShaderResources(0, 1, &src); ctx_->Draw(4, 0);
    }
    void state() {
        ctx_->IASetInputLayout(nullptr); ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); ctx_->RSSetState(raster_.Get());
        ctx_->VSSetShader(vs_.Get(), nullptr, 0); ctx_->VSSetConstantBuffers(0, 1, cb_.GetAddressOf()); ctx_->PSSetConstantBuffers(0, 1, cb_.GetAddressOf()); ctx_->PSSetSamplers(0, 1, samp_.GetAddressOf());
    }
    void compose(Target &o, int n) {
        state(); const float black[4] = {0, 0, 0, 1}; ctx_->ClearRenderTargetView(o.picRaw.Get(), black);
        for (int i = 0; i < n; i++) {
            ctx_->OMSetBlendState(i ? blend_.Get() : nullptr, nullptr, 0xffffffff);     // the scene's alpha means nothing
            for (int e = 0; e < (flat_ ? 1 : 2); e++) {
                bool srgb; auto *v = view((HANDLE)(uintptr_t)layers_[i][e].hTexture, srgb); if (!v) continue;
                auto &b = layers_[i][e].bounds; const float u = (b.uMin + b.uMax) / 2, v0 = (b.vMin + b.vMax) / 2, du = (b.uMax - b.uMin) / 2 / zoom_, dv = (b.vMax - b.vMin) / 2 / zoom_;
                const float uv[4] = {u - du, v0 - dv, u + du, v0 + dv}; const float w = flat_ ? o.w : o.w / 2;       // zoom: the middle of the picture
                quad(layer_.Get(), v, srgb ? o.picSrgb.Get() : o.picRaw.Get(), e * w, 0, w, (float)o.h, uv);
            }
        }
    }
    void convert(Target &o, int slot) {
        const float uv[4] = {0, 0, 1, 1}, k[4] = {sharp_, 1.f / o.w, 1.f / o.h, flat_ ? 0.f : 1.f}; ctx_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        quad(luma_.Get(), o.picSrv.Get(), o.yv.Get(), 0, 0, (float)o.w, (float)o.h, uv, k); quad(chroma_.Get(), o.picSrv.Get(), o.uvv.Get(), 0, 0, o.w / 2.f, o.h / 2.f, uv);
        ID3D11ShaderResourceView *none = nullptr; ctx_->PSSetShaderResources(0, 1, &none); ctx_->OMSetRenderTargets(0, nullptr, nullptr);
        ctx_->CopyResource(o.sy[slot].Get(), o.y.Get()); ctx_->CopyResource(o.suv[slot].Get(), o.uv.Get());
    }
    void read() {
        std::vector<uint8_t> buf((size_t)width(true) * height(true) * 3 / 2);
        for (;;) {
            int slot; Target *o;
            { std::unique_lock<std::mutex> l(qm_); qcv_.wait(l, [&] { return !run_ || !queue_.empty(); }); if (!run_) return; slot = queue_.front(); queue_.erase(queue_.begin()); o = of_[slot]; }
            const int W = o->w, H = o->h;
            bool ok = copy(o->sy[slot].Get(), buf.data(), W, H) && copy(o->suv[slot].Get(), buf.data() + (size_t)W * H, W, H / 2);
            { std::lock_guard<std::mutex> l(qm_); busy_[slot] = false; }
            if (ok) onPicture(buf.data(), (size_t)W * H * 3 / 2, W, H);
        }
    }
    bool copy(ID3D11Texture2D *t, uint8_t *to, int bytes, int rows) {
        D3D11_MAPPED_SUBRESOURCE m; HRESULT hr;
        // polled: a blocking Map would hold the device while the GPU works, and Present with it
        while ((hr = ctx_->Map(t, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) == DXGI_ERROR_WAS_STILL_DRAWING) std::this_thread::sleep_for(std::chrono::microseconds(300));
        if (FAILED(hr)) return fail("read back", hr);
        for (int y = 0; y < rows; y++) memcpy(to + (size_t)y * bytes, (uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)bytes);
        ctx_->Unmap(t, 0); return true;
    }
};
