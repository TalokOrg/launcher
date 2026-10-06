
#define HAXGUI_INCLUDE_INTERNAL
#include "hax_gui.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <windowsx.h>
#include <wincodec.h>
#include <dwrite_3.h>
#include <wrl/client.h>
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "Windowscodecs.lib")

#undef LoadIcon

using Microsoft::WRL::ComPtr;

namespace Hax::Gui
{
    Allocator g_StateAlloc;
}

namespace Hax::Gui
{
    HotData G;

    struct ContainerState
    {
        Rect Bounds;
        struct
        {
            Vector2     Offset = { -1.f, -1.f };
            float       TargetOffsetY = -1.f;
            float       LastTimeHeldX, LastTimeHeldY;
            ScrollStyle Style;
        } Scroll;
    };

    struct Glyph
    {
        bool Baked;

        float OffX, OffY;
        int W, H;
        Vector2 UV0, UV1;
        float Advance;
    };

    class WoffLoader;
    struct Font
    {
        IDWriteFontFace* FontFace;
        WoffLoader* WoffLoader;
        HashMap<Pair<uint32, uint32>, Glyph> Glyphs;
        HashMap<Pair<char16, char16>, float> Kernings;

        float Ascent, Descent, LineHeight, CapHeight;
        float DesignUnitsPerEm;
    };

    
    static Glyph& FindOrLoadGlyph(Font& font, uint32 sym, float sz);
    static Glyph& FindOrLoadGlyph(Font& font, uint32 sym, uint32 sz);
    static float GetKerning(Font& font, char16 sym1, char16 sym2);
    
    static Layer* FindLayerById(size_t id);
    void Initialize(Handle hwnd);
    static void UpdateKeyNames(HKL layout);
    static void ProcessWndMsgs(Context& ctx);
    static void ResetLayer(Layer& layer);
    static void UpdateMousePos(Mouse& mouse, Viewport& viewport);
    static void UpdateViewportBounds(Viewport& viewport);
    static void UpdateViewportScale(Viewport& viewport);
    static void UpdateWheelScroll(size_t id, ContainerState& state, float maxHeight, float maxOffset);
    static bool UpdateMouseIcon();
    static void UpdateKeyboardInputs();
    static Vector2 AddGlyphToLayer(Layer& layer, Glyph& glyph, const Vector2& pos, float size, const GlyphParams& params = {});
    static FontHandle LoadWoffFont(Span<const uint8> rawData);

    Context* g_Context;
    static Hax::String g_KeyToName[256];

    void BeginFrame()
    {
        HAX_ASSERT(g_Context != nullptr && "Context not set");

        g_Context->TotalFrames++;

        {
            Timer& timer = g_Context->Timer;

            int64 totalTicksThisFrame = 0;
            ::QueryPerformanceCounter((LARGE_INTEGER*)&totalTicksThisFrame);

            timer.DeltaTime = (float)(totalTicksThisFrame - timer.TotalTicksLastFrame) / timer.TicksPerSecond;
            timer.Time += timer.DeltaTime;
            timer.TotalTicksLastFrame = totalTicksThisFrame;

            timer.FramerateSecPerFrameAccum += timer.DeltaTime - timer.FramerateSecPerFrame[timer.FramerateSecPerFrameIdx];
            timer.FramerateSecPerFrame[timer.FramerateSecPerFrameIdx] = timer.DeltaTime;
            timer.FramerateSecPerFrameCount = Max(timer.FramerateSecPerFrameCount, ++timer.FramerateSecPerFrameIdx);
            timer.FramerateSecPerFrameIdx %= (int)_countof(timer.FramerateSecPerFrame);
        }

        {
            Viewport& viewport = g_Context->Viewport;
            UpdateViewportBounds(viewport);
        }

        {
            Mouse& mouse = g_Context->Mouse;
            UpdateMousePos(mouse, g_Context->Viewport);
            mouse.PrevLmbDown = mouse.LmbDown;
            mouse.DeltaWheel = Vector2();
            mouse.PrevIcon = mouse.Icon;
            mouse.Icon = MouseIcon_Arrow;
            mouse.PrevDownDuration = mouse.DownDuration;
            if (mouse.DownDuration >= 0.f) 
                mouse.DownDuration += g_Context->Timer.DeltaTime;
        }

        {
            g_Context->LayerStack.Clear();
            g_Context->CurrentLayer = g_Context->DefaultLayer;

            for (Layer* layer : g_Context->Layers)
                ResetLayer(*layer);
        }

        g_Context->KeysPressedThisFrame.Clear();
        g_Context->CharsPressedThisFrame.Clear();
        ProcessWndMsgs(*g_Context);

        {
            Interaction& inter = g_Context->Interaction;

            inter.ThisFrame.HoveredItem = inter.NextFrame.HoveredItem;
            inter.ThisFrame.HoveredContainer = inter.NextFrame.HoveredContainer;
            inter.ThisFrame.ActiveItemId = inter.NextFrame.ActiveItemId;
            inter.NextFrame.ActiveItemId = kInvalidId;
            inter.ClickedItemId = kInvalidId;

            if (g_Context->Mouse.IsLmbJustPressed())
            {
                inter.ThisFrame.ActiveItemId = inter.ThisFrame.HoveredItem.Id;
                inter.FocusedItemId = inter.ThisFrame.ActiveItemId;
            }

            if (g_Context->Mouse.IsLmbJustReleased())
            {
                if (inter.ThisFrame.ActiveItemId == inter.ThisFrame.HoveredItem.Id)
                    inter.ClickedItemId = inter.ThisFrame.ActiveItemId;
                inter.ThisFrame.ActiveItemId = kInvalidId;
            }

            inter.NextFrame.HoveredItem = {};
            inter.NextFrame.HoveredContainer = {};
        }

        UpdateKeyboardInputs();
        
        {
            Context& ctx = *g_Context;

            Timer& timer = ctx.Timer;
            G.Time = timer.Time;
            G.DeltaTime = timer.DeltaTime;
            G.Framerate = timer.FramerateSecPerFrameCount / timer.FramerateSecPerFrameAccum;

            Interaction& inter = ctx.Interaction;
            G.ActiveItemId = inter.ThisFrame.ActiveItemId;
            G.HoveredItemId = inter.ThisFrame.HoveredItem.Id;
            G.ClickedItemId = inter.ClickedItemId;
            G.FocusedItemId = inter.FocusedItemId;

            G.MousePos = ctx.Mouse.Pos;
            G.MouseAbsPos = ctx.Mouse.AbsPos;
            G.MouseDeltaPos = ctx.Mouse.DeltaPos;

            G.ViewportSize = ctx.Viewport.Size;
            G.ViewportScreenPos = ctx.Viewport.AbsPos;
            G.ScaleFactor = ctx.Viewport.ScaleFactor;
        }
    }

    void EndFrame()
    {
        for (Layer* layer : g_Context->Layers)
        {
            HAX_ASSERT(layer->ContainerStack.Empty() && "Begin / End container mismatch!");
            HAX_ASSERT(layer->ClipRectStack.Empty() && "Push / Pop cliprect mismatch!");
            HAX_ASSERT(layer->RotationStack.Empty() && "Begin / End rotation mismatch!");
            HAX_ASSERT(layer->LayoutStack.Empty() && "Begin / End layout mismatch!");
        }

        if (!g_Context->Bitmap.DirtyRect.IsInverted())
        {
            auto& bitmap = g_Context->Bitmap;
            uint8* src = bitmap.Pixels + kBitmapSize * bitmap.DirtyRect.MinY + bitmap.DirtyRect.MinX;
            g_Context->Backend->UpdateTextureRegion(bitmap.Texture, bitmap.DirtyRect, src, kBitmapSize);

            bitmap.DirtyRect.MinX =  bitmap.DirtyRect.MinY = (uint32)-1;
            bitmap.DirtyRect.MaxX =  bitmap.DirtyRect.MaxY = 0;
        }

        std::sort(g_Context->Layers.begin(), g_Context->Layers.end(), [](Layer* l1, Layer* l2) { return l1->ZOrder < l2->ZOrder; });
        g_Context->Backend->Render();
    }

    uint64 GetFrameIndex()
    {
        return g_Context->TotalFrames;
    }

    void Shutdown()
    {
        HAX_ASSERT(g_Context != nullptr);

        for (auto& p : g_Context->StatePools)                   { Delete(g_StateAlloc, p.Value); }
        for (Layer* layer : g_Context->Layers)                  { Delete(g_Context->GeneralAlloc, layer); }
        for (size_t i = 0; i < g_Context->Fonts.Size(); ++i)    { UnloadFont((FontHandle)i); }
        for (size_t i = 0; i < g_Context->Textures.Size(); ++i) { UnloadImage((TextureHandle)i); }

        g_Context->Layers.ClearFree();
        g_Context->LayerStack.ClearFree();
        g_Context->Fonts.ClearFree();
        g_Context->Textures.ClearFree();
        g_Context->StatePools.ClearFree();
        g_Context->KeysPressedThisFrame.ClearFree();
        g_Context->CharsPressedThisFrame.ClearFree();

        g_Context->Backend->DestroyTexture(g_Context->Bitmap.Texture);
        Free(g_Context->FontAlloc, g_Context->Bitmap.Pixels);

        g_Context->DWriteFactory->UnregisterFontFileLoader(g_Context->DWriteFontFileLoader);
        g_Context->DWriteFontFileLoader->Release();
        g_Context->DWriteFactory->Release();

        if (g_Context->ShouldCoUninitialize)
            CoUninitialize();

        Delete(g_Context->GeneralAlloc, g_Context->Backend);

        #ifdef _DEBUG
        StringBuilder<> sb;
        sb.AppendF("Memory leaks:\nFonts - %zu\nGeneral - %zu\nState pools - %zu\n", 
            g_Context->FontAlloc.TotalAllocated, g_Context->GeneralAlloc.TotalAllocated, g_StateAlloc.TotalAllocated);
        ::OutputDebugStringA(sb.CStr());
        #endif

        Delete(g_Context);
        g_Context = nullptr;
    }

    bool Initialized()
    {
        return g_Context != nullptr;
    }

    void SetLogFile(LogFile* logFile)
    {
        HAX_ASSERT(g_Context != nullptr);
        g_Context->Logger = logFile;
    }

    void SetMouseIcon(MouseIcon icon)
    {
        HAX_ASSERT(g_Context != nullptr);
        g_Context->Mouse.Icon = icon;
    }

    Handle GetMouseTexture()
    {
        HAX_ASSERT(g_Context != nullptr);
        MouseIcon icon = g_Context->Mouse.PrevIcon;

        if (icon == MouseIcon_Default)
            return (Handle)::GetCursor();

        if (icon == MouseIcon_None)
            return 0;

        HCURSOR hCustomCursor = (HCURSOR)g_Context->Mouse.Textures[icon];
        if (hCustomCursor != nullptr)
            return (Handle)hCustomCursor;

        LPTSTR winIcon = IDC_ARROW;
        switch (icon)
        {
            case MouseIcon_Arrow:        winIcon = IDC_ARROW; break;
            case MouseIcon_TextInput:    winIcon = IDC_IBEAM; break;
            case MouseIcon_ResizeAll:    winIcon = IDC_SIZEALL; break;
            case MouseIcon_ResizeEW:     winIcon = IDC_SIZEWE; break;
            case MouseIcon_ResizeNS:     winIcon = IDC_SIZENS; break;
            case MouseIcon_ResizeNESW:   winIcon = IDC_SIZENESW; break;
            case MouseIcon_ResizeNWSE:   winIcon = IDC_SIZENWSE; break;
            case MouseIcon_Hand:         winIcon = IDC_HAND; break;
            case MouseIcon_Wait:         winIcon = IDC_WAIT; break;
            case MouseIcon_Progress:     winIcon = IDC_APPSTARTING; break;
            case MouseIcon_NotAllowed:   winIcon = IDC_NO; break;
        }
        return (Handle)::LoadCursorW(nullptr, winIcon);
    }

