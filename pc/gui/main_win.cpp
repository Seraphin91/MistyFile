// MistyFile — app PC (fenêtre Windows, Dear ImGui + DirectX 11).
//
//   MistyFile.exe           réseau local
//   MistyFile.exe --local   tests sur ce PC seulement (fausse Switch)
//   MistyFile.exe --allow-local-network
//                           (en administrateur, lancé par l'app : règle du pare-feu Windows)

#include <d3d11.h>
#include <dwmapi.h>
#include <objbase.h>

#include <chrono>
#include <string>

#include "app.hpp"
#include "firewall_win.hpp"
#include "i18n.hpp"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "net.hpp"
#include "pc_util.hpp"
#include "widgets.hpp"

namespace {

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGISwapChain* g_swapChain = nullptr;
ID3D11RenderTargetView* g_target = nullptr;
bool g_occluded = false;
UINT g_resizeWidth = 0;
UINT g_resizeHeight = 0;
float g_scale = 1.0f;
sb::gui::App* g_app = nullptr;

void createRenderTarget() {
    ID3D11Texture2D* back = nullptr;
    g_swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
    g_device->CreateRenderTargetView(back, nullptr, &g_target);
    back->Release();
}

void cleanupRenderTarget() {
    if (g_target) {
        g_target->Release();
        g_target = nullptr;
    }
}

bool createDevice(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd;
    ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[2] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL level;
    HRESULT res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                                D3D11_SDK_VERSION, &sd, &g_swapChain, &g_device, &level, &g_context);
    if (res == DXGI_ERROR_UNSUPPORTED) {  // pas de carte graphique compatible : rendu logiciel
        res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
                                            &sd, &g_swapChain, &g_device, &level, &g_context);
    }
    if (res != S_OK) return false;
    createRenderTarget();
    return true;
}

void cleanupDevice() {
    cleanupRenderTarget();
    if (g_swapChain) g_swapChain->Release();
    if (g_context) g_context->Release();
    if (g_device) g_device->Release();
    g_swapChain = nullptr;
    g_context = nullptr;
    g_device = nullptr;
}

void loadFonts() {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::GetStyle().FontSizeBase = 17.0f;
    ImFont* regular = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 17.0f);
    ImFont* bold = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\seguisb.ttf", 17.0f);
    if (!bold) bold = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeuib.ttf", 17.0f);
    if (!regular) regular = io.Fonts->AddFontDefault();
    if (!bold) bold = regular;
    io.FontDefault = regular;
    sb::ui::setup(sb::ui::Device::Pc, regular, bold);
}

