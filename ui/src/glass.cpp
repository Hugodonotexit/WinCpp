// Glass of our own: a copy of the screen behind a surface is blurred, bent near the outline, tinted and lit by a
// pixel shader, once per copy. A frame then draws the finished picture. Without a graphics card that can, the
// caller falls back to Windows' own blur (look.h).
#include <wincpp/ui/gpu.h>

#include <algorithm>
#include <cstring>

#include <d3d11.h>
#include <d3dcompiler.h>

#include "gpu_core.h"

namespace wincpp::ui::gpu {

namespace {

constexpr char kShaders[] = R"(
cbuffer P : register(b0) {
    float4 a;    // blur: xy the step between samples. glass: xy the surface's size, z the margin, w the corner radius
    float4 b;    // glass: xy one over the copy's size, z the bezel's width, w how far the outline bends
    float4 tint; // rgb, and how much of it
    float4 c;    // glass: x the rim's light, y the saturation
};
Texture2D t0 : register(t0);
SamplerState s0 : register(s0);
struct V {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};
V vs(uint id : SV_VertexID) { // one triangle over the whole target
    V o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float4 copy(V i) : SV_Target {
    return float4(t0.Sample(s0, i.uv).rgb, 1);
}
float4 blur(V i) : SV_Target { // nine taps of a bell curve, read as five between the pixels
    static const float o[3] = {0.0, 1.3846153846, 3.2307692308};
    static const float w[3] = {0.2270270270, 0.3162162162, 0.0702702703};
    float3 sum = t0.Sample(s0, i.uv).rgb * w[0];
    for (int k = 1; k < 3; ++k) {
        sum += t0.Sample(s0, i.uv + a.xy * o[k]).rgb * w[k];
        sum += t0.Sample(s0, i.uv - a.xy * o[k]).rgb * w[k];
    }
    return float4(sum, 1);
}
float box(float2 p, float2 half, float r) { // the distance to a rounded rectangle's outline, negative inside
    float2 q = abs(p) - half + r;
    return length(max(q, 0)) + min(max(q.x, q.y), 0) - r;
}
float4 glass(V i) : SV_Target {
    float2 size = a.xy, half = size * 0.5, p = i.uv * size, rel = p - half;
    float r = min(a.w, min(half.x, half.y));
    float d = box(rel, half, r);
    float cover = saturate(0.5 - d);
    float2 n = float2(box(rel + float2(1, 0), half, r) - box(rel - float2(1, 0), half, r), box(rel + float2(0, 1), half, r) - box(rel - float2(0, 1), half, r));
    n = length(n) > 0.0001 ? normalize(n) : float2(0, 0);
    // flat in the middle, curved down near the outline: there a ray is bent towards the middle, so the rim shows
    // what lies further inside, squeezed. Red bends a little more than blue.
    float t = saturate(1.0 + d / max(b.z, 1.0));
    float bend = t * t * b.w;
    float2 at = p + a.z;
    float3 col;
    col.r = t0.Sample(s0, (at - n * bend * 1.12) * b.xy).r;
    col.g = t0.Sample(s0, (at - n * bend) * b.xy).g;
    col.b = t0.Sample(s0, (at - n * bend * 0.88) * b.xy).b;
    float grey = dot(col, float3(0.299, 0.587, 0.114));
    col = lerp(float3(grey, grey, grey), col, c.y);
    col = lerp(col, tint.rgb, tint.a);
    // the light comes from the upper left: it catches the rim there and, through the glass, opposite
    float lit = abs(dot(n, normalize(float2(-0.45, -0.9))));
    col += pow(t, 6.0) * (0.25 + 0.75 * lit) * c.x;
    col *= 1.0 - 0.10 * t * t * (1.0 - lit);
    return float4(saturate(col) * cover, cover);
}
)";

struct Params {
    float a[4], b[4], tint[4], c[4];
};

struct Target {
    wil::com_ptr_nothrow<ID3D11Texture2D> texture;
    wil::com_ptr_nothrow<ID3D11RenderTargetView> into;
    wil::com_ptr_nothrow<ID3D11ShaderResourceView> from;
    UINT w = 0, h = 0;
};

/// The compiled shaders, of one device.
struct Works {
    ID3D11Device* device = nullptr;
    wil::com_ptr_nothrow<ID3D11VertexShader> vertex;
    wil::com_ptr_nothrow<ID3D11PixelShader> copy, blur, glass;
    wil::com_ptr_nothrow<ID3D11SamplerState> sampler;
    wil::com_ptr_nothrow<ID3D11Buffer> params;
    bool failed = false;
};
Works g_works;

wil::com_ptr_nothrow<ID3DBlob> compile(const char* entry, const char* target) {
    wil::com_ptr_nothrow<ID3DBlob> code, errors;
    if (FAILED(D3DCompile(kShaders, sizeof(kShaders) - 1, "glass", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors))) {
        code.reset();
    }
    return code;
}

Works* works(ID3D11Device* device) {
    if (g_works.device == device) {
        return g_works.failed ? nullptr : &g_works;
    }
    g_works = Works{};
    g_works.device = device;
    g_works.failed = true;
    const auto vs = compile("vs", "vs_4_0"), copy = compile("copy", "ps_4_0"), blur = compile("blur", "ps_4_0"), glass = compile("glass", "ps_4_0");
    if (!vs || !copy || !blur || !glass) {
        return nullptr;
    }
    D3D11_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; // past the copy's edge: its last pixel
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_BUFFER_DESC params = {};
    params.ByteWidth = sizeof(Params);
    params.Usage = D3D11_USAGE_DEFAULT;
    params.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_works.vertex))
        || FAILED(device->CreatePixelShader(copy->GetBufferPointer(), copy->GetBufferSize(), nullptr, &g_works.copy))
        || FAILED(device->CreatePixelShader(blur->GetBufferPointer(), blur->GetBufferSize(), nullptr, &g_works.blur))
        || FAILED(device->CreatePixelShader(glass->GetBufferPointer(), glass->GetBufferSize(), nullptr, &g_works.glass))
        || FAILED(device->CreateSamplerState(&sampler, &g_works.sampler)) || FAILED(device->CreateBuffer(&params, nullptr, &g_works.params))) {
        return nullptr;
    }
    g_works.failed = false;
    return &g_works;
}