    bool IsLmbReleased()
    {
        HAX_ASSERT(g_Context != nullptr);
        return !g_Context->Mouse.LmbDown;
    }

    bool IsLmbJustReleased()
    {
        HAX_ASSERT(g_Context != nullptr);
        return g_Context->Mouse.IsLmbJustReleased();
    }

    bool IsLmbJustPressed()
    {
        HAX_ASSERT(g_Context != nullptr);
        return g_Context->Mouse.IsLmbJustPressed();
    }

    bool IsLmbPressed()
    {
        HAX_ASSERT(g_Context != nullptr);
        return g_Context->Mouse.LmbDown;
    }

    void SetMouseTexture(MouseIcon icon, Handle tex)
    {
        HAX_ASSERT(g_Context != nullptr);
        g_Context->Mouse.Textures[icon] = tex;
    }

    void SetMouseTextureFromRes(MouseIcon icon, Handle hModule, int res)
    {
        HAX_ASSERT(g_Context != nullptr);
        g_Context->Mouse.Textures[icon] = (Handle)::LoadCursor((HMODULE)hModule, MAKEINTRESOURCE(res));
    }

    //

    long HandleWndMsg(void* hwnd, uint32 msg, uintptr wParam, uint64 lParam)
    {
        if (g_Context == nullptr)
            return 0;

        if (msg == WM_SETCURSOR)
        {
            if (LOWORD(lParam) == HTCLIENT && UpdateMouseIcon())
                return 1;
            return 0;
        }

        WndMsg newMsg
        {
            .Hwnd = (HWND)hwnd,
            .Msg = msg,
            .WParam = wParam,
            .LParam = lParam
        };
        
        switch (msg)
        {
            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK:
            case WM_LBUTTONUP:
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL:
            case WM_KEYDOWN:
            case WM_KEYUP:
            case WM_SYSKEYDOWN:
            case WM_SYSKEYUP:
            case WM_CHAR:
            case WM_POINTERDOWN:
            case WM_POINTERUP:
            case WM_POINTERUPDATE:
            case WM_INPUTLANGCHANGE:
                g_Context->WndMsgQueue.Write(newMsg);
        }

        return 0;
    }

    // Layer

    void CreateLayer(WStringView name, int zOrder)
    {
        HAX_ASSERT(g_Context != nullptr);

        size_t id = Hash(name);

        for (Layer* layer : g_Context->Layers)
        {
            HAX_ASSERT(layer->Id != id && "Layer name already occupied");
            HAX_ASSERT(layer->ZOrder != zOrder && "Layer zorder already occupied");
        }

        Layer* newLayer = New<Layer>(g_Context->GeneralAlloc);
        newLayer->Id = id;
        newLayer->ZOrder = zOrder;
        ResetLayer(*newLayer);

        g_Context->Layers.PushBack(newLayer);

        if (g_Context->CurrentLayer == nullptr)
            g_Context->CurrentLayer = newLayer;
    }

    void CreateLayer(int zOrder)
    {
        wchar_t name[20]{};
        swprintf_s(name, _countof(name), L"Layer_%d", zOrder);

        CreateLayer(name, zOrder);
    }

    void SwitchLayer(WStringView name)
    {
        HAX_ASSERT(g_Context != nullptr);

        size_t id = Hash(name);
        Layer* layer = FindLayerById(id);

        HAX_ASSERT(layer != nullptr && "Layer not found");

        g_Context->LayerStack.PushBack(g_Context->CurrentLayer);
        g_Context->CurrentLayer = layer;
    }

    void SwitchLayer(int zOrder)
    {
        Layer* target = nullptr;
        for (Layer* layer : g_Context->Layers)
            if (layer->ZOrder == zOrder)
                target = layer;

        HAX_ASSERT(target != nullptr && "Layer not found");

        g_Context->LayerStack.PushBack(g_Context->CurrentLayer);
        g_Context->CurrentLayer = target;
    }

    void RestoreLayer()
    {
        HAX_ASSERT(!g_Context->LayerStack.Empty() && "Layer stack empty");

        g_Context->CurrentLayer = g_Context->LayerStack.Last();
        g_Context->LayerStack.PopBack();
    }

    static Layer& GetCurrentLayer()
    {
        HAX_ASSERT(g_Context != nullptr);
        return *g_Context->CurrentLayer;
    }

    int GetCurLayerZOrder()
    {
        return GetCurrentLayer().ZOrder;
    }

    static void AddRenderItemToLayer(Layer& layer, RenderItem& item, const RenderItemRes& resources = {})
    {
        layer.RenderItems.PushBack(item);

        RenderBatch newBatch{};

        if (!layer.RenderBatches.Empty())
        {
            const RenderBatch& prevBatch = layer.RenderBatches.Last();

            newBatch = prevBatch;
            newBatch.ActionMask = RenderBatchAction_None;
            newBatch.InstancesNum = 0;
        }

        if (resources.Image != nullptr && resources.Image != newBatch.Texture)
        {
            newBatch.Texture = resources.Image;
            newBatch.ActionMask |= RenderBatchAction_SetTexture;
        }

        if (newBatch.ClipRect != layer.CurrentClipRect)
        {
            newBatch.ClipRect = layer.CurrentClipRect;
            newBatch.ActionMask |= RenderBatchAction_SetClipRect;
        }

        if (newBatch.ActionMask != RenderBatchAction_None)
            layer.RenderBatches.PushBack(newBatch);

        layer.RenderBatches.Last().InstancesNum++;
    }

    void DrawRect(const Vector2& a, const Vector2& b, const RectParams& params)
    {
        Layer& currentLayer = GetCurrentLayer();

        const bool colorsTransparent = params.FillColor.IsTransparent() && params.BorderColor.IsTransparent();
        if (colorsTransparent || IsDrawingSkipped())
            return;

        Vector4 r = params.Rounding; 
        Vector2 size = { b.X - a.X, b.Y - a.Y };

        float scale = 1.0f;
        auto checkSide = [&](float r1, float r2, float sideLen) { if (sideLen > 0.001f && (r1 + r2) > sideLen) scale = Min(scale, sideLen / (r1 + r2)); };
        checkSide(r.X, r.Y, size.X);
        checkSide(r.W, r.Z, size.X);
        checkSide(r.X, r.W, size.Y);
        checkSide(r.Y, r.Z, size.Y);
        if (scale < 1.0f)
            r.X *= scale; r.Y *= scale; r.Z *= scale; r.W *= scale;

        RenderItem item{};
        item.Color1 = params.FillColor;
        item.Color2 = params.BorderColor;
        item.Type = RenderItemType::Rect;
        item.Sin = currentLayer.CurrentRotation.Sin;
        item.Cos = currentLayer.CurrentRotation.Cos;
        item.Rect.Min = a;
        item.Rect.Max = b;
        item.Rect.R = r;
        item.Rect.BorderTh = params.BorderTh;

        AddRenderItemToLayer(currentLayer, item);
    }

    void DrawEllipse(const Vector2& c, const Vector2& r, const EllipseParams& params)
    {
        Layer& currentLayer = GetCurrentLayer();

        const bool colorsTransparent = params.FillColor.IsTransparent() && params.BorderColor.IsTransparent();
        if (colorsTransparent || IsDrawingSkipped())
            return;

        RenderItem item{};
        item.Type = RenderItemType::Ellipse;
        item.Color1 = params.FillColor;
        item.Color2 = params.BorderColor;
        item.Sin = currentLayer.CurrentRotation.Sin;
        item.Cos = currentLayer.CurrentRotation.Cos;
        item.Ellipse.Center = c;
        item.Ellipse.R = r;
        item.Ellipse.BorderTh = params.BorderTh;

        AddRenderItemToLayer(currentLayer, item);
    }

    void DrawCircle(const Vector2& c, float r, const CircleParams& params)
    {
        DrawEllipse(c, Vector2(r, r), params);
    }

    void DrawTriangle(const Vector2& a, const Vector2& b, const Vector2& c, const TriangleParams& params)
    {
        Layer& currentLayer = GetCurrentLayer();

        const bool colorsTransparent = params.FillColor.IsTransparent() && params.BorderColor.IsTransparent();
        if (colorsTransparent || IsDrawingSkipped())
            return;

        RenderItem item{};
        item.Type = RenderItemType::Triangle;
        item.Color1 = params.FillColor;
        item.Color2 = params.BorderColor;
        item.Sin = currentLayer.CurrentRotation.Sin;
        item.Cos = currentLayer.CurrentRotation.Cos;
        item.Triangle.A = a;
        item.Triangle.B = b;
        item.Triangle.C = c;
        item.Triangle.BorderTh = params.BorderTh;

        AddRenderItemToLayer(currentLayer, item);
    }

    void DrawLine(Vector2 a, Vector2 b, const LineParams& params)
    {
        Layer& currentLayer = GetCurrentLayer();

        if (params.Th <= 0.f || IsDrawingSkipped())
            return;

        a.X = Floor(a.X) + 0.5f;
        a.Y = Floor(a.Y) + 0.5f;
        b.X = Floor(b.X) + 0.5f;
        b.Y = Floor(b.Y) + 0.5f;

        RenderItem item{};
        item.Type = RenderItemType::Line;
        item.Color1 = params.FillColor;
        item.Sin = currentLayer.CurrentRotation.Sin;
        item.Cos = currentLayer.CurrentRotation.Cos;
        item.Line.A = a;
        item.Line.B = b;
        item.Line.Th = params.Th;

        AddRenderItemToLayer(currentLayer, item);
    }

    void DrawImage(TextureHandle hImage, const Vector2& a, const Vector2& b, const ImageParams& params)
    {
        if (hImage == (size_t)-1)
            return;

        Layer& currentLayer = GetCurrentLayer();

        Texture2D image = g_Context->Textures[(size_t)hImage];

        if (image.View == nullptr || a.X >= b.X || a.Y >= b.Y || IsDrawingSkipped())
            return;

        RenderItem item{};
        item.Type = RenderItemType::Image;
        item.Sin = currentLayer.CurrentRotation.Sin;
        item.Cos = currentLayer.CurrentRotation.Cos;
        item.Color1 = params.BgColor;
        item.Image.A = a;
        item.Image.B = b;
        item.Image.UVmin = params.UVmin;
        item.Image.UVmax = params.UVmax;
        item.Image.R = params.R;

        AddRenderItemToLayer(currentLayer, item, {.Image = image.View});
    }

    void DrawImage(void* view, const Vector2& a, const Vector2& b, const ImageParams& params)
    {
        Layer& currentLayer = GetCurrentLayer();

        if (view == nullptr || a.X >= b.X || a.Y >= b.Y || IsDrawingSkipped())
            return;

        RenderItem item{};
        item.Type = RenderItemType::Image;
        item.Sin = currentLayer.CurrentRotation.Sin;
        item.Cos = currentLayer.CurrentRotation.Cos;
        item.Color1 = params.BgColor;
        item.Image.A = a;
        item.Image.B = b;
        item.Image.UVmin = params.UVmin;
        item.Image.UVmax = params.UVmax;
        item.Image.R = params.R;

        AddRenderItemToLayer(currentLayer, item, {.Image = view});
    }

