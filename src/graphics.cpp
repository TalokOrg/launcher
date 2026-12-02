#include "pch.h"

#include "resources/Fa_Light.h"
#include "resources/Fa_Regular.h"
#include "db.h"
#include "localization.h"
#include "../resource.h"

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

using namespace Hax;

extern int VERSION;

bool g_Running = true;
static int H = 620, W = 850, X = 300, Y = 100;

static ID3D11Device* g_Device;
static ID3D11DeviceContext* g_DeviceContext;
static IDXGISwapChain* g_SwapChain;
static bool g_SwapChainOccluded;
static UINT g_ResizeWidth, g_ResizeHeight;
static ID3D11RenderTargetView* g_RenderTargetView;
 
static LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

static void CreateRenderTarget();
static bool CreateDeviceD3D(HWND hWnd);
static void CleanupRenderTarget();
static void CleanupDeviceD3D();

constexpr Gui::Color g_FontCol = 0x141414FF;
constexpr Gui::Color g_BorderCol = 0xEAEAEAFF;


static Gui::FontHandle g_IconsLight, g_IconsRegular, g_Regular, g_SemiBold;

static void BeginMenu(HWND hWnd)
{
    const Rect menuBounds = {Vector2(), Gui::GetViewportSize()};

    constexpr size_t id = Hash((const char*)"AchMenu");
    Gui::Interact(id, menuBounds);

    static Optional<Vector2> s_MouseToWindowOffset;
    if (Gui::IsItemActive(id))
    {
        POINT screenMousePoint;
        ::GetCursorPos(&screenMousePoint);
        Vector2 absMousePos((float)screenMousePoint.x, (float)screenMousePoint.y);

        if (!s_MouseToWindowOffset.HasValue())
            s_MouseToWindowOffset = Hax::Gui::GetMousePos();
        else
        {
            Vector2 newWinPos = absMousePos - *s_MouseToWindowOffset;
            ::SetWindowPos(hWnd, 0, (int)newWinPos.X, (int)newWinPos.Y, 0, 0, SWP_NOZORDER | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
    else
        s_MouseToWindowOffset.Reset();


    Gui::BeginContainer(id, {.W = menuBounds.GetSize().X, .H = menuBounds.GetSize().Y});
    Gui::DrawRect({}, { (float)W, (float)H }, { .BorderColor = g_BorderCol, .BorderTh = 1_px, .FillColor = 0xF9F9F9FF, .Rounding = 10_px });
}

static void EndMenu_()
{
    Vector2 br = Gui::GetContainerBounds().Max;
    Hax::WStringBuilder sb{};
    sb.AppendF(L"v%d", VERSION);
    Vector2 sz = Gui::CalcTextSize(g_Regular, sb.View(), 12_px);
    br -= Vector2(20_px, 15_px) + sz;
    Gui::DrawString(g_Regular, sb.View(), br, 12_px, {.Color = 0xC3C3C3A0});

    Gui::EndContainer();
}

extern void LoadMod(CheatData& data);

static void LangSection()
{
    Vector2 pos = Gui::GetCursorPos();
    const float fontH = 13_px;
    const Vector2 enSize = Gui::CalcTextSize(g_Regular, L"English", fontH);
    const Vector2 ruSize = Gui::CalcTextSize(g_Regular, L"Русский", fontH);
    const Vector2 zhSize = Gui::CalcTextSize(g_Regular, L"中国人", fontH);
    const float gap = 60_px;
    const float w = enSize.X + ruSize.X + zhSize.X + gap * 2.f;
    pos.X += (Gui::GetContentRegionAvail().X - w) / 2.f;

    Rect bnds = Rect::FromPosSize(pos, enSize);
    Gui::DrawString(g_Regular, L"English", pos, fontH, {.Color = Gui::Color(g_Lang == 0 ? 0x141414FF : 0x717171FF)});
    auto res = Gui::Interact(Hash((const char*)"EnBtn"), bnds);
    if (res.Hovered)
        Gui::SetMouseIcon(Gui::MouseIcon_Hand);
    if (res.Clicked)
        g_Lang = 0;

    pos.X += gap + enSize.X;
    bnds = Rect::FromPosSize(pos, ruSize);
    Gui::DrawString(g_Regular, L"Русский", pos, fontH, {.Color = Gui::Color(g_Lang == 1 ? 0x141414FF : 0x717171FF)});
    res = Gui::Interact(Hash((const char*)"RuBtn"), bnds);
    if (res.Hovered)
        Gui::SetMouseIcon(Gui::MouseIcon_Hand);
    if (res.Clicked)
        g_Lang = 1;

    pos.X += gap + ruSize.X;
    bnds = Rect::FromPosSize(pos, zhSize);
    Gui::DrawString(g_Regular, L"中国人", pos, fontH, {.Color = Gui::Color(g_Lang == 2 ? 0x141414FF : 0x717171FF)});
    res = Gui::Interact(Hash((const char*)"ZhBtn"), bnds);
    if (res.Hovered)
        Gui::SetMouseIcon(Gui::MouseIcon_Hand);
    if (res.Clicked)
        g_Lang = 2;
}

static WNDCLASSEXW g_Wc;
static HWND g_Hwnd;

static float GetWinPadding() { return 20_px; }

void SetupWindow()
{
    ::SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    int h = ::GetSystemMetrics(SM_CYSCREEN);
    float scaleFactor = h / 1080.f;
    H = (int)(scaleFactor * H);
    W = (int)(scaleFactor * W);

    g_Wc = { sizeof(g_Wc), CS_CLASSDC, WindowProc, 0L, 0L, GetModuleHandle(nullptr), nullptr, nullptr, nullptr, nullptr, L"TalokWndClass", nullptr };
    g_Wc.hIcon   = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON1));
    g_Wc.hIconSm = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON1));
    ::RegisterClassExW(&g_Wc);
    g_Hwnd = ::CreateWindowW(g_Wc.lpszClassName, L"Talok Launcher", WS_POPUP, 100, 100, W, H, nullptr, nullptr, g_Wc.hInstance, nullptr);
    MARGINS margins = { -1, -1, -1, -1 };
    ::DwmExtendFrameIntoClientArea(g_Hwnd, &margins);

    CreateDeviceD3D(g_Hwnd);

    Hax::Gui::Initialize((Hax::Handle)g_Hwnd, g_Device);
    g_IconsLight = Gui::LoadFont(Fa_Light);
    g_IconsRegular = Gui::LoadFont(Fa_Regular);
    g_Regular = Gui::LoadSystemFont(L"Segoe UI");
    g_SemiBold = Gui::LoadSystemFont(L"Segoe UI", Gui::FontWeight::SemiBold);
}