bool make_target(ID3D11Device* device, UINT w, UINT h, Target& out) {
    D3D11_TEXTURE2D_DESC kind = {};
    kind.Width = out.w = std::max(w, 1u);
    kind.Height = out.h = std::max(h, 1u);
    kind.MipLevels = kind.ArraySize = 1;
    kind.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    kind.SampleDesc.Count = 1;
    kind.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    return SUCCEEDED(device->CreateTexture2D(&kind, nullptr, &out.texture)) && SUCCEEDED(device->CreateRenderTargetView(out.texture.get(), nullptr, &out.into))
        && SUCCEEDED(device->CreateShaderResourceView(out.texture.get(), nullptr, &out.from));
}

/// One pass: `shader` reads `from` and fills `to`.
void pass(ID3D11DeviceContext* context, Works& w, ID3D11PixelShader* shader, ID3D11ShaderResourceView* from, const Target& to, const Params& params) {
    ID3D11ShaderResourceView* const none = nullptr;
    context->PSSetShaderResources(0, 1, &none); // a texture cannot be read while it is drawn into
    ID3D11RenderTargetView* const into = to.into.get();
    context->OMSetRenderTargets(1, &into, nullptr);
    const D3D11_VIEWPORT view = {0, 0, static_cast<float>(to.w), static_cast<float>(to.h), 0, 1};
    context->RSSetViewports(1, &view);
    context->UpdateSubresource(w.params.get(), 0, nullptr, &params, 0, 0);
    ID3D11Buffer* const buffer = w.params.get();
    ID3D11SamplerState* const sampler = w.sampler.get();
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(w.vertex.get(), nullptr, 0);
    context->PSSetShader(shader, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &buffer);
    context->PSSetSamplers(0, 1, &sampler);
    context->PSSetShaderResources(0, 1, &from);
    context->Draw(3, 0);
}

} // namespace