    static Vector2 AddGlyphToLayer(Layer& layer, Glyph& glyph, const Vector2& pos, float size, const GlyphParams& params)
    {
        Vector2 tl; tl.X = pos.X + glyph.OffX;
                    tl.Y = pos.Y + glyph.OffY;
        Vector2 br; br.X = tl.X + (float)glyph.W;
                    br.Y = tl.Y + (float)glyph.H;

        RenderItem item{};
        item.Type = RenderItemType::Glyph;
        item.Sin = layer.CurrentRotation.Sin;
        item.Cos = layer.CurrentRotation.Cos;
        item.Color1 = params.Color;
        item.Glyph.A = Round(tl);
        item.Glyph.B = Round(br);
        item.Glyph.UVmin = glyph.UV0;
        item.Glyph.UVmax = glyph.UV1;

        AddRenderItemToLayer(layer, item);

        Vector2 resultPos = pos;
        resultPos.X += Round(glyph.Advance * params.Spacing);
        return resultPos;
    }

    Vector2 DrawString(FontHandle hFont, WStringView text, const Vector2& pos, float size, const TextParams& params)
    {
        Layer& currentLayer = GetCurrentLayer();

        if (size < 1.f || IsDrawingSkipped())
            return pos;

        Font& font = *g_Context->Fonts[(size_t)hFont];

        Vector2 glyphPos = Round(pos);
        size_t len = text.Length();

        for (size_t i = 0; i < len; ++i)
        {
            uint32 codePoint = (uint32)text[i];

            if (codePoint == '\n')
            {
                glyphPos = Round(Vector2(pos.X, glyphPos.Y + font.LineHeight * size));
                continue;
            }

            if (i + 1 < len && IS_SURROGATE_PAIR(text[i], text[i + 1])) 
            {
                uint32 low = (uint32)text[i + 1];
                if (IS_LOW_SURROGATE(low)) 
                {
                    wchar_t high = text[i];
                    wchar_t low = text[i + 1];
                    codePoint = 0x10000 + ((high - 0xD800) << 10) + (low - 0xDC00);
                    i++;
                }
            }

            Glyph& glyph = FindOrLoadGlyph(font, codePoint, (uint32)size);
            glyphPos = AddGlyphToLayer(currentLayer, glyph, glyphPos, size, params);

            /*if (i + 1 < len)
            {
            uint32 nextCodePoint = (uint32)text[i + 1];
            glyphPos.X += GetKerning(font, codePoint, nextCodePoint) * size;
            }*/
        }

        return glyphPos;
    }

    void DrawLogo(Vector2 a, Vector2 b, Color col)
    {
        Layer& currentLayer = GetCurrentLayer();

        if (IsDrawingSkipped())
            return;

        RenderItem item{};
        item.Type = RenderItemType::Logo;
        item.Color1 = col;
        item.Sin = currentLayer.CurrentRotation.Sin;
        item.Cos = currentLayer.CurrentRotation.Cos;
        item.Logo.A = a;
        item.Logo.B = b;

        AddRenderItemToLayer(currentLayer, item);
    }

    struct StringEditState { size_t CursorPos; float BlinkAnim; float LastTime; };

    bool StringEdit(size_t id, FontHandle hFont, wchar_t* buf, size_t bufSize, float fontH, const Rect& bounds, const StringEditParams& params)
    {
        HAX_ASSERT(g_Context != nullptr);

        if (fontH < 1.f)
            return false;

        fontH = Round(fontH);
        uint32 size = (uint32)fontH;

        size_t len = wcslen(buf);
        const Vector2 textSize = CalcTextSize(hFont, WStringView(buf, len), fontH);

        Rect area;
        area.Min = bounds.Min;
        area.Max = area.Min + Max(bounds.GetSize(), textSize);
        
        StringEditState& state = GetState<StringEditState>(id);

        auto res = Interact(id, area);
        bool clicked = res.Pressed;
        bool focused = res.Focused;

        Vector2 textPos;
        textPos.X = Round(bounds.Min.X);
        textPos.Y = Round(bounds.Min.Y + (area.GetHeight() - textSize.Y) / 2.f);

        if (buf[0] == '\0' && !params.Hint.Empty())
            DrawString(hFont, params.Hint, textPos, fontH, {.Color = params.HintColor});

        state.CursorPos = Min(state.CursorPos, len);
        const Vector2 mousePos = GetMousePos();
        if (clicked)
            state.CursorPos = (mousePos.X <= textPos.X) ? 0 : len;

        Font& font = *g_Context->Fonts[(size_t)hFont];
        float caretVisualX = textPos.X;
        bool changed = false;

        if (focused)
        {
            float totalTime = (float)GetTime();

            state.BlinkAnim += GetDeltaTime();

            if (IsKeyDownRepeat(VK_DELETE) && state.CursorPos < len)
            {
                wmemmove(&buf[state.CursorPos], &buf[state.CursorPos + 1], len - state.CursorPos);
                state.BlinkAnim = 0;
                --len;
                changed = true;
            }

            if (IsKeyDownRepeat(VK_BACK) && state.CursorPos > 0)
            {
                wmemmove(&buf[state.CursorPos - 1], &buf[state.CursorPos], len - state.CursorPos + 1);
                state.CursorPos--;
                state.BlinkAnim = 0;
                --len;
                changed = true;
            }

            if (IsKeyDownRepeat(VK_LEFT) && state.CursorPos > 0)
            {
                state.CursorPos--;
                state.BlinkAnim = 0;
                changed = true;
            }

            if (IsKeyDownRepeat(VK_RIGHT) && state.CursorPos < len)
            {
                state.BlinkAnim = 0;
                state.CursorPos++;
                changed = true;
            }

            size_t extraSpace = bufSize - len - 1;
            for (size_t i = 0; i < g_Context->CharsPressedThisFrame.Size() && i < extraSpace; ++i)
            {
                wmemmove(&buf[state.CursorPos + 1], &buf[state.CursorPos], len - state.CursorPos + 1);
                buf[state.CursorPos++] = g_Context->CharsPressedThisFrame[i];
                state.BlinkAnim = 0;
                len++;
                changed = true;
            }

            if (changed)
                state.LastTime = totalTime;
        }

        for (size_t i = 0; i <= len; ++i)
        {
            if (i == state.CursorPos)
                caretVisualX = textPos.X;

            if (i < len)
            {
                char16 sym = buf[i];
                Glyph& glyph = FindOrLoadGlyph(font, sym, fontH);
                float charWidth = glyph.Advance;

                if (clicked && mousePos.X >= textPos.X && mousePos.X < (textPos.X + charWidth))
                {
                    state.CursorPos = i + 1;
                    state.BlinkAnim = 0;

                    if (mousePos.X < (textPos.X + charWidth * 0.5f))
                    {
                        state.CursorPos = i;
                        caretVisualX = textPos.X;
                    }
                }

                textPos = AddGlyphToLayer(GetCurrentLayer(), glyph, textPos, fontH, {.Color = params.TextColor});
            }
        }

        if (focused)
        {
            if (bool cursorVisible = Mod(state.BlinkAnim, 1.20f) <= 0.80f)
            {
                Vector2 a{caretVisualX, textPos.Y};
                Vector2 b{caretVisualX, textPos.Y + textSize.Y};

                DrawLine(a, b, {.FillColor = params.CaretColor});
            }
        }

        return changed;
    }

    // Skip

    void PushSkipDrawing()
    {
        HAX_ASSERT(g_Context != nullptr);
        g_Context->CurrentLayer->SkipCounter++;
    }

    void PopSkipDrawing(uint32 count)
    {
        HAX_ASSERT(g_Context != nullptr);
        int& counter = g_Context->CurrentLayer->SkipCounter;
        HAX_ASSERT(counter > 0 && "Begin / End skip mismatch");
        counter--;
    }

    bool IsDrawingSkipped()
    {
        Layer& currentLayer = GetCurrentLayer();
        return currentLayer.SkipCounter > 0 || currentLayer.CurrentClipRect.IsInverted();
    }

    void BeginRotation(float angleRad)
    {
        Layer& currentLayer = GetCurrentLayer();
        Rotation& currentRotation = currentLayer.CurrentRotation;

        currentLayer.RotationStack.PushBack(currentRotation);

        currentRotation.Angle += angleRad;
        currentRotation.Sin = Sin(currentRotation.Angle);
        currentRotation.Cos = Cos(currentRotation.Angle);
    }

    void EndRotation()
    {
        Layer& currentLayer = GetCurrentLayer();

        HAX_ASSERT(!currentLayer.RotationStack.Empty() && "Begin / End rotation mismatch!");
        currentLayer.CurrentRotation = currentLayer.RotationStack.Last();
        currentLayer.RotationStack.PopBack();
    }

    void PushClipRect(const Rect& clipRect)
    {
        Layer& currentLayer = GetCurrentLayer();

        currentLayer.ClipRectStack.PushBack(currentLayer.CurrentClipRect); 
        currentLayer.CurrentClipRect = currentLayer.CurrentClipRect.Intersect(clipRect); 
    }

    void PopClipRect()
    {
        Layer& currentLayer = GetCurrentLayer();

        HAX_ASSERT(!currentLayer.ClipRectStack.Empty()); 
        currentLayer.CurrentClipRect = currentLayer.ClipRectStack.Last(); 
        currentLayer.ClipRectStack.PopBack();
    }

    static void BeginLayout(float spacing, LayoutType type)
    {
        Layer& layer = GetCurrentLayer();
        Layout& currentLayout = layer.CurrentLayout;

        layer.LayoutStack.PushBack(currentLayout);
        currentLayout.Bounds = Rect(currentLayout.CursorPos, currentLayout.CursorPos);
        currentLayout.Type = type;
        currentLayout.Spacing = spacing;
    }

    static void EndLayout(LayoutType type)
    {
        Layer& currentLayer = GetCurrentLayer();
        Layout& currentLayout = currentLayer.CurrentLayout;

        HAX_ASSERT(currentLayout.Type == type);
        HAX_ASSERT(!currentLayer.LayoutStack.Empty() && "Begin / End layout mismatch!");

        const Vector2 size = currentLayout.Bounds.GetSize();

        currentLayout = currentLayer.LayoutStack.Last();
        PlaceItem(size);
        currentLayer.LayoutStack.PopBack();
    }

    void BeginVertical(float spacing)
    {
        BeginLayout(spacing, LayoutType::Vertical);
    }

    void EndVertical()
    {
        EndLayout(LayoutType::Vertical);
    }

    void BeginHorizontal(float spacing)
    {
        BeginLayout(spacing, LayoutType::Horizontal);
    }

    void EndHorizontal()
    {
        EndLayout(LayoutType::Horizontal);
    }

    void PlaceItem(const Vector2& size)
    {
        Layout& currentLayout = GetCurrentLayer().CurrentLayout;

        Rect itemBounds;
        itemBounds.Min = currentLayout.CursorPos;
        itemBounds.Max = itemBounds.Min + size;
        currentLayout.Bounds.Add(itemBounds);
        currentLayout.LastItem = itemBounds;

        Space(currentLayout.Spacing + (currentLayout.IsHorizontal() ? size.X : size.Y));
    }

    void Space(float pixels)
    {
        Layout& currentLayout = GetCurrentLayer().CurrentLayout;
        if (currentLayout.IsHorizontal()) { currentLayout.CursorPos.X += pixels; }
        if (currentLayout.IsVertical())   { currentLayout.CursorPos.Y += pixels; }
    }

    Vector2 GetCursorPos()
    {
        return GetCurrentLayer().CurrentLayout.CursorPos;
    }

    Rect GetLastPlacedItem()
    {
        return GetCurrentLayer().CurrentLayout.LastItem;
    }

    void SetCursorPos(const Vector2& pos)
    {
        Layout& layout = GetCurrentLayer().CurrentLayout;
        HAX_ASSERT(layout.IsRoot() && "SetCursorPos must be used in root layers");
        layout.CursorPos = pos;
    }

    void VerticalLine(float th, const Color& color, float size)
    {
        if (size <= 0.f) 
            size = GetContentRegionAvail().Y + size;

        Rect bounds;
        bounds.Min = GetCursorPos();
        bounds.Max = bounds.Min + Vector2(th, size);

        PlaceItem(bounds.GetSize());
        if (IsItemVisible(bounds))
            DrawRect(bounds.Min, bounds.Max, {.FillColor = color});
    }

