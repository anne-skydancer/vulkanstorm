// SPDX-License-Identifier: GPL-3.0-or-later
// A single user-selected viewer client, using the Windows compositor.
// No global capture hook, screen coordinates as a capture target or DLL injection.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <stdexcept>

using namespace winrt;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;

int main(int argc, char** argv) try
{
    if (argc != 3) return 1;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    init_apartment();
    const auto pid = std::stoul(argv[1]);
    const auto h = reinterpret_cast<HWND>(std::stoull(argv[2]));
    DWORD actual{};
    GetWindowThreadProcessId(h, &actual);
    if (!pid || actual != pid || IsIconic(h)) return 2;

    com_ptr<ID3D11Device> device;
    com_ptr<ID3D11DeviceContext> context;
    check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
        device.put(), nullptr, context.put()));
    com_ptr<IInspectable> native;
    check_hresult(CreateDirect3D11DeviceFromDXGIDevice(device.as<IDXGIDevice>().get(), native.put()));
    auto interop = get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    GraphicsCaptureItem item{nullptr};
    check_hresult(interop->CreateForWindow(h, guid_of<GraphicsCaptureItem>(), put_abi(item)));
    const auto size = item.Size();
    auto pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
        native.as<Direct3D11::IDirect3DDevice>(), DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
    auto session = pool.CreateCaptureSession(item);
    session.IsCursorCaptureEnabled(false);
    session.StartCapture();
    Direct3D11CaptureFrame frame{nullptr};
    for (int i = 0; i < 250 && !frame; ++i)
    {
        Sleep(16);
        frame = pool.TryGetNextFrame();
    }
    if (!frame || frame.ContentSize() != size) return 3;
    using Access = ::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;
    auto surface = frame.Surface().as<Access>();
    com_ptr<ID3D11Texture2D> texture;
    check_hresult(surface->GetInterface(__uuidof(ID3D11Texture2D), texture.put_void()));
    RECT bounds{}, client{};
    POINT pt{};
    check_hresult(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)));
    if (!GetClientRect(h, &client) || !ClientToScreen(h, &pt)) return 4;
    GetWindowThreadProcessId(h, &actual);
    if (actual != pid || bounds.right - bounds.left != size.Width || bounds.bottom - bounds.top != size.Height)
        return 5;
    const auto left = pt.x - bounds.left, top = pt.y - bounds.top;
    if (left < 0 || top < 0 || left + client.right > size.Width || top + client.bottom > size.Height)
        return 6;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    com_ptr<ID3D11Texture2D> stage;
    check_hresult(device->CreateTexture2D(&desc, nullptr, stage.put()));
    context->CopyResource(stage.get(), texture.get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    check_hresult(context->Map(stage.get(), 0, D3D11_MAP_READ, 0, &mapped));
    _setmode(_fileno(stdout), _O_BINARY);
    for (int y = top; y < top + client.bottom; ++y)
        if (fwrite(static_cast<const char*>(mapped.pData) + y * mapped.RowPitch + left * 4,
                   4, client.right, stdout) != static_cast<size_t>(client.right)) return 7;
    context->Unmap(stage.get(), 0);
    session.Close();
    frame.Close();
    pool.Close();
    return 0;
}
catch (const winrt::hresult_error& e)
{
    fprintf(stderr, "Capture error 0x%08x\n", static_cast<unsigned>(e.code().value));
    return 8;
}
catch (const std::exception& e)
{
    fprintf(stderr, "%s\n", e.what());
    return 9;
}
