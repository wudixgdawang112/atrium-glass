// D3D11 device on the adapter that drives a given monitor. Rendering there
// avoids cross-adapter copies on hybrid laptops (D02).
#pragma once

#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <winrt/base.h>

#include <memory>
#include <string>

namespace atrium {

// Scratch textures shared by every GlassRenderer on one device. Backdrop edge
// extension and HDR conversion fill and consume them within a single update, so
// per-renderer copies would only duplicate VRAM.
struct BackdropScratch {
    winrt::com_ptr<ID3D11Texture2D> edge;
    winrt::com_ptr<ID3D11ShaderResourceView> edgeSrv;
    UINT edgeW = 0, edgeH = 0;
    DXGI_FORMAT edgeFormat = DXGI_FORMAT_UNKNOWN;
    winrt::com_ptr<ID3D11Texture2D> hdr;
    winrt::com_ptr<ID3D11ShaderResourceView> hdrSrv;
    UINT hdrW = 0, hdrH = 0;
    // Drops the textures when a renderer releases its GPU resources; the next
    // backdrop update recreates them on demand.
    void Release();
};

struct Gpu {
    winrt::com_ptr<IDXGIFactory2> factory;
    winrt::com_ptr<ID3D11Device> device;
    winrt::com_ptr<ID3D11DeviceContext> context;
    std::shared_ptr<BackdropScratch> scratch;
    std::wstring adapterName;

    static Gpu ForMonitor(HMONITOR monitor);
    static Gpu ForWarp();
};

} // namespace atrium