    void HorizontalLine(float th, const Color& color, float size)
    {
        if (size <= 0.f) 
            size = GetContentRegionAvail().X + size;

        Rect bounds;
        bounds.Min = GetCursorPos();
        bounds.Max = bounds.Min + Vector2(size, th);

        PlaceItem(bounds.GetSize());
        if (IsItemVisible(bounds))
            DrawRect(bounds.Min, bounds.Max, { .FillColor = color });
    }

    Rect GetLayoutBounds()
    {
        return g_Context->CurrentLayer->CurrentLayout.Bounds;
    }

    float GetLayoutSpacing()
    {
        return g_Context->CurrentLayer->CurrentLayout.Spacing;
    }

    void ResetCursor()
    {
        Layout& currentLayout = GetCurrentLayer().CurrentLayout;
        currentLayout.CursorPos = currentLayout.Bounds.Min;
    }

    bool IsItemVisible(const Rect& bounds)
    {
        Layer& currentLayer = GetCurrentLayer();
        return !IsDrawingSkipped() && currentLayer.CurrentClipRect.Intersects(bounds);
    }

    void BeginContainer(size_t id, const ContainerParams& params)
    {
        Layer& currentLayer = GetCurrentLayer();
        Container& currentContainer = currentLayer.CurrentContainer;

        // Calculate bounds
        Vector2 cursorPos = GetCursorPos();
        Vector2 spaceLeft = currentContainer.Bounds.Max - cursorPos;

        Vector2 size{params.W, params.H};
        if (size.X <= 0.f) size.X = spaceLeft.X + size.X;
        if (size.Y <= 0.f) size.Y = spaceLeft.Y + size.Y;

        uint32 flags = ContainerFlag_None;
        if (params.Clip)            { flags |= ContainerFlag_Clip; }
        if (params.ScrollX)         { flags |= ContainerFlag_ScrollX; }
        if (params.ScrollY)         { flags |= ContainerFlag_ScrollY; }
        if (params.ScrollVisible)   { flags |= ContainerFlag_ScrollVisible; }
        if (params.FitX)            { flags |= ContainerFlag_FitX; flags &= ~ContainerFlag_ScrollX; }
        if (params.FitY)            { flags |= ContainerFlag_FitY; flags &= ~ContainerFlag_ScrollY; }

        Rect bounds = Rect(cursorPos, cursorPos + size);

        Vector2 layoutPos = cursorPos;

        if (flags > ContainerFlag_Clip)
        {
            HAX_ASSERT(id > 0);
            auto& state = GetState<ContainerState>(id);
            state.Scroll.Style = params.Style;

            if (flags & ContainerFlag_FitX)
                bounds.Max.X = bounds.Min.X + state.Bounds.GetSize().X;
            if (flags & ContainerFlag_FitY)
                bounds.Max.Y = bounds.Min.Y + state.Bounds.GetSize().Y;

            auto& scroll = state.Scroll;
            if ((flags & ContainerFlag_ScrollY) != 0 && scroll.Offset.Y >= 0.f)
            {
                currentLayer.CurrentScrollId = id; 

                Vector2 mousePos = g_Context->Mouse.Pos;
                if (currentLayer.CurrentClipRect.Contains(mousePos) && bounds.Contains(mousePos))
                {
                    auto& hoveredCont = g_Context->Interaction.NextFrame.HoveredContainer;

                    if (currentLayer.ZOrder >= hoveredCont.ZOrder)
                    {
                        hoveredCont.Id = id;
                        hoveredCont.ZOrder = currentLayer.ZOrder;
                    }
                }

                bounds.Max.X -= params.Style.TrackWidth * G.ScaleFactor;
                layoutPos.Y -= Floor(scroll.Offset.Y);
            }

            if ((flags & ContainerFlag_ScrollX) != 0 && scroll.Offset.X >= 0.f)
            {
                currentLayer.CurrentScrollId = id; 

                bounds.Max.Y -= params.Style.TrackWidth * G.ScaleFactor;
                layoutPos.X -= Floor(scroll.Offset.X);
                flags |= ContainerFlag_ScrollX;
            }
        }

        currentLayer.LayoutStack.PushBack(currentLayer.CurrentLayout);

        Layout& currentLayout = currentLayer.CurrentLayout;
        currentLayout.CursorPos = layoutPos;
        currentLayout.Bounds = Rect(layoutPos, layoutPos);
        currentLayout.Type = LayoutType::Container;

        currentLayer.ContainerStack.PushBack(currentContainer);
        currentContainer.Bounds = bounds;
        currentContainer.Id = id;
        currentContainer.Flags = flags;

        if ((flags & ContainerFlag_Clip))
            PushClipRect(bounds);
    }

    Vector2 GetContentRegionAvail()
    {
        Layer& layer = *g_Context->CurrentLayer;
        return layer.CurrentContainer.Bounds.Max - layer.CurrentLayout.CursorPos;
    }

    void ScrollYTo(float posY)
    {
        size_t id = g_Context->CurrentLayer->CurrentScrollId;
        if (id == kInvalidId)
            return;

        ContainerState& state = GetState<ContainerState>(id);

        float minY = state.Bounds.Min.Y;
        float maxY = state.Bounds.Max.Y;

        if (posY > minY && posY < maxY)
            state.Scroll.TargetOffsetY = posY - minY;
    }

    void EndContainer()
    {
        Layer& currentLayer = GetCurrentLayer();
        Layout& currentLayout = currentLayer.CurrentLayout;
        Container& currentContainer = currentLayer.CurrentContainer;

        HAX_ASSERT(currentLayout.Type == LayoutType::Container);

        ContainerState* state = nullptr;
        if (currentContainer.RequiresState())
            state = &GetState<ContainerState>(currentContainer.Id);

        if (state)
            state->Bounds = currentLayout.Bounds;

        Rect contentBounds = currentLayout.Bounds;
        float maxHeight = currentContainer.Bounds.GetSize().Y;
        float maxWidth = currentContainer.Bounds.GetSize().X;
        float height = contentBounds.GetSize().Y;
        float width = contentBounds.GetSize().X;
        bool yScrollVisible = (height > maxHeight && currentContainer.ScrollY()) || currentContainer.ScrollVisible();
        bool xScrollVisible = (width > maxWidth && currentContainer.ScrollX()) || currentContainer.ScrollVisible();
        Vector2 realSize = currentContainer.Bounds.GetSize();
        if (yScrollVisible)
            realSize.X += state->Scroll.Style.TrackWidth;
        if (xScrollVisible)
            realSize.Y += state->Scroll.Style.TrackWidth;

        currentLayout = currentLayer.LayoutStack.Last();
        currentLayer.LayoutStack.PopBack();
        PlaceItem(realSize);

        if ((currentContainer.Flags & ContainerFlag_Clip))
            PopClipRect();

        // Scroll
        if (currentContainer.ScrollX() || currentContainer.ScrollY())
        {
            auto& scroll = state->Scroll;

            size_t internalId = (size_t)&scroll;

            float trackWidth = Max(3.f, state->Scroll.Style.TrackWidth * G.ScaleFactor);
            float padding = Max(0.f, Min(state->Scroll.Style.ThumbPadding * G.ScaleFactor, (trackWidth - 1) / 2.f));
            float thumbWidth = trackWidth - padding * 2.f;

            // ScrollY
            if (currentLayer.CurrentContainer.ScrollY())
            {
                if (yScrollVisible)
                {
                    height = Max(height, maxHeight);

                    bool firstFrameVisible = scroll.Offset.Y < 0.f;
                    scroll.Offset.Y = Max(0.f, Min(scroll.Offset.Y, height - maxHeight));

                    Rect trackBounds;
                    trackBounds.Min = currentLayer.CurrentContainer.Bounds.GetTR();
                    trackBounds.Max = currentLayer.CurrentContainer.Bounds.GetBR() + Vector2(trackWidth, 0.f);

                    Rect thumbBounds;
                    thumbBounds.Min = trackBounds.Min + Vector2(padding, scroll.Offset.Y / height * trackBounds.GetSize().Y + padding);
                    thumbBounds.Max = thumbBounds.Min + Vector2(thumbWidth, maxHeight / height * trackBounds.GetSize().Y - padding * 2.f);

                    InterRes trackHitTest = Interact(internalId, trackBounds);
                    InterRes thumbHitTest = Interact(internalId + 1, thumbBounds);

                    if (!firstFrameVisible)
                    {
                        Color trackColor = state->Scroll.Style.TrackCol;
                        DrawRect(trackBounds.Min, trackBounds.Max, {.BorderColor = trackColor, .FillColor = trackColor});

                        Color thumbColorHeld = state->Scroll.Style.ThumbActiveCol;
                        Color thumbColorHovered = state->Scroll.Style.ThumbHovCol;
                        Color thumbColor = thumbHitTest.Active ? thumbColorHeld : thumbHitTest.Hovered ? thumbColorHovered : state->Scroll.Style.ThumbCol;
                        DrawRect(thumbBounds.Min, thumbBounds.Max, {.FillColor = thumbColor, .Rounding = 5_px});
                    }

                    UpdateWheelScroll(currentContainer.Id, *state, maxHeight, height - maxHeight);

                    if (trackHitTest.Pressed && (float)g_Context->Timer.Time - scroll.LastTimeHeldY > 0.2f)
                    {
                        scroll.LastTimeHeldY = (float)g_Context->Timer.Time;

                        float delta = 0.f;
                        if (g_Context->Mouse.Pos.Y < thumbBounds.Min.Y) delta = -maxHeight;
                        if (g_Context->Mouse.Pos.Y > thumbBounds.Max.Y) delta = maxHeight;

                        scroll.Offset.Y += delta;
                        scroll.TargetOffsetY += delta;
                    }

                    if (thumbHitTest.Active)
                    {
                        float delta = g_Context->Mouse.DeltaPos.Y / trackBounds.GetSize().Y * height;
                        scroll.Offset.Y += delta;
                        scroll.TargetOffsetY += delta;
                    }

                    scroll.Offset.Y = Min(scroll.Offset.Y, height - maxHeight);
                    scroll.Offset.Y = Max(scroll.Offset.Y, 0.f);

                    scroll.TargetOffsetY = Max(scroll.TargetOffsetY, 0.f);
                    scroll.TargetOffsetY = Min(scroll.TargetOffsetY, height - maxHeight);
                }
                else
                {
                    scroll.Offset.Y = -1;
                    scroll.TargetOffsetY = -1;
                }
            }

            // ScrollX
            if (currentContainer.ScrollX())
            {
                if (xScrollVisible)
                {
                    width = Max(width, maxWidth);

                    bool firstFrameVisible = scroll.Offset.X < 0.f;
                    scroll.Offset.X = Max(0.f, Min(scroll.Offset.X, width - maxWidth));

                    Rect trackBounds;
                    trackBounds.Min = currentContainer.Bounds.GetBL();
                    trackBounds.Max = currentContainer.Bounds.GetBR() + Vector2(0.f, trackWidth);

                    Rect thumbBounds;
                    thumbBounds.Min = trackBounds.Min + Vector2(scroll.Offset.X / width * trackBounds.GetSize().X + padding, padding);
                    thumbBounds.Max = thumbBounds.Min + Vector2(maxWidth / width * trackBounds.GetSize().X - padding * 2.f, thumbWidth);

                    InterRes trackHitTest = Interact(internalId + 2, trackBounds);
                    InterRes thumbHitTest = Interact(internalId + 3, thumbBounds);

                    if (!firstFrameVisible)
                    {
                        Color trackColor = state->Scroll.Style.TrackCol;
                        DrawRect(trackBounds.Min, trackBounds.Max, {.FillColor = trackColor});

                        Color thumbColorHeld = state->Scroll.Style.ThumbActiveCol;
                        Color thumbColorHovered = state->Scroll.Style.ThumbHovCol;
                        Color thumbColor = thumbHitTest.Active ? thumbColorHeld : thumbHitTest.Hovered ? thumbColorHovered : state->Scroll.Style.ThumbCol;
                        DrawRect(thumbBounds.Min, thumbBounds.Max, {.FillColor = thumbColor, .Rounding = 5_px});
                    }

                    if (trackHitTest.Pressed && (float)g_Context->Timer.Time - scroll.LastTimeHeldX > 0.2f)
                    {
                        scroll.LastTimeHeldX = (float)g_Context->Timer.Time;

                        if (g_Context->Mouse.Pos.X < thumbBounds.Min.X) scroll.Offset.X -= maxWidth;
                        if (g_Context->Mouse.Pos.X > thumbBounds.Max.X) scroll.Offset.X += maxWidth;
                    }

                    if (thumbHitTest.Active)
                        scroll.Offset.X += g_Context->Mouse.DeltaPos.X / trackBounds.GetSize().X * width;

                    scroll.Offset.X = Max(scroll.Offset.X, 0.f);
                    scroll.Offset.X = Min(scroll.Offset.X, width - maxWidth);
                }
                else
                    scroll.Offset.X = -1;
            }
        }

        currentContainer = currentLayer.ContainerStack.Last();
        currentLayer.ContainerStack.PopBack();
    }