// Barre de titre sombre, de la couleur de l'app (Windows 10 / 11).
void darkTitleBar(HWND hwnd) {
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    const COLORREF caption = RGB(45, 45, 45);
    const COLORREF text = RGB(235, 235, 235);
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    DwmSetWindowAttribute(hwnd, 36 /* DWMWA_TEXT_COLOR */, &text, sizeof(text));
}

}  // namespace

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static LRESULT WINAPI wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return true;
    switch (msg) {
        case WM_APP:  // réveil : la Switch attend une réponse
            return 0;
        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) return 0;
            g_resizeWidth = LOWORD(lParam);
            g_resizeHeight = HIWORD(lParam);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            info->ptMinTrackSize.x = static_cast<LONG>(860 * g_scale);
            info->ptMinTrackSize.y = static_cast<LONG>(540 * g_scale);
            return 0;
        }
        case WM_SYSCOMMAND:
            if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
            break;
        case WM_CLOSE:
            if (g_app && !g_app->requestClose()) return 0;  // transfert en cours : on demande d'abord
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int) {
    sb::gui::AppOptions options;
    for (const auto& arg : sb::pc::utf8Args(0, nullptr)) {
        // Instance lancée en administrateur par « Autoriser » (pare-feu) : rien d'autre.
        if (arg == sb::gui::firewall::kAllowArg) return sb::gui::firewall::applyAllow();
        if (arg == "--local") options.localOnly = true;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::string err;
    if (!sb::net::init(err)) {
        MessageBoxW(nullptr, sb::gui::widen(sb::tr("Network unavailable (Winsock).")).c_str(), L"MistyFile", MB_ICONERROR);
        return 1;
    }

    ImGui_ImplWin32_EnableDpiAwareness();
    g_scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));

    WNDCLASSEXW wc = {sizeof(wc), CS_CLASSDC, wndProc, 0L, 0L, instance, nullptr, LoadCursor(nullptr, IDC_ARROW),
                      nullptr, nullptr, L"MistyFileWindow", nullptr};
    wc.hIcon = static_cast<HICON>(LoadImageW(instance, L"IDI_APP", IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                             GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(instance, L"IDI_APP", IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                               GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.hbrBackground = CreateSolidBrush(RGB(45, 45, 45));
    RegisterClassExW(&wc);
    const std::wstring title = options.localOnly ? sb::gui::widen(std::string("MistyFile ") + sb::tr("(test mode)"))
                                                 : std::wstring(L"MistyFile");
    HWND hwnd = CreateWindowW(wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                              static_cast<int>(1180 * g_scale), static_cast<int>(760 * g_scale), nullptr, nullptr,
                              wc.hInstance, nullptr);
    darkTitleBar(hwnd);
    if (!createDevice(hwnd)) {
        cleanupDevice();
        MessageBoxW(hwnd, sb::gui::widen(sb::tr("Unable to initialize the display (DirectX 11).")).c_str(), L"MistyFile",
                    MB_ICONERROR);
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // pas de imgui.ini à côté de l'exe
    ImGui::StyleColorsDark();
    loadFonts();

    sb::gui::App app;
    if (!app.init(hwnd, g_device, options, err)) {
        const std::wstring text =
            sb::gui::widen(sb::trf("MistyFile cannot start:\n\n{0}\n\nMistyFile may already be running.", err));
        MessageBoxW(hwnd, text.c_str(), L"MistyFile", MB_ICONERROR);
        app.shutdown();
        ImGui::DestroyContext();
        cleanupDevice();
        DestroyWindow(hwnd);
        sb::net::cleanup();
        return 1;
    }
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(g_scale);
    style.FontScaleDpi = g_scale;

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);
    g_app = &app;

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    using Clock = std::chrono::steady_clock;
    auto lastInput = Clock::now();
    bool running = true;
    while (running) {
        MSG msg;
        bool hadInput = false;
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) running = false;
            if (msg.message != WM_APP && msg.message != WM_TIMER) hadInput = true;
        }
        if (!running) break;
        if (hadInput) lastInput = Clock::now();

        // Le contrôleur tourne toujours, même fenêtre réduite : la Switch peut piloter le PC.
        app.tick();
        if (app.closeConfirmed()) {
            DestroyWindow(hwnd);
            continue;
        }

        const bool hidden = IsIconic(hwnd) ||
                            (g_occluded && g_swapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED);
        if (hidden) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
            continue;
        }
        g_occluded = false;

        // Rien ne bouge : on économise le processeur (quelques images par seconde seulement).
        const bool idle = !app.isActive() && Clock::now() - lastInput > std::chrono::milliseconds(1500);
        if (idle) MsgWaitForMultipleObjects(0, nullptr, FALSE, GetForegroundWindow() == hwnd ? 100 : 250, QS_ALLINPUT);

        if (g_resizeWidth != 0 && g_resizeHeight != 0) {
            cleanupRenderTarget();
            g_swapChain->ResizeBuffers(0, g_resizeWidth, g_resizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeWidth = g_resizeHeight = 0;
            createRenderTarget();
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        app.frame();
        ImGui::Render();

        const float clear[4] = {45 / 255.0f, 45 / 255.0f, 45 / 255.0f, 1.0f};
        g_context->OMSetRenderTargets(1, &g_target, nullptr);
        g_context->ClearRenderTargetView(g_target, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_occluded = g_swapChain->Present(1, 0) == DXGI_STATUS_OCCLUDED;
    }

    g_app = nullptr;
    app.shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    cleanupDevice();
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    sb::net::cleanup();
    CoUninitialize();
    return 0;
}