static std::wstring useridstr;

static void DrawHeader()
{
    const Rect bnds = Rect::FromPosSize(Gui::GetCursorPos(), Vector2(Gui::GetContentRegionAvail().X, 52_px));
    Gui::PlaceItem(bnds.GetSize());
    if (!Gui::IsItemVisible(bnds))
        return;

    Gui::DrawRect(bnds, {.BorderColor = g_BorderCol, .BorderTh = 1_px, .FillColor = 0xFFFFFFFF, .Rounding = {10_px, 10_px, 0.f, 0.f}});

    const float pd = GetWinPadding();
    Vector2 pos = bnds.Min;
    pos.X += pd;
    pos.Y += 17_px;
    Gui::DrawLogo(pos, pos + Vector2(28_px, 16_px), 0x141414FF);

    const float fontH = 14_px;
    pos.X = bnds.Min.X + 80_px;
    pos.Y = bnds.Min.Y + 15_px;
    Vector2 txtSize = Gui::CalcTextSize(g_Regular, g_LocDict[g_Lang][LocKey_List], fontH);
    Gui::DrawString(g_Regular, g_LocDict[g_Lang][LocKey_List], pos, fontH, {.Color = g_FontCol});

    /*Vector2 cpy = pos;
    cpy.Y = Round(bnds.Max.Y - 1_px);
    Gui::DrawLine(cpy, cpy + Vector2(txtSize.X), {.FillColor = g_FontCol, .Th = 1.8_px});*/

    pos.X += txtSize.X + 32_px;
    txtSize = Gui::CalcTextSize(g_Regular, g_LocDict[g_Lang][LocKey_Site], fontH);
    auto res = Gui::Interact(Hash("SiteLink"), Rect::FromPosSize(pos, txtSize));
    Gui::DrawString(g_Regular, g_LocDict[g_Lang][LocKey_Site], pos, fontH, {.Color = res.Hovered ? g_FontCol : 0x717171FF});
    if (res.Hovered) Gui::SetMouseIcon(Gui::MouseIcon_Hand);
    if (res.Clicked) ShellExecuteW(NULL, L"open", L"https://talok.site", NULL, NULL, SW_SHOWNORMAL);

    // User id
    const float r = fontH;
    pos.X = bnds.Min.X + 470_px;
    pos.Y = bnds.Min.Y + 12_px;
    Rect rect = Rect::FromPosSize(pos, Vector2(r * 2.f, r * 2.f));
    Gui::DrawCircle(pos + Vector2(r, r), r, {.BorderColor = 0xD3D3D3FF, .BorderTh = 1_px, .FillColor = 0xE5E5E5FF});
    Gui::DrawString(g_IconsLight, L"\uf007", rect.GetCenter() - Gui::CalcTextSize(g_IconsLight, L"\uf007", 16_px) / 2.f, 16_px, {.Color = 0x999999FF});

    pos.X += r * 2.f + 8_px;
    pos.Y += 6_px;
    Gui::DrawString(g_Regular, useridstr.c_str(), pos, 13_px, {.Color = 0x717171FF});

    // Lang
    pos.X = bnds.Min.X + 280_px;
    pos.Y = bnds.Min.Y + 14_px;
    
    Vector2 pad = {8_px, 4_px};
    Vector2 enSize = Gui::CalcTextSize(g_Regular, L"EN", 12_px);
    Vector2 ruSize = Gui::CalcTextSize(g_Regular, L"РУ", 12_px);
    Vector2 chSize = Gui::CalcTextSize(g_Regular, L"中国人", 12_px);
    Vector2 slashSize = Gui::CalcTextSize(g_Regular, L"/", 12_px);
    Rect lBnds = Rect::FromPosSize(pos, Vector2(enSize.X + ruSize.X + chSize.X + slashSize.X * 2.f + 6_px * 5.f + 8_px * 2.f + 20_px, enSize.Y + 4_px * 2.f));
    Gui::DrawRect(lBnds, {.BorderColor = 0x4141411C, .BorderTh = 1_px, .Rounding = 6_px});
    pos += pad;
    pos.Y += 1_px;
    Gui::DrawString(g_IconsLight, L"\uf1ab", pos, 16_px, {.Color = g_FontCol});
    pos.X += 20_px + 6_px;
    pos.Y -= 1_px;
    Gui::DrawString(g_Regular, L"EN", pos, 12_px, {.Color = g_Lang == 0 ? g_FontCol : 0x717171FF});
    res = Gui::Interact(Hash("EnBtn"), Rect::FromPosSize(pos, enSize));
    if (res.Clicked) g_Lang = 0;
    if (res.Hovered) Gui::SetMouseIcon(Gui::MouseIcon_Hand);
    pos.X += 6_px + enSize.X;
    Gui::DrawString(g_Regular, L"/", pos, 12_px, {.Color = 0xAAAAAAFF});
    pos.X += 6_px + slashSize.X;
    Gui::DrawString(g_Regular, L"РУ", pos, 12_px, {.Color = g_Lang == 1 ? g_FontCol : 0x717171FF});
    res = Gui::Interact(Hash("RuBtn"), Rect::FromPosSize(pos, ruSize));
    if (res.Clicked) g_Lang = 1;
    if (res.Hovered) Gui::SetMouseIcon(Gui::MouseIcon_Hand);
    pos.X += 6_px + ruSize.X;
    Gui::DrawString(g_Regular, L"/", pos, 12_px, {.Color = 0xAAAAAAFF});
    pos.X += 6_px + slashSize.X;
    Gui::DrawString(g_Regular, L"中国人", pos, 12_px, {.Color = g_Lang == 2 ? g_FontCol : 0x717171FF});
    res = Gui::Interact(Hash("ChBtn"), Rect::FromPosSize(pos, chSize));
    if (res.Clicked) g_Lang = 2;
    if (res.Hovered) Gui::SetMouseIcon(Gui::MouseIcon_Hand);

    // Btns
    const Vector2 btnSz = {28_px, 28_px};
    pos.X = bnds.Max.X - pd - btnSz.X;
    pos.Y = bnds.GetCenter().Y - btnSz.Y / 2.f;
    Rect btnBnds = Rect::FromPosSize(pos, btnSz);
    Gui::DrawRect(btnBnds, {.BorderColor = 0x4141411C, .BorderTh = 1_px, .Rounding = 6_px});
    Vector2 iconSize = Gui::CalcTextSize(g_IconsRegular, L"\uf00d", 15_px);
    res = Gui::Interact(HAX_LINE, btnBnds);
    if (res.Hovered) Gui::SetMouseIcon(Gui::MouseIcon_Hand);
    if (res.Clicked) PostMessageW(g_Hwnd, WM_CLOSE, 0, 0);
    Gui::DrawString(g_IconsRegular, L"\uf00d", btnBnds.Min + (btnSz - iconSize) / 2.f + Vector2(0.f, 1_px), 15_px, {.Color = 0x000000FF});

    pos.X -= btnSz.X + 4_px;
    pos.Y = bnds.GetCenter().Y - btnSz.Y / 2.f;
    btnBnds = Rect::FromPosSize(pos, btnSz);
    Gui::DrawRect(btnBnds, {.BorderColor = 0x4141411C, .BorderTh = 1_px, .Rounding = 6_px});
    iconSize = Gui::CalcTextSize(g_IconsRegular, L"\uf068", 15_px);
    res = Gui::Interact(HAX_LINE, btnBnds);
    if (res.Hovered) Gui::SetMouseIcon(Gui::MouseIcon_Hand);
    if (res.Clicked) PostMessageW(g_Hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    Gui::DrawString(g_IconsRegular, L"\uf068", btnBnds.Min + (btnSz - iconSize) / 2.f + Vector2(0.f, 1_px), 15_px, {.Color = res.Hovered ? 0x000000FF : 0x979797FF});
}

static void DrawStepSpinner(Vector2 center, float spinnerRadius, Gui::Color colorHEX)
{
    double time = Gui::GetTime(); 

    double stepsPerSecond = 8.0; 

    int activeIndex = (int)(time * stepsPerSecond) % 8;

    const int NUM_DOTS = 8;
    const float STEP_RAD = 6.2831853f / NUM_DOTS;

    for (int i = 0; i < NUM_DOTS; ++i)
    {
        int distance = (activeIndex - i + NUM_DOTS) % NUM_DOTS;

        if (distance >= 0 && distance < 4)
        {
            float dotAngle = i * STEP_RAD;

            Vector2 dotPos;
            dotPos.X = center.X + cosf(dotAngle) * spinnerRadius;
            dotPos.Y = center.Y + sinf(dotAngle) * spinnerRadius;

            Gui::DrawCircle(dotPos, 2_px, {.FillColor = colorHEX});
        }
    }
}

static Vector2 DrawTag(Vector2 pos, WStringView text, Gui::Color bg, Gui::Color fg)
{
    const float gap = 5_px;
    const Vector2 pd = {6_px, 2_px};
    Vector2 sz = Gui::CalcTextSize(g_Regular, text, 11_px);

    Vector2 b = pos + sz + pd * 2.f; b.Y += 1_px;
    Gui::DrawRect(pos, b, {.FillColor = bg, .Rounding = 4_px});

    Gui::DrawString(g_Regular, text, pos + pd, 11_px, {.Color = fg});
    pos.X = b.X + gap;
    return pos;
}

static void DrawCheat(CheatData& data, float w)
{
    Rect bnds = Rect::FromPosSize(Gui::GetCursorPos(), Vector2(w, 220_px));
    Gui::PlaceItem(bnds.GetSize());
    if (!Gui::IsItemVisible(bnds))
        return;

    Gui::DrawRect(bnds, {.BorderColor = 0x4141411C, .BorderTh = 1_px, .FillColor = 0xFFFFFFFF, .Rounding = 15_px});

    const float pd = 18_px;
    const float iconSz = 42_px;

    Vector2 pos = bnds.Min;
    pos.X += pd;
    pos.Y += pd;
    pos.Y += 1_px;
    if (data.Icon != -1)
        Gui::DrawImage(data.Icon, pos, pos + Vector2(iconSz, iconSz), {.R = 8_px});

    pos.Y -= 1_px;
    pos.X += iconSz + 12_px;
    Gui::DrawString(g_SemiBold, data.GameName.c_str(), pos, 15_px, {.Color = g_FontCol});

    pos.Y += 24_px;
    if (data.Free) pos = DrawTag(pos, g_LocDict[g_Lang][LocKey_Free], 0xE8F1F5FF, 0x2E657DFF);
    if (data.Beta) pos = DrawTag(pos, g_LocDict[g_Lang][LocKey_Beta], 0xE8F5E9FF, 0x2E7D32FF);

    pos.X = bnds.Min.X + pd;
    pos.Y = bnds.Min.Y + 74_px;
    Gui::DrawLine(pos, pos + Vector2(w - pd * 2.f, 0.f), {.FillColor = 0x4141411C, .Th = 1_px});

    float fontH = 13_px;
    pos.Y = bnds.Min.Y + 85_px;
    Vector2 txtSize = Gui::CalcTextSize(g_Regular, g_LocDict[g_Lang][LocKey_Updated], fontH);
    Gui::DrawString(g_Regular, g_LocDict[g_Lang][LocKey_Updated], pos, fontH, {.Color = 0x505050FF});

    pos.X += txtSize.X + 6_px;
    Gui::DrawString(g_Regular, data.LastUpd.c_str(), pos, fontH, {.Color = g_FontCol});

    pos.X = bnds.Min.X + pd;
    pos.Y += txtSize.Y + 4_px;
    txtSize = Gui::CalcTextSize(g_Regular, g_LocDict[g_Lang][LocKey_Version], fontH);
    Gui::DrawString(g_Regular, g_LocDict[g_Lang][LocKey_Version], pos, fontH, {.Color = 0x505050FF});

    pos.X += txtSize.X + 6_px;
    Gui::DrawString(g_Regular, data.Version.c_str(), pos, fontH, {.Color = g_FontCol});

    pos.X = bnds.Min.X + pd;
    pos.Y = bnds.Min.Y + 135_px;
    txtSize = Gui::CalcTextSize(g_Regular, g_LocDict[g_Lang][LocKey_FeatList], fontH);
    Gui::DrawString(g_Regular, g_LocDict[g_Lang][LocKey_FeatList], pos, fontH, {.Color = g_FontCol});
    auto res = Gui::Interact((size_t)&data, Rect::FromPosSize(pos, txtSize));
    if (res.Hovered) Gui::SetMouseIcon(Gui::MouseIcon_Hand);
    if (res.Clicked) ShellExecuteW(NULL, L"open", L"https://talok.site", NULL, NULL, SW_SHOWNORMAL);
    pos.Y += txtSize.Y;
    Gui::DrawLine(pos, pos + Vector2(txtSize.X, 0.f), {.FillColor = g_FontCol, .Th = 1_px});

    bool en = data.State == CheatState::ReadyToLoad;

    Vector2 btnSz = {w - 2 * pd, 28_px};
    pos.Y = bnds.Max.Y - pd - btnSz.Y;
    Rect btnBnds = Rect::FromPosSize(pos, btnSz);

    switch (data.State)
    {
        case CheatState::NotRunning:
        {
            Gui::DrawRect(btnBnds, {.FillColor = 0xE5E5E5FF, .Rounding = 10_px});
            Vector2 sz = Gui::CalcTextSize(g_IconsRegular, L"\uf00d", 15_px);
            Vector2 sz2 = Gui::CalcTextSize(g_SemiBold, g_LocDict[g_Lang][LocKey_NotRunning], 12_px);
            Vector2 pos = btnBnds.GetCenter() - Vector2(sz.X + sz2.X + 8_px, sz2.Y) / 2.f;
            Vector2 cpy = pos; cpy.Y += 1_px;
            Gui::DrawString(g_IconsRegular, L"\uf00d", cpy, 15_px, {.Color = 0xAAAAAAFF});
            pos.X += sz.X + 8_px;
            Gui::DrawString(g_SemiBold, g_LocDict[g_Lang][LocKey_NotRunning], pos, 12_px, {.Color = 0xAAAAAAFF});
            break;
        }
        case CheatState::ReadyToLoad:
        {
            Gui::DrawRect(btnBnds, {.FillColor = g_FontCol, .Rounding = 10_px});
            //Vector2 sz = Gui::CalcTextSize(g_IconsRegular, L"\uf04b", 15_px);
            Vector2 sz2 = Gui::CalcTextSize(g_SemiBold, g_LocDict[g_Lang][LocKey_Load], 12_px);
            Vector2 pos = btnBnds.GetCenter() - Vector2(sz2.X, sz2.Y) / 2.f;
            //Vector2 cpy = pos; cpy.Y += 1_px;
            //Gui::DrawString(g_IconsRegular, L"\uf04b", cpy, 15_px, {.Color = 0xFFFFFFFF});
            //pos.X += sz.X + 5_px;
            Gui::DrawString(g_SemiBold, g_LocDict[g_Lang][LocKey_Load], pos, 12_px, {.Color = 0xFFFFFFFF});
            break;
        }
        case CheatState::Loading:
        {
            Gui::DrawRect(btnBnds, {.FillColor = 0xE5E5E5FF, .Rounding = 10_px});
            DrawStepSpinner(btnBnds.GetCenter(), 8_px, 0xAAAAAAFF);
            break;
        }
        case CheatState::Loaded:
        {
            Gui::DrawRect(btnBnds, {.FillColor = 0xE5E5E5FF, .Rounding = 10_px});
            Vector2 sz = Gui::CalcTextSize(g_IconsRegular, L"\uf00c", 15_px);
            Vector2 sz2 = Gui::CalcTextSize(g_SemiBold, g_LocDict[g_Lang][LocKey_Loaded], 12_px);
            Vector2 pos = btnBnds.GetCenter() - Vector2(sz.X + sz2.X + 8_px, sz2.Y) / 2.f;
            Vector2 cpy = pos; cpy.Y += 2_px;
            Gui::DrawString(g_IconsRegular, L"\uf00c", cpy, 15_px, {.Color = 0xAAAAAAFF});
            pos.X += sz.X + 8_px;
            Gui::DrawString(g_SemiBold, g_LocDict[g_Lang][LocKey_Loaded], pos, 12_px, {.Color = 0xAAAAAAFF});
            break;
        }
    }

    res = Gui::Interact((size_t)&data + HAX_LINE, btnBnds);
    if (res.Hovered) Gui::SetMouseIcon(en ? Gui::MouseIcon_Hand : data.State == CheatState::Loading ? Gui::MouseIcon_Wait : Gui::MouseIcon_NotAllowed);
    if (res.Clicked && en) { data.State = CheatState::Loading; std::thread td(LoadMod, std::ref(data)); td.detach(); }
}


extern BYTE g_UserId[16];

void RenderWindow() 
{
    WStringBuilder<64> sb;
    for (int i = 0; i < 16; ++i)
        sb.AppendF(L"%02x", (int)g_UserId[i]);
    useridstr = sb.CStr();

    ::ShowWindow(g_Hwnd, SW_SHOWDEFAULT);
    ::UpdateWindow(g_Hwnd);

    while (g_Running)
    {
        MSG msg;
        while (::PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessage(&msg);
            if (msg.message == WM_QUIT)
                g_Running = false;
        }
        if (!g_Running)
            break;

        if (g_SwapChainOccluded && g_SwapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED)
        {
            ::Sleep(10);
            continue;
        }
        g_SwapChainOccluded = false;

        if (g_ResizeWidth != 0 && g_ResizeHeight != 0)
        {
            CleanupRenderTarget();
            g_SwapChain->ResizeBuffers(0, g_ResizeWidth, g_ResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_ResizeWidth = g_ResizeHeight = 0;
            CreateRenderTarget();
        }

        Hax::Gui::LinearColor bg = 0x0;
        g_DeviceContext->OMSetRenderTargets(1, &g_RenderTargetView, nullptr);
        g_DeviceContext->ClearRenderTargetView(g_RenderTargetView, &bg.R);

        Hax::Gui::BeginFrame();
        

        BeginMenu(g_Hwnd);
        {
            const float pd = GetWinPadding();

            Gui::BeginVertical();
            DrawHeader();

            Gui::Dummy({0.f, 24_px});
            Gui::BeginHorizontal();
            Gui::Dummy({pd, 0.f});
            Gui::DrawString(g_SemiBold, g_LocDict[g_Lang][LocKey_Mods], Gui::GetCursorPos(), 16_px, {.Color = g_FontCol});
            Gui::EndHorizontal();
            Gui::Dummy({0.f, 40_px});

            // Games
            Gui::BeginContainer(HAX_LINE, {.W = Gui::GetContentRegionAvail().X, .H = Gui::GetContentRegionAvail().Y, .Clip = true, .ScrollY = true});
            {
                Gui::BeginVertical();
                //Gui::Dummy({ 0.f, 10_px });

                const float gap = 16_px;
                const float cardW = (Gui::GetContentRegionAvail().X - pd * 2.f - gap * 2.f) / 3.f;

                int i = 0;
                int n = (int)g_Cheats.size();
                for (; i < n; ++i)
                {
                    if (i % 3 == 0)
                    {
                        Gui::BeginHorizontal();
                        Gui::Space(pd);
                    }

                    DrawCheat(g_Cheats[i], cardW);
                    Gui::Space(gap);

                    if (i % 3 == 2 || i + 1 == n)
                    {
                        Gui::EndHorizontal();
                        Gui::Dummy({ 0.f, 10_px });
                    }
                }
                Gui::EndVertical();
            }
            Gui::EndContainer();

            Gui::EndVertical();
        }
        EndMenu_();
        Hax::Gui::EndFrame();

        HRESULT hr = g_SwapChain->Present(1, 0);
        g_SwapChainOccluded = (hr == DXGI_STATUS_OCCLUDED);
    }

    Hax::Gui::Shutdown();

    CleanupDeviceD3D();
    ::DestroyWindow(g_Hwnd);
    ::UnregisterClassW(g_Wc.lpszClassName, g_Wc.hInstance);
}

static LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) 
{
    if (Hax::Gui::HandleWndMsg((void*)hwnd, uMsg, wParam, lParam))
        return 1;

    switch (uMsg)
    {
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED)
            return 0;
        g_ResizeWidth = (UINT)LOWORD(lParam);
        g_ResizeHeight = (UINT)HIWORD(lParam);
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU)
            return 0;
        break;
    case WM_DESTROY:
        ::PostQuitMessage(0);
        return 0;
    }
    return ::DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static void CreateRenderTarget()
{
    ID3D11Texture2D* backBuffer;
    g_SwapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    g_Device->CreateRenderTargetView(backBuffer, nullptr, &g_RenderTargetView);
    backBuffer->Release();
}