    Rect GetContainerBounds()
    {
        return g_Context->CurrentLayer->CurrentContainer.Bounds;
    }

    Span<const uint8> GetResourceData(Handle resModule, int resId, const char16* resType)
    {
        HRSRC resInfo = ::FindResource((HMODULE)resModule, MAKEINTRESOURCE(resId), resType);
        HAX_ASSERT(resInfo);

        HGLOBAL resMem = ::LoadResource((HMODULE)resModule, resInfo);
        HAX_ASSERT(resMem);

        const uint8* resData = (uint8*)::LockResource(resMem);
        HAX_ASSERT(resData);

        DWORD resDataSize = ::SizeofResource((HMODULE)resModule, resInfo);
        return Span(resData, resDataSize);
    }

    Vector2 CalcTextSize(FontHandle hFont, WStringView text, float size, float spacing)
    {
        HAX_ASSERT(g_Context != nullptr);

        Font& font = *g_Context->Fonts[(size_t)hFont];
        size = Round(size);

        Vector2 textSize = {0.f, Round(font.LineHeight * size)};
        float curLineWidth = 0.f;

        size_t len = text.Length();
        for (size_t i = 0; i < len; ++i)
        {
            char16 wc = text[i];

            if (wc == '\n')
            {
                textSize.X = Max(textSize.X, curLineWidth);
                textSize.Y += font.LineHeight * size;
                curLineWidth = 0.f;
                continue;
            }

            const Glyph& glyph = FindOrLoadGlyph(font, wc, (uint32)size);

            if (i + 1 == len)
            {
                curLineWidth += glyph.OffX + (float)glyph.W;
            }
            else
            {
                curLineWidth += glyph.Advance * spacing;
            }
        }

        textSize.X = Max(textSize.X, curLineWidth);
        return textSize;
    }

    Vector2 GetGlyphSize(FontHandle hFont, char16 sym, float h)
    {
        HAX_ASSERT(g_Context != nullptr);

        Font& font = *g_Context->Fonts[(size_t)hFont];
        h = Round(h);

        const Glyph& glyph = FindOrLoadGlyph(font, sym, (uint32)h);
        return Vector2((float)glyph.W, (float)glyph.H);
    }

    FontMetrics GetFontMetrics(FontHandle hFont, float fontH)
    {
        HAX_ASSERT(g_Context != nullptr);

        Font& font = *g_Context->Fonts[(size_t)hFont];
        fontH = Round(fontH);

        return FontMetrics
        {
            .Ascent = font.Ascent * fontH,
            .CapHeight = font.Ascent * fontH,
            .Descent = font.Descent * fontH,
            .LineHeight = font.LineHeight * fontH
        };
    }

    float GetFontLineHeight(FontHandle hFont, float fontH)
    {
        HAX_ASSERT(g_Context != nullptr);

        Font& font = *g_Context->Fonts[(size_t)hFont];
        return font.LineHeight * fontH;
    }

    float GetFontAscent(FontHandle hFont, float fontH)
    {
        HAX_ASSERT(g_Context != nullptr);

        Font& font = *g_Context->Fonts[(size_t)hFont];
        return font.Ascent * fontH;
    }

    float GetFontCapHeight(FontHandle hFont, float fontH)
    {
        HAX_ASSERT(g_Context != nullptr);

        Font& font = *g_Context->Fonts[(size_t)hFont];
        return font.CapHeight * fontH;
    }

    FontHandle LoadFont(Span<const uint8> rawData)
    {
        HAX_ASSERT(g_Context != nullptr);
        IDWriteFactory5* factory = g_Context->DWriteFactory;
        IDWriteInMemoryFontFileLoader* loader = g_Context->DWriteFontFileLoader;

        DWRITE_CONTAINER_TYPE containerType = factory->AnalyzeContainerType(rawData.Data(), (UINT32)rawData.Size());
        if (containerType == DWRITE_CONTAINER_TYPE_WOFF || containerType == DWRITE_CONTAINER_TYPE_WOFF2)
            return LoadWoffFont(rawData);

        ComPtr<IDWriteFontFile> pFontFile = nullptr;
        HRESULT res = loader->CreateInMemoryFontFileReference(factory, rawData.Data(), (UINT32)rawData.Size(), nullptr, &pFontFile);
        HAX_ASSERT(SUCCEEDED(res));
        
        IDWriteFontFile* files[] = {pFontFile.Get()};
        IDWriteFontFace* pFontFace = nullptr;
        res = factory->CreateFontFace(DWRITE_FONT_FACE_TYPE_UNKNOWN, 1, files, 0, DWRITE_FONT_SIMULATIONS_NONE, &pFontFace);
        HAX_ASSERT(SUCCEEDED(res));

        DWRITE_FONT_METRICS metrics;
        pFontFace->GetMetrics(&metrics);
        const float invEm = 1.0f / (float)metrics.designUnitsPerEm;

        Font* newFont = New<Font>(g_Context->FontAlloc);
        newFont->FontFace = pFontFace;
        newFont->Ascent = metrics.ascent * invEm;
        newFont->Descent = metrics.descent * invEm;
        newFont->CapHeight = metrics.capHeight * invEm;
        newFont->LineHeight = (metrics.ascent + metrics.descent + metrics.lineGap) * invEm;
        newFont->DesignUnitsPerEm =  (float)metrics.designUnitsPerEm;

        g_Context->Fonts.PushBack(newFont);
        return (FontHandle)(g_Context->Fonts.Size() - 1);
    }

    class WoffLoader : public IDWriteFontFileLoader 
    {
    public:
        WoffLoader(IDWriteFontFileStream* s) : m_Stream(s)    { m_Stream->AddRef(); }
        ~WoffLoader()                                         { m_Stream->Release(); }