void detail::forget_glass() {
    g_works = Works{};
}

Picture glass(const std::uint8_t* bgra, int w, int h, int margin, const Glass& look) {
    Picture out;
    ID3D11Device* const device = detail::device();
    ID2D1DeviceContext* const maker = detail::maker();
    const int inner_w = w - 2 * margin, inner_h = h - 2 * margin;
    if (device == nullptr || maker == nullptr || bgra == nullptr || margin < 0 || inner_w <= 0 || inner_h <= 0 || w > 16384 || h > 16384) {
        return out;
    }
    Works* const made = works(device);
    if (made == nullptr) {
        return out;
    }
    D3D11_TEXTURE2D_DESC kind = {};
    kind.Width = static_cast<UINT>(w);
    kind.Height = static_cast<UINT>(h);
    kind.MipLevels = kind.ArraySize = 1;
    kind.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    kind.SampleDesc.Count = 1;
    kind.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA pixels = {bgra, static_cast<UINT>(w) * 4, 0};
    wil::com_ptr_nothrow<ID3D11Texture2D> screen;
    wil::com_ptr_nothrow<ID3D11ShaderResourceView> screen_view;
    Target half, quarter, other, result;
    // blurred at a quarter of the size: a wide blur for a sixteenth of the work, and nobody can tell
    if (FAILED(device->CreateTexture2D(&kind, &pixels, &screen)) || FAILED(device->CreateShaderResourceView(screen.get(), nullptr, &screen_view))
        || !make_target(device, kind.Width / 2, kind.Height / 2, half) || !make_target(device, kind.Width / 4, kind.Height / 4, quarter)
        || !make_target(device, kind.Width / 4, kind.Height / 4, other) || !make_target(device, static_cast<UINT>(inner_w), static_cast<UINT>(inner_h), result)) {
        return out;
    }
    wil::com_ptr_nothrow<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    Params p = {};
    pass(context.get(), *made, made->copy.get(), screen_view.get(), half, p);
    pass(context.get(), *made, made->copy.get(), half.from.get(), quarter, p);
    for (int round = 1; round <= 3; ++round) { // each round wider than the last
        p = {};
        p.a[0] = static_cast<float>(round) / static_cast<float>(quarter.w);
        pass(context.get(), *made, made->blur.get(), quarter.from.get(), other, p);
        p = {};
        p.a[1] = static_cast<float>(round) / static_cast<float>(quarter.h);
        pass(context.get(), *made, made->blur.get(), other.from.get(), quarter, p);
    }
    p = {};
    p.a[0] = static_cast<float>(inner_w);
    p.a[1] = static_cast<float>(inner_h);
    p.a[2] = static_cast<float>(margin);
    p.a[3] = look.corner;
    p.b[0] = 1.0F / static_cast<float>(w);
    p.b[1] = 1.0F / static_cast<float>(h);
    p.b[2] = look.bezel;
    p.b[3] = look.bend;
    p.tint[0] = GetRValue(look.tint) / 255.0F;
    p.tint[1] = GetGValue(look.tint) / 255.0F;
    p.tint[2] = GetBValue(look.tint) / 255.0F;
    p.tint[3] = std::clamp(look.tint_part, 0.0F, 1.0F);
    p.c[0] = look.rim;
    p.c[1] = 1.25F;
    pass(context.get(), *made, made->glass.get(), quarter.from.get(), result, p);
    context->ClearState(); // Direct2D draws with this device too, and expects nothing of ours left on it
    const auto surface = result.texture.try_query<IDXGISurface>();
    D2D1_BITMAP_PROPERTIES1 as = {};
    as.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
    as.dpiX = as.dpiY = 96.0F;
    if (!surface || FAILED(maker->CreateBitmapFromDxgiSurface(surface.get(), &as, &out))) {
        out.reset();
    }
    return out;
}

} // namespace wincpp::ui::gpu