static bool CreateDeviceD3D(HWND hWnd)
{
    DXGI_SWAP_CHAIN_DESC sd;
    ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createDeviceFlags = 0;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0, };
    HRESULT res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags, featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_SwapChain, &g_Device, &featureLevel, &g_DeviceContext);
    if (res == DXGI_ERROR_UNSUPPORTED)
        res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createDeviceFlags, featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_SwapChain, &g_Device, &featureLevel, &g_DeviceContext);
    if (res != S_OK)
        return false;

    CreateRenderTarget();
    return true;
}
    
static void CleanupRenderTarget()
{
    if (g_RenderTargetView)
    {
        g_RenderTargetView->Release();
        g_RenderTargetView = nullptr;
    }
}

static void CleanupDeviceD3D()
{
    CleanupRenderTarget();

    ID3D11RenderTargetView* nullViews [] = {nullptr}; 
    g_DeviceContext->OMSetRenderTargets(_countof(nullViews), nullViews, nullptr); 

    if (g_SwapChain) 
    { 
        g_SwapChain->Release(); 
        g_SwapChain = nullptr; 
    }

    if (g_DeviceContext)
    {
        g_DeviceContext->ClearState();
        g_DeviceContext->Flush();
        g_DeviceContext->Release(); 
        g_DeviceContext = nullptr; 
    }

    if (g_Device) 
    {
        #ifdef _DEBUG
        ID3D11Debug* d3dDebug = nullptr;
        if (SUCCEEDED(g_Device->QueryInterface(__uuidof(ID3D11Debug), (void**)&d3dDebug)))
        {
            g_Device->Release();
            g_Device = nullptr;

            d3dDebug->ReportLiveDeviceObjects(D3D11_RLDO_DETAIL);
            d3dDebug->Release();
        }
        #endif
    }
}