        HRESULT STDMETHODCALLTYPE   CreateStreamFromKey(const void*, UINT32, IDWriteFontFileStream** stream) override   { *stream = m_Stream; m_Stream->AddRef(); return S_OK; }
        HRESULT STDMETHODCALLTYPE   QueryInterface(REFIID riid, void** ppv) override                                    { if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteFontFileLoader)) { *ppv = this; return S_OK; } return E_NOINTERFACE; }
        ULONG STDMETHODCALLTYPE     AddRef() override                                                                   { return ++m_RefCount; }
        ULONG STDMETHODCALLTYPE     Release() override                                                                  { ULONG count = --m_RefCount; if (count == 0) { Free(g_Context->FontAlloc, this); return 0; } return count; }

    private:
        IDWriteFontFileStream*      m_Stream;
        ULONG                       m_RefCount = 1;
    };

    static FontHandle LoadWoffFont(Span<const uint8> rawData)
    {
        HAX_ASSERT(g_Context != nullptr);
        IDWriteFactory5* factory = g_Context->DWriteFactory;

        DWRITE_CONTAINER_TYPE containerType = factory->AnalyzeContainerType(rawData.Data(), (UINT32)rawData.Size());
        ComPtr<IDWriteFontFile> pFontFile = nullptr;

        HAX_ASSERT(containerType == DWRITE_CONTAINER_TYPE_WOFF || containerType == DWRITE_CONTAINER_TYPE_WOFF2);
        
        ComPtr<IDWriteFontFileStream> unpackedStream = nullptr;
        HRESULT res = factory->UnpackFontFile(containerType, rawData.Data(), (UINT32)rawData.Size(), &unpackedStream);
        HAX_ASSERT(SUCCEEDED(res));

        WoffLoader* loader = New<WoffLoader>(g_Context->FontAlloc, unpackedStream.Get());
        res = factory->RegisterFontFileLoader(loader);
        HAX_ASSERT(SUCCEEDED(res));

        ComPtr<IDWriteFontFile> fontFile = nullptr;
        res = factory->CreateCustomFontFileReference(loader, sizeof(void*), loader, &fontFile);
        HAX_ASSERT(SUCCEEDED(res));
        factory->UnregisterFontFileLoader(loader);

        IDWriteFontFace3* pFontFace = nullptr;
        IDWriteFontFile* files[] = {fontFile.Get()};
        res = factory->CreateFontFace(DWRITE_FONT_FACE_TYPE_TRUETYPE, 1, files, 0, DWRITE_FONT_SIMULATIONS_NONE, (IDWriteFontFace**)&pFontFace);
        HAX_ASSERT(SUCCEEDED(res));

        DWRITE_FONT_METRICS metrics;
        pFontFace->GetMetrics(&metrics);
        const float invEm = 1.0f / (float)metrics.designUnitsPerEm;

        Font* newFont = New<Font>(g_Context->FontAlloc);
        newFont->FontFace = pFontFace;
        newFont->Ascent = metrics.ascent * invEm;
        newFont->Descent = metrics.descent * invEm;
        newFont->CapHeight = metrics.capHeight * invEm;
        newFont->LineHeight = (metrics.ascent + metrics.descent + metrics.lineGap) * invEm;
        newFont->DesignUnitsPerEm =  (float)metrics.designUnitsPerEm;
        newFont->WoffLoader = loader;

        g_Context->Fonts.PushBack(newFont);
        return (FontHandle)(g_Context->Fonts.Size() - 1);
    }

    FontHandle LoadSystemFont(const char16* fontFamilyName, FontWeight weight, bool italic)
    {
        IDWriteFactory5* factory = g_Context->DWriteFactory;

        IDWriteFontCollection* pCollection = nullptr;
        HRESULT res = factory->GetSystemFontCollection(&pCollection);
        HAX_ASSERT(SUCCEEDED(res));

        uint32 index = 0;
        BOOL exists = 0;
        pCollection->FindFamilyName(fontFamilyName, &index, &exists);
        HAX_ASSERT(exists);

        IDWriteFontFamily* pFamily = nullptr;
        pCollection->GetFontFamily(index, &pFamily);

        IDWriteFont* pFont = nullptr;
        pFamily->GetFirstMatchingFont
        (
            (DWRITE_FONT_WEIGHT)weight,
            DWRITE_FONT_STRETCH_NORMAL,
            italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
            &pFont
        );

        IDWriteFontFace* pFontFace = nullptr;
        pFont->CreateFontFace(&pFontFace);

        DWRITE_FONT_METRICS metrics;
        pFontFace->GetMetrics(&metrics);
        const float invEm = 1.0f / (float)metrics.designUnitsPerEm;

        Font* newFont = New<Font>(g_Context->FontAlloc);
        newFont->FontFace = pFontFace;
        newFont->Ascent = (float)metrics.ascent * invEm;
        newFont->Descent = (float)metrics.descent * invEm;
        newFont->LineHeight = (float)(metrics.ascent + metrics.descent + metrics.lineGap) * invEm;

        pFont->Release();
        pFamily->Release();
        pCollection->Release();

        g_Context->Fonts.PushBack(newFont);
        return (FontHandle)(g_Context->Fonts.Size() - 1);
    }

    void UnloadFont(FontHandle hFont)
    {
        HAX_ASSERT(g_Context != nullptr);

        if (Font*& font = g_Context->Fonts[(size_t)hFont])
        {
            font->Glyphs.ClearFree();
            font->FontFace->Release();
            if (font->WoffLoader) font->WoffLoader->Release();
            Delete(g_Context->FontAlloc, font);
            font = nullptr;
        }
    }

    static float GetKerning(Font& font, char16 sym1, char16 sym2)
    {
        float* kerning = font.Kernings.Get({sym1, sym2});
        if (kerning != nullptr)
            return *kerning;

        IDWriteFontFace1* face1 = nullptr;
        font.FontFace->QueryInterface(__uuidof(IDWriteFontFace1), (void**)&face1);

        uint16 glyphIndices[2];
        uint32 codePoints[2] = {(uint32)sym1, (uint32)sym2};
        font.FontFace->GetGlyphIndices(codePoints, 2, glyphIndices);

        int adjustment = 0;
        face1->GetKerningPairAdjustments(1, glyphIndices, &adjustment);

        face1->Release();

        float k = (float)adjustment * (1.f / font.DesignUnitsPerEm);
        font.Kernings.Insert({sym1, sym2}, k);
        return k;
    }

    class SimpleTextSource : public IDWriteTextAnalysisSource {
        const wchar_t* text;
        UINT32 length;
    public:
        SimpleTextSource(const wchar_t* t, UINT32 len) : text(t), length(len) {}

        STDMETHODIMP GetTextAtPosition(UINT32 pos, const wchar_t** textString, UINT32* textLength) override {
            if (pos >= length) { *textString = nullptr; *textLength = 0; }
            else { *textString = text + pos; *textLength = length - pos; }
            return S_OK;
        }
        STDMETHODIMP GetTextBeforePosition(UINT32 pos, const wchar_t** textString, UINT32* textLength) override {
            *textString = nullptr; *textLength = 0; return S_OK;
        }
        DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override { 
            return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT; 
        }
        STDMETHODIMP GetLocaleName(UINT32 pos, UINT32* textLength, const wchar_t** localeName) override {
            *textLength = length - pos; *localeName = L"en-US"; return S_OK;
        }
        STDMETHODIMP GetNumberSubstitution(UINT32 pos, UINT32* textLength, IDWriteNumberSubstitution** numSub) override {
            *textLength = length - pos; *numSub = nullptr; return S_OK;
        }
        // Стандартный Boilerplate для IUnknown
        STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
            if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteTextAnalysisSource)) {
                *ppv = this; return S_OK;
            }
            *ppv = nullptr; return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
        ULONG STDMETHODCALLTYPE Release() override {
            return 1;
        }
    };

    static Glyph& FindOrLoadGlyph(Font& font, uint32 sym, uint32 size)
    {
        Glyph& glyph = font.Glyphs.FindOrAdd({sym, size});
        if (glyph.Baked) return glyph;

        IDWriteFontFace* face = font.FontFace;
        uint32 codePoint = sym;
        uint16 glyphIndex = 0;
        IDWriteFontFace* fallbackFace = nullptr;

        // Конвертируем UTF-32 (sym) в UTF-16 суррогатную пару для DirectWrite
        wchar_t text[2];
        UINT32 textLength = 0;
        if (sym <= 0xFFFF) {
            text[0] = (wchar_t)sym;
            textLength = 1;
            // Проверяем индекс в основном шрифте (работает только для BMP)
            face->GetGlyphIndices(&codePoint, 1, &glyphIndex);
        } else {
            text[0] = static_cast<wchar_t>(0xD800 + ((sym - 0x10000) >> 10));
            text[1] = static_cast<wchar_t>(0xDC00 + ((sym - 0x10000) & 0x3FF));
            textLength = 2;
            // Для суррогатных пар GetGlyphIndices от единого codePoint вернет 0
            glyphIndex = 0; 
        }

        // 2. Если символ не найден (glyphIndex == 0), ищем fallback
        if (glyphIndex == 0)
        {
            IDWriteFactory2* factory2 = nullptr;
            if (SUCCEEDED(g_Context->DWriteFactory->QueryInterface(__uuidof(IDWriteFactory2), (void**)&factory2)))
            {
                IDWriteFontFallback* fontFallback = nullptr;
                if (SUCCEEDED(factory2->GetSystemFontFallback(&fontFallback)))
                {
                    SimpleTextSource textSource = SimpleTextSource(text, textLength);
                    UINT32 mappedLength = 0;
                    IDWriteFont* mappedFont = nullptr;
                    FLOAT scale = 1.0f;

                    HRESULT hr = fontFallback->MapCharacters(
                        &textSource,
                        0, textLength,
                        nullptr,
                        L"Segoe UI",
                        DWRITE_FONT_WEIGHT_NORMAL,
                        DWRITE_FONT_STYLE_NORMAL,
                        DWRITE_FONT_STRETCH_NORMAL,
                        &mappedLength,
                        &mappedFont,
                        &scale
                    );

                    if (SUCCEEDED(hr) && mappedFont != nullptr)
                    {
                        if (SUCCEEDED(mappedFont->CreateFontFace(&fallbackFace)))
                        {
                            face = fallbackFace;
                            size = (uint32)((float)size * scale);

                            // Получаем правильный индекс из fallback-шрифта
                            if (sym <= 0xFFFF) {
                                face->GetGlyphIndices(&codePoint, 1, &glyphIndex);
                            } else {
                                // Для суррогатных пар используем GetGlyphIndicesW или конвертацию
                                UINT32 cp[2] = { (UINT32)text[0], (UINT32)text[1] };
                                // DirectWrite ожидает массив кодовых точек UTF-32, 
                                // но для суррогатных пар GetGlyphIndices принимает исходный 32-битный sym!
                                face->GetGlyphIndices(&sym, 1, &glyphIndex);
                            }
                        }
                        mappedFont->Release();
                    }
                    textSource.Release();
                    fontFallback->Release();
                }
                factory2->Release();
            }
        }

        DWRITE_GLYPH_RUN run{};
        run.fontFace = face;
        run.fontEmSize = (float)size;
        run.glyphCount = 1;
        run.glyphIndices = &glyphIndex;

        IDWriteGlyphRunAnalysis* analysis = nullptr;
        IDWriteFactory2* factory2 = nullptr;
        g_Context->DWriteFactory->QueryInterface(__uuidof(IDWriteFactory2), (void**)&factory2);

        factory2->CreateGlyphRunAnalysis
        (
            &run,
            nullptr,
            DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, 
            DWRITE_MEASURING_MODE_GDI_CLASSIC,
            DWRITE_GRID_FIT_MODE_ENABLED,
            DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,
            0.0f, 0.0f,
            &analysis
        );

        factory2->Release();

        RECT rect;
        analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &rect);

        uint32 w = rect.right - rect.left;
        uint32 h = rect.bottom - rect.top;
        auto& atlas = g_Context->Bitmap;

        if (w > 0 && h > 0)
        {
            if (atlas.CurX + w + 1 >= kBitmapSize) 
            {
                atlas.CurX = 1;
                atlas.CurY += atlas.LineH + 1;
                atlas.LineH = 0;
            }

            uint32 bufferSize = w * h;
            uint8* alphaBuffer = (uint8*)Alloc(g_Context->FontAlloc, bufferSize);
            memset(alphaBuffer, 0, bufferSize);

            analysis->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &rect, alphaBuffer, bufferSize);

            for (uint32 y = 0; y < h; ++y)
                for (uint32 x = 0; x < w; ++x)
                    atlas.Pixels[(atlas.CurY + y) * kBitmapSize + (atlas.CurX + x)] = alphaBuffer[y * w + x];//g_Context->GammaLUT[alphaBuffer[y * w + x]];
            Free(g_Context->FontAlloc, alphaBuffer);

            atlas.DirtyRect.MinX = Min(atlas.DirtyRect.MinX, atlas.CurX);
            atlas.DirtyRect.MinY = Min(atlas.DirtyRect.MinY, atlas.CurY);
            atlas.DirtyRect.MaxX = Max(atlas.DirtyRect.MaxX, atlas.CurX + w);
            atlas.DirtyRect.MaxY = Max(atlas.DirtyRect.MaxY, atlas.CurY + h);
        }

        DWRITE_FONT_METRICS fontMetrics;
        face->GetMetrics(&fontMetrics);
        DWRITE_GLYPH_METRICS glyphMetrics;
        face->GetGdiCompatibleGlyphMetrics
        (
            (float)size, 
            1.0f,
            nullptr,
            true,
            &glyphIndex, 
            1, 
            &glyphMetrics, 
            false
        );

        float scale = (float)size / (float)fontMetrics.designUnitsPerEm;

        glyph.W = (int)w;
        glyph.H = (int)h;
        glyph.Advance = Round((float)glyphMetrics.advanceWidth * scale);
        glyph.OffX = (float)rect.left;
        glyph.OffY = Round((font.Ascent * (float)size)) + (float)rect.top;

        float invSize = 1.0f / (float)kBitmapSize;
        glyph.UV0 = { (atlas.CurX + 0.5f) * invSize, (atlas.CurY + 0.5f) * invSize };
        glyph.UV1 = { (atlas.CurX + w - 0.5f) * invSize, (atlas.CurY + h - 0.5f) * invSize };

        atlas.CurX += w + 1;
        atlas.LineH = Max(atlas.LineH, h);
        glyph.Baked = true;

        analysis->Release();
        return glyph;
    }

    static Glyph& FindOrLoadGlyph(Font& font, uint32 sym, float fSize)
    {
        fSize = Round(fSize);
        return FindOrLoadGlyph(font, sym, (uint32)fSize);
    }

    void BakeGlyphsInRange(FontHandle hFont, char16 from, char16 to, uint32 size)
    {
        HAX_ASSERT(g_Context != nullptr);

        Font& font = *g_Context->Fonts[(size_t)hFont];

        for (char16 sym = from; sym < to; ++sym)
            FindOrLoadGlyph(font, sym, size);
    }

    Texture2D GetFontAtlas()
    {
        return g_Context->Bitmap.Texture;
    }

    static void ConvertImageToBytes(Span<const uint8> rawImage, Vector<uint8>& outPixels, uint32& outW, uint32& outH)
    {
        ComPtr<IWICImagingFactory> pFactory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFactory));
        HAX_ASSERT(SUCCEEDED(hr) && "Failed to create WIC Factory");

        ComPtr<IWICStream> pWICStream;
        hr = pFactory->CreateStream(&pWICStream);
        HAX_ASSERT(SUCCEEDED(hr));

        hr = pWICStream->InitializeFromMemory(const_cast<BYTE*>(rawImage.Data()), (DWORD)rawImage.Size());
        HAX_ASSERT(SUCCEEDED(hr) && "Invalid image data in memory");

        ComPtr<IWICBitmapDecoder> pDecoder;
        hr = pFactory->CreateDecoderFromStream(pWICStream.Get(), NULL, WICDecodeMetadataCacheOnLoad, &pDecoder);
        HAX_ASSERT(SUCCEEDED(hr) && "Failed to decode image");

        ComPtr<IWICBitmapFrameDecode> pFrame;
        hr = pDecoder->GetFrame(0, &pFrame);
        HAX_ASSERT(SUCCEEDED(hr));

        pFrame->GetSize(&outW, &outH);

        // 1. Декодируем в RGBA формат, который требует ваш DirectX 11 бэкенд
        ComPtr<IWICFormatConverter> pConverter;
        hr = pFactory->CreateFormatConverter(&pConverter);
        HAX_ASSERT(SUCCEEDED(hr));

        hr = pConverter->Initialize
        (
            pFrame.Get(),
            GUID_WICPixelFormat32bppRGBA, 
            WICBitmapDitherTypeNone,
            NULL, 0.0f,
            WICBitmapPaletteTypeCustom
        );
        HAX_ASSERT(SUCCEEDED(hr));

        // 2. Исправляем ВЕРТИКАЛЬНЫЙ ПЕРЕВОРОТ
        // Принудительно разворачиваем PNG сверху вниз, чтобы он совпал с UV-координатами вашего UI
        ComPtr<IWICBitmapFlipRotator> pFlipRotator;
        hr = pFactory->CreateBitmapFlipRotator(&pFlipRotator);
        HAX_ASSERT(SUCCEEDED(hr));

        hr = pFlipRotator->Initialize(pConverter.Get(), WICBitmapTransformFlipVertical);
        HAX_ASSERT(SUCCEEDED(hr));

        // Выгружаем пиксели в выходной вектор
        outPixels.Resize(outW * outH * 4);
        hr = pFlipRotator->CopyPixels(NULL, outW * 4, (UINT)outPixels.Size(), outPixels.Data());
        HAX_ASSERT(SUCCEEDED(hr));

        // 3. Исправляем ВЫЦВЕТАНИЕ (Программная sRGB гамма-коррекция)
        // Так как ваш бэкенд использует R8G8B8A8_UNorm (линейный), цвета PNG выглядят разбеленными.
        // Применяем стандартную формулу перевода sRGB в линейное пространство для каждого пикселя.
        uint8* pixels = outPixels.Data();
        size_t totalBytes = outPixels.Size();

        for (size_t i = 0; i < totalBytes; i += 4) {
            // Мы берем каналы R, G, B (альфа-канал i + 3 не трогаем)
            for (int c = 0; c < 3; ++c) {
                float srgbValue = pixels[i + c] / 255.0f;
                float linearValue;

                // Точная формула аппроксимации гаммы sRGB ( pow(val, 2.2) )
                if (srgbValue <= 0.04045f) {
                    linearValue = srgbValue / 12.92f;
                } else {
                    linearValue = powf((srgbValue + 0.055f) / 1.055f, 2.4f);
                }

                // Записываем обратно скорректированное сочное значение
                pixels[i + c] = static_cast<uint8>(linearValue * 255.0f + 0.5f);
            }
        }
    }

    static void ConvertIconToBytes(HICON hIcon, Vector<uint8>& outPixels, uint32& outW, uint32& outH)
    {
        HAX_ASSERT(hIcon != nullptr && "Invalid HICON handle passed");

        ComPtr<IWICImagingFactory> pFactory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pFactory));
        HAX_ASSERT(SUCCEEDED(hr) && "Failed to create WIC Factory");

        ComPtr<IWICBitmap> pWICBitmap;
        hr = pFactory->CreateBitmapFromHICON(hIcon, &pWICBitmap);
        HAX_ASSERT(SUCCEEDED(hr) && "Failed to create WIC Bitmap from HICON");

        hr = pWICBitmap->GetSize(&outW, &outH);
        HAX_ASSERT(SUCCEEDED(hr));

        ComPtr<IWICFormatConverter> pConverter;
        hr = pFactory->CreateFormatConverter(&pConverter);
        HAX_ASSERT(SUCCEEDED(hr));

        hr = pConverter->Initialize
        (
            pWICBitmap.Get(),
            GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone,
            NULL, 0.0f,
            WICBitmapPaletteTypeCustom
        );
        HAX_ASSERT(SUCCEEDED(hr) && "Format conversion failed");

        outPixels.Resize(outW * outH * 4);
        hr = pConverter->CopyPixels(NULL, outW * 4, (UINT)outPixels.Size(), outPixels.Data());
        HAX_ASSERT(SUCCEEDED(hr) && "Failed to copy pixels from WIC");
    }

    TextureHandle LoadImageFromMemory(Span<const uint8> data)
    {
        HAX_ASSERT(g_Context != nullptr);

        uint32 w, h;
        Vector<uint8> pixels;
        ConvertImageToBytes(data, pixels, w, h);

        return LoadImageFromPixels(pixels, w, h);
    }

    TextureHandle LoadImageFromPixels(Span<const uint8> pixels, uint32 w, uint32 h)
    {
        Texture2D texture = g_Context->Backend->CreateTexture(TextureFormat::R8G8B8A8_UNorm, pixels.Data(), w, h, 1);
        g_Context->Textures.PushBack(texture);

        return (TextureHandle)(g_Context->Textures.Size() - 1);
    }

    TextureHandle LoadIcon(Handle hIcon) //!
    {
        Vector<uint8> iconPixels;
        uint32 width = 0, height = 0;

        ConvertIconToBytes((HICON)hIcon, iconPixels, width, height);
        DestroyIcon((HICON)hIcon);

        return LoadImageFromPixels(iconPixels, width, height);
    }

    Vector2 GetImageSize(TextureHandle hImage)
    {
        HAX_ASSERT(g_Context != nullptr);

        Texture2D texture = g_Context->Textures[(size_t)hImage];
        return {(float)texture.Width, (float)texture.Height};
    }

    void UnloadImage(TextureHandle hImage)
    {
        HAX_ASSERT(g_Context != nullptr);
        g_Context->Backend->DestroyTexture(g_Context->Textures[(size_t)hImage]);
    }

    bool IsKeyDown(uint8 vk)
    {
        return g_Context->KeysData[vk].Down;
    }

    bool IsKeyJustDown(uint8 vk)
    {
        return g_Context->KeysData[vk].DownDuration == 0.f;
    }

    bool IsKeyDownRepeat(uint8 vk, float delay, float interval)
    {
        KeyData& key = g_Context->KeysData[vk];

        if (!key.Down)
            return false;

        if (g_Context->KeysData[vk].DownDuration == 0.f)
            return true;

        if (key.DownDuration <= delay)
            return false;

        float currentRel = key.DownDuration - delay;
        float prevRel = key.DownDurationPrev - delay;

        int currentStep = (int)(currentRel / interval);
        int prevStep = (int)(prevRel / interval);

        return currentStep > prevStep;
    }

    bool IsKeyUp(uint8 vk)
    {
        return !g_Context->KeysData[vk].Down;
    }

    bool IsKeyJustUp(uint8 vk)
    {
        return g_Context->KeysData[vk].DownDurationPrev >= 0.f && !g_Context->KeysData[vk].Down;
    }

    WStringView GetKeyName(uint8 vk)
    {
        return g_KeyToName[vk].CStr();
    }

    const Vector<uint8>& GetJustPressedKeys()
    {
        HAX_ASSERT(g_Context != nullptr);
        return g_Context->KeysPressedThisFrame;
    }

    IStatePool** GetStatePool(size_t typeId)
    {
        return g_Context->StatePools.Get(typeId);
    }

    void AddStatePool(size_t typeId, IStatePool* pool)
    {
        g_Context->StatePools.Insert(typeId, pool);
    }

    Allocator* IterAllocators(void*& iter)
    {
        size_t& idx = (size_t&)iter;

        Allocator* allocators[] = {&g_GlobalAlloc, &g_StateAlloc, &g_Context->FontAlloc, &g_Context->GeneralAlloc};
        return idx < _countof(allocators) ? allocators[idx++] : nullptr;
    }
}

namespace Hax::Gui
{
    LinearColor LinearColor::Brighten(float factor) const
    {
        LinearColor target{1.f, 1.f, 1.f, A};
        return Lerp(*this, target, factor);
    }

    LinearColor LinearColor::Darken(float factor) const
    {
        LinearColor target{0.f, 0.f, 0.f, A};
        return Lerp(*this, target, factor);
    }
}

namespace Hax::Gui
{
    static void GenerateGammaLUT(uint8_t* table, float gamma, float contrast)
    {
        for (int i = 0; i < 256; ++i) 
            table[i] = (uint8)Clamp(255.f * std::pow(((float)i / 255.f), gamma), 0.f, 255.f);
    }

    static Layer* FindLayerById(size_t id)
    {
        for (Layer* layer : g_Context->Layers)
            if (layer->Id == id)
                return layer;

        return nullptr;
    }

    void Initialize(Handle hwnd)
    {        
        HAX_ASSERT(g_Context != nullptr && "Not initialized");
        Context& ctx = *g_Context;

        // Timer
        {
            Timer& timer = ctx.Timer;

            ::QueryPerformanceFrequency((LARGE_INTEGER*)&timer.TicksPerSecond);
            ::QueryPerformanceCounter((LARGE_INTEGER*)&timer.TotalTicksLastFrame);
        }

        // Viewport
        {
            Viewport& viewport = ctx.Viewport;
            viewport.Hwnd = hwnd;
            UpdateViewportBounds(viewport);
            UpdateViewportScale(viewport);
            viewport.Minimized = ::IsIconic((HWND)hwnd) == TRUE;
        }

        // Mouse
        {
            Mouse& mouse = ctx.Mouse;
            UpdateMousePos(mouse, ctx.Viewport);
            mouse.DeltaPos = {0.f, 0.f};
        }

        // Layers
        {
            CreateLayer(L"Default", 0);
            ctx.DefaultLayer = ctx.Layers[0];
        }

        {
            ctx.Bitmap.Pixels = (uint8*)Alloc(ctx.FontAlloc, (size_t)kBitmapSize * kBitmapSize);
            memset(ctx.Bitmap.Pixels, 0, (size_t)kBitmapSize * kBitmapSize);
            ctx.Bitmap.DirtyRect.MinX = ctx.Bitmap.DirtyRect.MinY = (uint32)-1;
        }

        // DirectWrite
        {
            HRESULT res = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5), (IUnknown**)&ctx.DWriteFactory);
            HAX_ASSERT(SUCCEEDED(res));

            {
                IDWriteRenderingParams* params = nullptr;
                res = ctx.DWriteFactory->CreateRenderingParams(&params);
                HAX_ASSERT(SUCCEEDED(res));

                //ctx.Gamma = params->GetGamma();
                //ctx.Contrast = params->GetEnhancedContrast();
                ctx.Gamma = 1.0f;

                GenerateGammaLUT(ctx.GammaLUT, ctx.Gamma, ctx.Contrast);

                params->Release();
            }

            res = ctx.DWriteFactory->CreateInMemoryFontFileLoader(&ctx.DWriteFontFileLoader);
            HAX_ASSERT(SUCCEEDED(res));

            res = ctx.DWriteFactory->RegisterFontFileLoader(ctx.DWriteFontFileLoader);
            HAX_ASSERT(SUCCEEDED(res));
        }

        UpdateKeyNames(::GetKeyboardLayout(0));

        HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        ctx.ShouldCoUninitialize = (hr == S_OK);
    }

    static void UpdateKeyNames(HKL layout)
    {
        g_KeyToName[0] = L"None";

        for (uint32 vk = 1; vk < 256; ++vk)
        {
            wchar_t buffer[64] = { 0 };
            bool nameFound = false;

            if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') || 
                (vk >= VK_OEM_1 && vk <= VK_OEM_8) || vk == VK_OEM_102)
            {
                uint32 scanCode = ::MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, layout);
                BYTE keyboardState[256] = { 0 };
                wchar_t uniBuffer[8] = { 0 };

                ::ToUnicodeEx(VK_SPACE, ::MapVirtualKeyExW(VK_SPACE, MAPVK_VK_TO_VSC, layout), keyboardState, uniBuffer, 8, 0, layout);

                int res = ::ToUnicodeEx(vk, scanCode, keyboardState, uniBuffer, 8, 0, layout);

                if (res > 0)
                {
                    uniBuffer[res] = L'\0';
                    ::CharUpperW(uniBuffer);

                    wsprintf(buffer, L"%s", uniBuffer);
                    nameFound = true;
                }
            }

            if (!nameFound)
            {
                uint32 scanCode = ::MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, layout);
                long lParam = (scanCode << 16);

                if (vk >= VK_PRIOR && vk <= VK_HELP)                        lParam |= (1 << 24);
                if (vk >= VK_LWIN  && vk <= VK_APPS)                        lParam |= (1 << 24);
                if (vk == VK_DIVIDE || vk == VK_RCONTROL || vk == VK_RMENU) lParam |= (1 << 24);

                if (::GetKeyNameTextW(lParam, buffer, 64) < 1)
                {
                    wsprintf(buffer, L"Key%d", vk);
                }
            }

            g_KeyToName[vk].Clear();
            g_KeyToName[vk].Append(buffer);
        }
    }

    InterRes Interact(size_t id, const Rect& bounds)
    {
        HAX_ASSERT(g_Context != nullptr);
        Context& ctx = *g_Context;

        if (id == kInvalidId)
            return InterRes();

        if (id == ctx.Interaction.ThisFrame.ActiveItemId)
            ctx.Interaction.NextFrame.ActiveItemId = id;

        bool isOtherItemActive = ctx.Interaction.ThisFrame.ActiveItemId != kInvalidId && ctx.Interaction.ThisFrame.ActiveItemId != id;
        bool isBoundsHovered = bounds.Contains(ctx.Mouse.Pos) && ctx.CurrentLayer->CurrentClipRect.Contains(ctx.Mouse.Pos);
        if (!isOtherItemActive && isBoundsHovered)
        {
            auto& hoveredItem = ctx.Interaction.NextFrame.HoveredItem;

            if (ctx.CurrentLayer->ZOrder >= hoveredItem.ZOrder)
            {
                hoveredItem.Id = id;
                hoveredItem.ZOrder = ctx.CurrentLayer->ZOrder;
            }
        }

        InterRes res{};
        res.Active = ctx.Interaction.ThisFrame.ActiveItemId == id;
        res.Focused = ctx.Interaction.FocusedItemId == id;
        res.Hovered = ctx.Interaction.ThisFrame.HoveredItem.Id == id;
        res.Pressed = res.Active && res.Hovered;
        res.Clicked = ctx.Interaction.ClickedItemId == id;
        return res;
    }

    int GetHoveredItemZOrder()
    {
        HAX_ASSERT(g_Context != nullptr);
        Context& ctx = *g_Context;
        return ctx.Interaction.ThisFrame.HoveredItem.ZOrder;
    }

    size_t GetHoveredItemId()
    {
        HAX_ASSERT(g_Context != nullptr);
        Context& ctx = *g_Context;
        return ctx.Interaction.ThisFrame.HoveredItem.Id;
    }

    bool IsItemPressedRepeat(size_t id, float delay, float interval)
    {
        HAX_ASSERT(g_Context != nullptr);

        if (!IsItemPressed(id))
            return false;

        float downDur = g_Context->Mouse.DownDuration;

        if (downDur == 0.f)
            return true;

        if (downDur <= delay)
            return false;

        float currentRel = downDur - delay;
        float prevRel = g_Context->Mouse.PrevDownDuration - delay;

        int currentStep = (int)(currentRel / interval);
        int prevStep = (int)(prevRel / interval);

        return currentStep > prevStep;
    }

    static void ProcessWndMsgs(Context& ctx)
    {
        Mouse& mouse = ctx.Mouse;
        Viewport& viewport = ctx.Viewport;

        WndMsg message;
        while (ctx.WndMsgQueue.Read(message))
        {
            uint32 msg = message.Msg;
            uint64 lParam = message.LParam;
            uint64 vk = message.WParam;

            switch (msg)
            {
                /*case WM_MOVE:
                    viewport.AbsPos.X = (float)(short)LOWORD(lParam);
                    viewport.ScreenPos.Y = (float)(short)HIWORD(lParam);
                    break;*/
                case WM_SIZE:
                    if (vk == SIZE_MINIMIZED)
                        viewport.Minimized = true;
                    else
                    {
                        viewport.Minimized = false;
                        viewport.Size.X = (float)(int)LOWORD(lParam);
                        viewport.Size.Y = (float)(int)HIWORD(lParam);
                    }
                    break;
                case WM_INPUTLANGCHANGE :
                    UpdateKeyNames((HKL)lParam);
                    break;
                /*case WM_MOUSEMOVE:
                {
                    Vector2 newPos = Vector2((float)GET_X_LPARAM(message.LParam), (float)GET_Y_LPARAM(message.LParam));
                    mouse.DeltaPos += (newPos - mouse.Pos);
                    mouse.Pos = newPos;
                    break;
                }*/
                case WM_LBUTTONDBLCLK:
                case WM_LBUTTONDOWN:
                    mouse.LmbDown = true;
                    mouse.DownDuration = 0.f;
                    break;
                case WM_POINTERDOWN:
                    if (IS_POINTER_FIRSTBUTTON_WPARAM(vk))
                    {
                        mouse.LmbDown = true;
                        mouse.DownDuration = 0.f;
                    }
                    break;
                case WM_LBUTTONUP:
                    mouse.LmbDown = false;
                    mouse.DownDuration = -1.f;
                    break;
                case WM_POINTERUP:
                {
                    mouse.LmbDown = false;
                    mouse.DownDuration = -1.f;
                    break;
                }
                case WM_MOUSEWHEEL:
                    mouse.DeltaWheel.Y = (float)GET_WHEEL_DELTA_WPARAM(message.WParam) / (float)WHEEL_DELTA;
                    break;
                case WM_MOUSEHWHEEL:
                    mouse.DeltaWheel.X = -(float)GET_WHEEL_DELTA_WPARAM(message.WParam) / (float)WHEEL_DELTA;
                    break;
                case WM_POINTERUPDATE:
                {
                    short wheelDelta = GET_WHEEL_DELTA_WPARAM(vk);
                    if (wheelDelta != 0)
                    {
                        if (vk & 0x00010000) mouse.DeltaWheel.X = -(float)wheelDelta / (float)WHEEL_DELTA;
                        else mouse.DeltaWheel.Y = (float)wheelDelta / (float)WHEEL_DELTA;
                    }
                    break;
                }
                case WM_KEYDOWN:
                case WM_KEYUP:
                case WM_SYSKEYDOWN:
                case WM_SYSKEYUP:
                {
                    const bool isDown = (message.Msg == WM_KEYDOWN || message.Msg == WM_SYSKEYDOWN);
                    if (isDown)
                        ctx.KeysPressedThisFrame.PushBack((uint8)vk);

                    if (vk < 256)
                    {
                        ctx.KeysData[vk].Down = isDown;

                        if (vk == VK_SHIFT)
                        {
                            ctx.KeysData[VK_LSHIFT].Down = (GetKeyState(VK_LSHIFT) & 0x8000) != 0;
                            ctx.KeysData[VK_RSHIFT].Down = (GetKeyState(VK_RSHIFT) & 0x8000) != 0;
                        }
                        else if (vk == VK_CONTROL)
                        {
                            ctx.KeysData[VK_LCONTROL].Down = (GetKeyState(VK_LCONTROL) & 0x8000) != 0;
                            ctx.KeysData[VK_RCONTROL].Down = (GetKeyState(VK_RCONTROL) & 0x8000) != 0;
                        }
                        else if (vk == VK_MENU)
                        {
                            ctx.KeysData[VK_LMENU].Down = (GetKeyState(VK_LMENU) & 0x8000) != 0;
                            ctx.KeysData[VK_RMENU].Down = (GetKeyState(VK_RMENU) & 0x8000) != 0;
                        }
                    }
                    break;
                }
                case WM_CHAR:
                    if (vk >= 32)
                        ctx.CharsPressedThisFrame.PushBack((char16)vk);
            }
        }
    }

    static void ResetLayer(Layer& layer)
    {
        layer.RenderItems.Clear();
        layer.RenderBatches.Clear();
        layer.CurrentLayout.Bounds = Rect();
        layer.CurrentLayout.CursorPos = Vector2();
        layer.CurrentContainer.Bounds = layer.CurrentClipRect = Rect{{}, g_Context->Viewport.Size};
        layer.CurrentRotation = Rotation{.Angle = 0.f, .Sin = 0.f, .Cos = 1.f};
    }

    static void UpdateViewportBounds(Viewport& viewport)
    {
        RECT clientRect{};
        ::GetClientRect((HWND)viewport.Hwnd, &clientRect);

        viewport.Size = Vector2((float)(clientRect.right - clientRect.left), (float)(clientRect.bottom - clientRect.top));

        POINT topLeft{};
        ::ClientToScreen((HWND)viewport.Hwnd, &topLeft);

        viewport.AbsPos = Vector2((float)topLeft.x, (float)topLeft.y);
    }

    static void UpdateMousePos(Mouse& mouse, Viewport& viewport)
    {
        POINT pos{};
        ::GetCursorPos(&pos);
        Vector2 newAbsPos = {(float)pos.x, (float)pos.y};

        mouse.DeltaPos = newAbsPos - mouse.AbsPos;
        mouse.AbsPos = newAbsPos;
        mouse.Pos = newAbsPos - viewport.AbsPos;
    }

    static void UpdateViewportScale(Viewport& viewport)
    {
        HMONITOR handle = ::MonitorFromWindow((HWND)viewport.Hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        if (::GetMonitorInfo(handle, &mi))
        {
            int screenHeight = mi.rcMonitor.bottom - mi.rcMonitor.top;
            viewport.ScaleFactor = screenHeight / kScalingBaseHeight;
        }
        G.ScaleFactor = viewport.ScaleFactor;
    }

    static void UpdateWheelScroll(size_t id, ContainerState& state, float maxHeight, float maxOffset)
    {
        HAX_ASSERT(g_Context != nullptr);
        Context& ctx = *g_Context;

        auto& scroll = state.Scroll;

        if (ctx.Interaction.ThisFrame.HoveredContainer.Id == id && ctx.Mouse.DeltaWheel.Y != 0.f)
        {
            scroll.TargetOffsetY -= ctx.Mouse.DeltaWheel.Y * maxHeight * 0.2f;
            scroll.TargetOffsetY = Max(scroll.TargetOffsetY, 0.f);
            scroll.TargetOffsetY = Min(scroll.TargetOffsetY, maxOffset);
        }

        const float stiffness = 15.0f; 

        float delta = scroll.TargetOffsetY - scroll.Offset.Y;

        if (Abs(delta) < 0.1f)
        {
            scroll.Offset.Y = scroll.TargetOffsetY;
            return;
        }

        scroll.Offset.Y += delta * (1.0f - expf(-stiffness * ctx.Timer.DeltaTime));
    }

    static bool UpdateMouseIcon()
    {
        ::SetCursor((HCURSOR)GetMouseTexture());
        return true;
    }

    static void UpdateKeyboardInputs()
    {
        HAX_ASSERT(g_Context != nullptr);
        Context& ctx = *g_Context;

        for (uint32 vk = 0; vk < 256; ++vk)
        {
            float& downDuration = ctx.KeysData[vk].DownDuration;
            ctx.KeysData[vk].DownDurationPrev = downDuration;
            downDuration = ctx.KeysData[vk].Down ? (downDuration < 0.f ? 0.f : (downDuration + GetDeltaTime())) : -1.f;
        }
    }

    /*void LoadRange(FontHandle hFont, Pair<uint32, uint32> range, size_t fontH)
    {
        for (uint32 i = range.First; i < range.Second; ++i)
            FindOrLoadGlyph(hFont, i, fontH);
    }*/
}