// Sidelight Viewer: a small viewer that shows reference images. Drop them in, then move and resize them with the mouse.
// Win32 + Direct2D (drawing) + WIC (image loading). For Windows 10 or later.
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace {

const wchar_t kTitle[] = L"Sidelight";
const UINT kMaxPixels = 4096;       // longest side after loading, to save memory
const float kMaxDisplay = 16000.f;  // largest size on screen
const wchar_t kClass[] = L"SidelightViewer";
const ULONG_PTR kOpenRequest = 0x52565031;  // marks a file list sent by a second launch
const UINT kOpenQueued = WM_APP;
const UINT kFullscreenCommand = 0x10;  // menu item; the title bar menu needs a multiple of 16 below 0xF000
const UINT kGrayCommand = 0x20;        // menu item
const UINT_PTR kSaveTimer = 2;     // save the layout shortly after a change
const UINT_PTR kSettleTimer = 1;    // redo the high-quality copy once the wheel stops

template <class T>
class Com {
public:
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { reset(); }
    void reset() { if (p_) { p_->Release(); p_ = nullptr; } }
    T** put() { reset(); return &p_; }
    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
private:
    T* p_ = nullptr;
};

struct Image {
    std::wstring path;
    Com<ID2D1Bitmap> full;    // the loaded image
    bool pending = false;     // being restored from the last layout, not loaded yet
    bool missing = false;     // the file could not be read
    bool gray = false;        // shown in grayscale
    Com<ID2D1Bitmap> scaled;  // shrunk to the current size on screen (sharp and fast)
    float aspect = 1.f;       // width / height
    float x = 0, y = 0, w = 0, h = 0;
    // Set when leaving full screen moved the image: where it was, and where it went.
    bool moved = false;
    float fullX = 0, fullY = 0, windowX = 0, windowY = 0;
};

// Which part is grabbed. Edges and corners are bit combinations.
enum Part { None = 0, Left = 1, Right = 2, Top = 4, Bottom = 8, Body = 16, Close = 32 };

struct Hit {
    Image* image = nullptr;
    int part = None;
    bool operator==(const Hit& o) const { return image == o.image && part == o.part; }
};

HWND g_wnd;
float g_ui = 1.f;  // display scale (100% = 1.0)
Com<ID2D1Factory> g_d2d;
Com<IWICImagingFactory> g_wic;
Com<IDWriteFactory> g_dwrite;
Com<ID2D1HwndRenderTarget> g_target;
Com<ID2D1SolidColorBrush> g_brush;

std::vector<std::unique_ptr<Image>> g_images;  // later items are drawn in front
Image* g_selected = nullptr;
Hit g_hover;
Image* g_wheeling = nullptr;  // image being resized with the wheel

bool g_layoutReady = false;  // do not save until restored, or an empty layout would overwrite the last one
std::vector<std::wstring> g_openQueue;

struct {
    bool active = false;
    int part = None;
    POINT start{};
    float x = 0, y = 0, w = 0, h = 0;
} g_drag;

bool g_fullscreen = false;
WINDOWPLACEMENT g_windowed;      // where the window goes back to after full screen
bool g_switchingScreen = false;  // the window passes through other sizes while switching

void redraw() { InvalidateRect(g_wnd, nullptr, FALSE); }

void saveSoon() { SetTimer(g_wnd, kSaveTimer, 500, nullptr); }

std::wstring fileName(const std::wstring& path) { return path.substr(path.find_last_of(L'\\') + 1); }

D2D1_SIZE_F clientSize() {
    RECT r;
    GetClientRect(g_wnd, &r);
    return D2D1::SizeF(float(std::max(1L, r.right)), float(std::max(1L, r.bottom)));
}

// ---- Loading images ---------------------------------------------------------

// Reads the EXIF orientation (1 to 8).
int readOrientation(IWICBitmapFrameDecode* frame) {
    Com<IWICMetadataQueryReader> meta;
    if (FAILED(frame->GetMetadataQueryReader(meta.put()))) return 1;
    int orientation = 1;
    for (const wchar_t* query : {L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}"}) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(meta->GetMetadataByName(query, &v)) && v.vt == VT_UI2) orientation = v.uiVal;
        PropVariantClear(&v);
    }
    return orientation;
}

// Reorders the pixels to match the EXIF orientation.
HRESULT orient(IWICBitmapSource* src, int orientation, IWICBitmap** out) {
    UINT w = 0, h = 0;
    HRESULT hr = src->GetSize(&w, &h);
    if (FAILED(hr)) return hr;
    std::vector<UINT32> from(size_t(w) * h), to(from.size());
    const UINT bytes = UINT(from.size() * 4);  // cannot overflow: the longest side is already limited
    hr = src->CopyPixels(nullptr, w * 4, bytes, reinterpret_cast<BYTE*>(from.data()));
    if (FAILED(hr)) return hr;
    const bool swap = orientation >= 5;  // width and height trade places
    const UINT ow = swap ? h : w, oh = swap ? w : h;
    for (UINT y = 0; y < oh; ++y)
        for (UINT x = 0; x < ow; ++x) {
            UINT sx = swap ? y : x, sy = swap ? x : y;
            if (orientation == 2 || orientation == 3 || orientation == 7 || orientation == 8) sx = w - 1 - sx;
            if (orientation == 3 || orientation == 4 || orientation == 6 || orientation == 7) sy = h - 1 - sy;
            to[size_t(y) * ow + x] = from[size_t(sy) * w + sx];
        }
    return g_wic->CreateBitmapFromMemory(ow, oh, GUID_WICPixelFormat32bppPBGRA, ow * 4, bytes,
                                         reinterpret_cast<BYTE*>(to.data()), out);
}

// Finds an embedded RGB color profile, such as Display P3.
bool findRgbProfile(IWICBitmapFrameDecode* frame, Com<IWICColorContext>& out) {
    UINT count = 0;
    if (FAILED(frame->GetColorContexts(0, nullptr, &count)) || count == 0) return false;
    if (FAILED(g_wic->CreateColorContext(out.put()))) return false;
    IWICColorContext* first = out.get();
    if (FAILED(frame->GetColorContexts(1, &first, &count))) return false;
    WICColorContextType type;
    if (FAILED(out->GetType(&type)) || type != WICColorContextProfile) return false;
    UINT size = 0;
    out->GetProfileBytes(0, nullptr, &size);
    if (size < 128) return false;
    std::vector<BYTE> icc(size);
    if (FAILED(out->GetProfileBytes(size, icc.data(), &size))) return false;
    return memcmp(icc.data() + 16, "RGB ", 4) == 0;
}

HRESULT decode(const std::wstring& path, bool useProfile, IWICBitmap** out) {
    Com<IWICBitmapDecoder> decoder;
    Com<IWICBitmapFrameDecode> frame;
    HRESULT hr = g_wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, decoder.put());
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, frame.put());
    if (FAILED(hr)) return hr;

    Com<IWICFormatConverter> bgra;
    hr = g_wic->CreateFormatConverter(bgra.put());
    if (SUCCEEDED(hr))
        hr = bgra->Initialize(frame.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                              nullptr, 0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) return hr;
    IWICBitmapSource* src = bgra.get();

    Com<IWICColorContext> from, to;
    Com<IWICColorTransform> color;
    if (useProfile) {
        if (!findRgbProfile(frame.get(), from)) return S_FALSE;
        hr = g_wic->CreateColorContext(to.put());
        if (SUCCEEDED(hr)) hr = to->InitializeFromExifColorSpace(1);  // sRGB
        if (SUCCEEDED(hr)) hr = g_wic->CreateColorTransformer(color.put());
        if (SUCCEEDED(hr))
            hr = color->Initialize(src, from.get(), to.get(), GUID_WICPixelFormat32bppBGRA);
        if (FAILED(hr)) return hr;
        src = color.get();
    }

    Com<IWICFormatConverter> premultiplied;
    hr = g_wic->CreateFormatConverter(premultiplied.put());
    if (SUCCEEDED(hr))
        hr = premultiplied->Initialize(src, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                       nullptr, 0, WICBitmapPaletteTypeCustom);
    UINT w = 0, h = 0;
    if (SUCCEEDED(hr)) hr = premultiplied->GetSize(&w, &h);
    if (FAILED(hr)) return hr;
    if (w == 0 || h == 0) return E_FAIL;
    src = premultiplied.get();

    Com<IWICBitmapScaler> scaler;
    if (std::max(w, h) > kMaxPixels) {
        const double k = double(kMaxPixels) / std::max(w, h);
        hr = g_wic->CreateBitmapScaler(scaler.put());
        if (SUCCEEDED(hr))
            hr = scaler->Initialize(src, std::max(1u, UINT(std::lround(w * k))),
                                    std::max(1u, UINT(std::lround(h * k))),
                                    WICBitmapInterpolationModeFant);
        if (FAILED(hr)) return hr;
        src = scaler.get();
    }

    const int orientation = readOrientation(frame.get());
    if (orientation >= 2 && orientation <= 8) return orient(src, orientation, out);
    return g_wic->CreateBitmapFromSource(src, WICBitmapCacheOnLoad, out);
}

bool ensureTarget() {
    if (g_target) return true;
    const D2D1_SIZE_F size = clientSize();
    // All coordinates are real pixels, so the DPI is fixed at 96.
    HRESULT hr = g_d2d->CreateHwndRenderTarget(
        D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), 96, 96),
        D2D1::HwndRenderTargetProperties(g_wnd, D2D1::SizeU(UINT(size.width), UINT(size.height))),
        g_target.put());
    if (SUCCEEDED(hr)) hr = g_target->CreateSolidColorBrush(D2D1::ColorF(0xffffff), g_brush.put());
    if (FAILED(hr)) g_target.reset();
    return SUCCEEDED(hr);
}

// Turns the pixels gray. Works in linear light, so that light and dark look the same as in color.
HRESULT makeGray(IWICBitmap* bitmap) {
    static std::vector<float> linear;
    static std::vector<BYTE> encoded;
    const int steps = 1 << 14;
    if (linear.empty()) {
        for (int n = 0; n < 256; ++n) {
            const float c = n / 255.f;
            linear.push_back(c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f));
        }
        for (int n = 0; n <= steps; ++n) {
            const float c = float(n) / steps;
            const float e = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - 0.055f;
            encoded.push_back(BYTE(std::lround(e * 255)));
        }
    }
    UINT w = 0, h = 0, stride = 0, size = 0;
    BYTE* data = nullptr;
    HRESULT hr = bitmap->GetSize(&w, &h);
    if (FAILED(hr)) return hr;
    const WICRect all = {0, 0, INT(w), INT(h)};
    Com<IWICBitmapLock> lock;
    hr = bitmap->Lock(&all, WICBitmapLockRead | WICBitmapLockWrite, lock.put());
    if (SUCCEEDED(hr)) hr = lock->GetStride(&stride);
    if (SUCCEEDED(hr)) hr = lock->GetDataPointer(&size, &data);
    if (FAILED(hr)) return hr;
    for (UINT y = 0; y < h; ++y) {
        BYTE* p = data + size_t(y) * stride;
        for (UINT x = 0; x < w; ++x, p += 4) {
            const int a = p[3];
            if (a == 0) continue;
            // The colors are multiplied by the alpha, so undo that first.
            const auto light = [&](int c) { return linear[a == 255 ? c : std::min(255, (c * 255 + a / 2) / a)]; };
            const float l = 0.0722f * light(p[0]) + 0.7152f * light(p[1]) + 0.2126f * light(p[2]);
            const int v = encoded[std::min(steps, int(l * steps + 0.5f))];
            p[0] = p[1] = p[2] = BYTE((v * a + 127) / 255);
        }
    }
    return S_OK;
}

bool loadBitmap(Image& image) {
    if (!ensureTarget()) return false;
    Com<IWICBitmap> pixels;
    if (decode(image.path, true, pixels.put()) != S_OK &&
        FAILED(decode(image.path, false, pixels.put())))
        return false;
    if (image.gray && FAILED(makeGray(pixels.get()))) return false;
    if (FAILED(g_target->CreateBitmapFromWicBitmap(pixels.get(), nullptr, image.full.put())))
        return false;
    const D2D1_SIZE_U s = image.full->GetPixelSize();
    image.aspect = float(s.width) / float(s.height);
    return true;
}

// ---- Drawing ----------------------------------------------------------------

void drawFull(ID2D1RenderTarget* rt, const Image& image, const D2D1_RECT_F& rect, bool best) {
    Com<ID2D1DeviceContext> dc;
    if (best && SUCCEEDED(rt->QueryInterface(IID_ID2D1DeviceContext, (void**)dc.put())))
        dc->DrawBitmap(image.full.get(), &rect, 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    else
        rt->DrawBitmap(image.full.get(), rect, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

void makeScaled(Image& image) {
    const D2D1_SIZE_U want = D2D1::SizeU(std::max(1u, UINT(std::lround(image.w))),
                                         std::max(1u, UINT(std::lround(image.h))));
    if (image.scaled) {
        const D2D1_SIZE_U have = image.scaled->GetPixelSize();
        if (have.width == want.width && have.height == want.height) return;
        image.scaled.reset();
    }
    const D2D1_SIZE_U full = image.full->GetPixelSize();
    if (want.width >= full.width || want.height >= full.height) return;  // use the loaded image when enlarging
    Com<ID2D1BitmapRenderTarget> rt;
    const D2D1_SIZE_F size = D2D1::SizeF(float(want.width), float(want.height));
    if (FAILED(g_target->CreateCompatibleRenderTarget(&size, &want, nullptr,
                                                      D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, rt.put())))
        return;
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0.f));
    drawFull(rt.get(), image, D2D1::RectF(0, 0, size.width, size.height), true);
    if (SUCCEEDED(rt->EndDraw())) rt->GetBitmap(image.scaled.put());
}

void fill(const D2D1_RECT_F& r, UINT32 rgb, float alpha = 1.f) {
    g_brush->SetColor(D2D1::ColorF(rgb, alpha));
    g_target->FillRectangle(r, g_brush.get());
}

D2D1_RECT_F closeRect(const Image& i) {
    const float size = 24 * g_ui, inset = 12 * g_ui;
    return D2D1::RectF(i.x + i.w - inset - size, i.y + inset, i.x + i.w - inset, i.y + inset + size);
}

bool hasCloseButton(const Image& i) { return std::min(i.w, i.h) >= 64 * g_ui; }

void drawControls(const Image& i, bool active) {
    const D2D1_RECT_F r = D2D1::RectF(std::round(i.x), std::round(i.y),
                                      std::round(i.x) + i.w, std::round(i.y) + i.h);
    const UINT32 accent = active ? 0x3d9bff : 0x9ccbff;
    g_brush->SetColor(D2D1::ColorF(accent));
    g_target->DrawRectangle(r, g_brush.get(), 2 * g_ui);
    const float s = 6 * g_ui;
    for (float cx : {r.left, r.right})
        for (float cy : {r.top, r.bottom}) {
            fill(D2D1::RectF(cx - s, cy - s, cx + s, cy + s), accent);
            const float t = s - 2 * g_ui;
            fill(D2D1::RectF(cx - t, cy - t, cx + t, cy + t), 0xffffff);
        }
    if (g_drag.active || g_hover.image != &i || !hasCloseButton(i)) return;
    const D2D1_RECT_F c = closeRect(i);
    fill(c, g_hover.part == Close ? 0xd93636 : 0x202020, g_hover.part == Close ? 1.f : 0.75f);
    const float m = 7 * g_ui;
    g_brush->SetColor(D2D1::ColorF(0xffffff));
    g_target->DrawLine({c.left + m, c.top + m}, {c.right - m, c.bottom - m}, g_brush.get(), 2 * g_ui);
    g_target->DrawLine({c.right - m, c.top + m}, {c.left + m, c.bottom - m}, g_brush.get(), 2 * g_ui);
}

void drawText(const std::wstring& text, float size, const D2D1_RECT_F& rect) {
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"en-us";
    GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
    Com<IDWriteTextFormat> format;
    if (FAILED(g_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                          size * g_ui, locale, format.put())))
        return;
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    g_brush->SetColor(D2D1::ColorF(0xb8b8b8));
    g_target->DrawText(text.c_str(), UINT32(text.size()), format.get(), rect, g_brush.get(),
                       D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void paint() {
    if (!ensureTarget()) return;
    const Image* resizing = g_drag.active && g_drag.part != Body ? g_selected : g_wheeling;
    for (auto& i : g_images) {
        // If the drawing device was lost, load the image from its file again.
        if (!i->full && !i->missing && !i->pending) i->missing = !loadBitmap(*i);
        if (i->full && i.get() != resizing) makeScaled(*i);
    }
    g_target->BeginDraw();
    g_target->Clear(D2D1::ColorF(0x2b2b2b));
    if (g_images.empty()) {
        const D2D1_SIZE_F size = clientSize();
        drawText(L"Drop images here", 20, D2D1::RectF(0, 0, size.width, size.height));
    }
    for (auto& i : g_images) {
        const float x = std::round(i->x), y = std::round(i->y);
        if (!i->full) {
            const D2D1_RECT_F box = D2D1::RectF(x, y, x + i->w, y + i->h);
            fill(box, 0x404040);
            if (i->missing) drawText(L"Can't open file\n" + fileName(i->path), 14, box);
        } else if (i->scaled && i.get() != resizing) {
            const D2D1_SIZE_F s = i->scaled->GetSize();
            g_target->DrawBitmap(i->scaled.get(), D2D1::RectF(x, y, x + s.width, y + s.height), 1.f,
                                 D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        } else {
            drawFull(g_target.get(), *i, D2D1::RectF(x, y, x + i->w, y + i->h), false);
        }
    }
    if (g_hover.image && g_hover.image != g_selected && !g_drag.active) drawControls(*g_hover.image, false);
    if (g_selected) drawControls(*g_selected, true);
    if (g_target->EndDraw() == HRESULT(D2DERR_RECREATE_TARGET)) {
        for (auto& i : g_images) {
            i->full.reset();
            i->scaled.reset();
            i->missing = false;
        }
        g_brush.reset();
        g_target.reset();
        redraw();
    }
}

// ---- Placing and moving -----------------------------------------------------

float minSide() { return 40 * g_ui; }

// Keeps part of the image inside the window so that it can always be grabbed.
void keepReachable(Image& i) {
    const D2D1_SIZE_F s = clientSize();
    const float mx = std::min(48 * g_ui, i.w), my = std::min(48 * g_ui, i.h);
    i.x = std::max(mx - i.w, std::min(i.x, s.width - mx));
    i.y = std::max(my - i.h, std::min(i.y, s.height - my));
}

// Sets the width and keeps the aspect ratio, within the size limits.
void setWidth(Image& i, float w) {
    const float lo = minSide() * std::max(1.f, i.aspect);
    const float hi = std::max(lo, kMaxDisplay * std::min(1.f, i.aspect));
    i.w = std::max(lo, std::min(w, hi));
    i.h = i.w / i.aspect;
}

void fitInto(Image& i, float x, float y, float w, float h) {
    setWidth(i, std::min({w, h * i.aspect, float(i.full->GetPixelSize().width)}));
    i.x = x + (w - i.w) / 2;
    i.y = y + (h - i.h) / 2;
}

void select(Image* image) {
    g_selected = image;
    for (size_t n = 0; n < g_images.size(); ++n)
        if (g_images[n].get() == image) {
            std::rotate(g_images.begin() + n, g_images.begin() + n + 1, g_images.end());
            break;
        }
}

void removeImage(Image* image) {
    if (g_selected == image) g_selected = nullptr;
    if (g_hover.image == image) g_hover = Hit();
    if (g_wheeling == image) g_wheeling = nullptr;
    g_images.erase(std::remove_if(g_images.begin(), g_images.end(),
                                  [&](const std::unique_ptr<Image>& i) { return i.get() == image; }),
                   g_images.end());
    saveSoon();
    redraw();
}

Hit hitTest(float px, float py) {
    const float out = 8 * g_ui;
    for (auto it = g_images.rbegin(); it != g_images.rend(); ++it) {
        Image& i = **it;
        if (px < i.x - out || px > i.x + i.w + out || py < i.y - out || py > i.y + i.h + out) continue;
        const float corner = std::min(16 * g_ui, std::min(i.w, i.h) / 4);
        const float edge = std::min(6 * g_ui, std::min(i.w, i.h) / 4);
        const bool l = px < i.x + corner, r = px > i.x + i.w - corner;
        const bool t = py < i.y + corner, b = py > i.y + i.h - corner;
        Hit hit;
        hit.image = &i;
        if ((l || r) && (t || b)) {
            hit.part = (l ? Left : Right) | (t ? Top : Bottom);
            return hit;
        }
        if (hasCloseButton(i)) {
            const D2D1_RECT_F c = closeRect(i);
            if (px >= c.left && px <= c.right && py >= c.top && py <= c.bottom) {
                hit.part = Close;
                return hit;
            }
        }
        if (px < i.x + edge) hit.part = Left;
        else if (px > i.x + i.w - edge) hit.part = Right;
        else if (py < i.y + edge) hit.part = Top;
        else if (py > i.y + i.h - edge) hit.part = Bottom;
        else hit.part = Body;
        return hit;
    }
    return Hit();
}

void setCursorFor(int part) {
    LPCWSTR id = IDC_ARROW;
    switch (part) {
        case Body: id = IDC_SIZEALL; break;
        case Close: id = IDC_HAND; break;
        case Left: case Right: id = IDC_SIZEWE; break;
        case Top: case Bottom: id = IDC_SIZENS; break;
        case Left | Top: case Right | Bottom: id = IDC_SIZENWSE; break;
        case Right | Top: case Left | Bottom: id = IDC_SIZENESW; break;
    }
    SetCursor(LoadCursorW(nullptr, id));
}

const wchar_t* fullscreenLabel() { return g_fullscreen ? L"Exit full screen\tEsc" : L"Full screen\tF11"; }

// Adds the full screen item to the menu shown by right-clicking the title bar, above the line before Close.
void extendTitleBarMenu() {
    const HMENU menu = GetSystemMenu(g_wnd, FALSE);
    InsertMenuW(menu, UINT(std::max(0, GetMenuItemCount(menu) - 2)), MF_BYPOSITION | MF_STRING,
                kFullscreenCommand, fullscreenLabel());
}

void fillMonitor() {
    MONITORINFO m = {};
    m.cbSize = sizeof m;
    if (!GetMonitorInfoW(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTONEAREST), &m)) return;
    const RECT& r = m.rcMonitor;
    SetWindowPos(g_wnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
}

// Covers the whole monitor, taskbar included, or goes back to the window as it was before.
void setFullscreen(bool on) {
    if (on == g_fullscreen) return;
    // WS_MAXIMIZE has to go too, or the taskbar can stay in front.
    const LONG_PTR frame = WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX;
    const LONG_PTR style = GetWindowLongPtrW(g_wnd, GWL_STYLE);
    g_switchingScreen = true;
    if (on) {
        g_windowed.length = sizeof g_windowed;
        GetWindowPlacement(g_wnd, &g_windowed);
        g_fullscreen = true;
        SetWindowLongPtrW(g_wnd, GWL_STYLE, style & ~(frame | WS_MAXIMIZE));
        fillMonitor();
    } else {
        g_fullscreen = false;
        SetWindowLongPtrW(g_wnd, GWL_STYLE, style | frame);
        SetWindowPlacement(g_wnd, &g_windowed);
        SetWindowPos(g_wnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    g_switchingScreen = false;
    ModifyMenuW(GetSystemMenu(g_wnd, FALSE), kFullscreenCommand, MF_BYCOMMAND | MF_STRING,
                kFullscreenCommand, fullscreenLabel());
    for (auto& i : g_images) {
        // Undo the move from last time, unless the image was moved again since.
        if (on && i->moved && i->x == i->windowX && i->y == i->windowY) {
            i->x = i->fullX;
            i->y = i->fullY;
        }
        const float x = i->x, y = i->y;
        keepReachable(*i);
        i->moved = !on && (i->x != x || i->y != y);
        if (!i->moved) continue;
        i->fullX = x;
        i->fullY = y;
        i->windowX = i->x;
        i->windowY = i->y;
    }
    saveSoon();
    redraw();
}

// Switches one image between grayscale and color. Only the display changes, never the file.
void setGray(Image& i, bool gray) {
    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    i.gray = gray;
    const bool loaded = loadBitmap(i);
    setCursorFor(None);
    if (!loaded) {  // the file was moved or deleted, so keep showing it as it was
        i.gray = !gray;
        MessageBoxW(g_wnd, (L"Can't open this file:\n\n" + fileName(i.path)).c_str(), kTitle,
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    i.scaled.reset();
    setWidth(i, i.w);  // the file may have changed, so use its current aspect ratio
    keepReachable(i);
    saveSoon();
    redraw();
}

// The menu inside the window. In full screen there is no title bar to right-click.
void showMenu(POINT p) {
    Image* image = hitTest(float(p.x), float(p.y)).image;
    const HMENU menu = CreatePopupMenu();
    if (!menu) return;
    if (image && image->full) {
        AppendMenuW(menu, MF_STRING, kGrayCommand, image->gray ? L"Show in color" : L"Show in grayscale");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(menu, MF_STRING, kFullscreenCommand, fullscreenLabel());
    ClientToScreen(g_wnd, &p);
    const BOOL chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, g_wnd, nullptr);
    DestroyMenu(menu);
    if (chosen == BOOL(kFullscreenCommand)) setFullscreen(!g_fullscreen);
    if (chosen == BOOL(kGrayCommand)) setGray(*image, !image->gray);
}

void dragTo(POINT p) {
    Image& i = *g_selected;
    const float dx = float(p.x - g_drag.start.x), dy = float(p.y - g_drag.start.y);
    if (g_drag.part == Body) {
        i.x = g_drag.x + dx;
        i.y = g_drag.y + dy;
    } else {
        // The opposite corner or edge stays in place, and the aspect ratio is kept.
        const float gx = g_drag.part & Right ? dx : g_drag.part & Left ? -dx : 0;
        const float gy = g_drag.part & Bottom ? dy : g_drag.part & Top ? -dy : 0;
        const bool horizontal = g_drag.part & (Left | Right), vertical = g_drag.part & (Top | Bottom);
        float grow = horizontal ? gx : gy * i.aspect;
        // For a corner, use the movement along the diagonal so that it follows the mouse.
        if (horizontal && vertical)
            grow = (gx * g_drag.w + gy * g_drag.h) * g_drag.w / (g_drag.w * g_drag.w + g_drag.h * g_drag.h);
        setWidth(i, g_drag.w + grow);
        i.x = g_drag.part & Left ? g_drag.x + g_drag.w - i.w
              : g_drag.part & Right ? g_drag.x : g_drag.x + (g_drag.w - i.w) / 2;
        i.y = g_drag.part & Top ? g_drag.y + g_drag.h - i.h
              : g_drag.part & Bottom ? g_drag.y : g_drag.y + (g_drag.h - i.h) / 2;
    }
    keepReachable(i);
    redraw();
}

void beginLoading() {
    SetForegroundWindow(g_wnd);
    ReleaseCapture();
    SetCursor(LoadCursorW(nullptr, IDC_WAIT));
}

void addImage(std::unique_ptr<Image> image) {
    keepReachable(*image);
    g_images.push_back(std::move(image));
    redraw();
    UpdateWindow(g_wnd);  // show each image as soon as it is loaded
}

void finishLoading(Image* selected, const std::vector<std::wstring>& failed) {
    g_hover = Hit();
    select(selected);
    setCursorFor(None);
    saveSoon();
    redraw();
    if (failed.empty()) return;
    std::wstring text = L"Can't open these files:\n";
    for (const std::wstring& path : failed) text += L"\n" + fileName(path);
    MessageBoxW(g_wnd, text.c_str(), kTitle, MB_OK | MB_ICONINFORMATION);
}

void onDrop(HDROP drop) {
    POINT at;
    DragQueryPoint(drop, &at);
    std::vector<std::wstring> paths(DragQueryFileW(drop, 0xffffffff, nullptr, 0));
    for (UINT n = 0; n < paths.size(); ++n) {
        paths[n].resize(DragQueryFileW(drop, n, nullptr, 0));
        DragQueryFileW(drop, n, &paths[n][0], UINT(paths[n].size()) + 1);
    }
    DragFinish(drop);
    if (paths.empty()) return;
    beginLoading();

    // Area to fill: the whole window for many files on an empty window, otherwise around the drop point.
    const D2D1_SIZE_F s = clientSize();
    const float part = paths.size() == 1 ? 0.45f : g_images.empty() ? 1.f : 0.6f;
    const float aw = s.width * part, ah = s.height * part;
    const float ax = std::max(0.f, std::min(at.x - aw / 2, s.width - aw));
    const float ay = std::max(0.f, std::min(at.y - ah / 2, s.height - ah));
    const int count = int(paths.size());
    const int cols = std::max(1, std::min(count, int(std::ceil(std::sqrt(count * aw / ah)))));
    const int rows = (count + cols - 1) / cols;
    const float cw = aw / cols, ch = ah / rows, gap = count == 1 ? 0.f : 8 * g_ui;

    std::vector<std::wstring> failed;
    int placed = 0;
    for (const std::wstring& path : paths) {
        auto image = std::make_unique<Image>();
        image->path = path;
        if (!loadBitmap(*image)) {
            failed.push_back(path);
            continue;
        }
        fitInto(*image, ax + (placed % cols) * cw + gap, ay + (placed / cols) * ch + gap,
                std::max(1.f, cw - gap * 2), std::max(1.f, ch - gap * 2));
        addImage(std::move(image));
        ++placed;
    }
    finishLoading(placed == 1 ? g_images.back().get() : nullptr, failed);
}

// Finds a place that overlaps other images as little as possible, near the center.
void placeInFreeSpace(Image& i) {
    const D2D1_SIZE_F s = clientSize();
    fitInto(i, 0, 0, s.width * 0.45f, s.height * 0.45f);
    const int steps = 24;
    const float rx = std::max(0.f, s.width - i.w), ry = std::max(0.f, s.height - i.h);
    float best = -1, bx = 0, by = 0;
    for (int n = 0; n <= steps; ++n)
        for (int m = 0; m <= steps; ++m) {
            const float x = rx * m / steps, y = ry * n / steps;
            float cost = (std::fabs(x - rx / 2) + std::fabs(y - ry / 2)) * g_ui;
            for (auto& o : g_images) {
                const float ox = std::min(x + i.w, o->x + o->w) - std::max(x, o->x);
                const float oy = std::min(y + i.h, o->y + o->h) - std::max(y, o->y);
                if (ox > 0 && oy > 0) cost += ox * oy;
            }
            if (best < 0 || cost < best) best = cost, bx = x, by = y;
        }
    i.x = bx;
    i.y = by;
}

// Opens files that came without a position, such as from a double-click.
void openQueued() {
    std::vector<std::wstring> paths;
    paths.swap(g_openQueue);
    if (IsIconic(g_wnd)) ShowWindow(g_wnd, SW_RESTORE);
    beginLoading();
    std::vector<std::wstring> failed;
    Image* last = g_selected;
    for (const std::wstring& path : paths) {
        // If the image is already here, bring it to the front instead of adding it again.
        const auto same = std::find_if(g_images.begin(), g_images.end(), [&](const std::unique_ptr<Image>& i) {
            return i->full && CompareStringOrdinal(i->path.c_str(), -1, path.c_str(), -1, TRUE) == CSTR_EQUAL;
        });
        if (same != g_images.end()) {
            last = same->get();
            continue;
        }
        auto image = std::make_unique<Image>();
        image->path = path;
        if (!loadBitmap(*image)) {
            failed.push_back(path);
            continue;
        }
        placeInFreeSpace(*image);
        last = image.get();
        addImage(std::move(image));
    }
    finishLoading(last, failed);
}

// ---- Saving and restoring the layout ----------------------------------------

std::wstring layoutPath(const wchar_t* app) {
    PWSTR folder = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder))) {
        path = std::wstring(folder) + L"\\" + app;
        path += L"\\layout.txt";
    }
    CoTaskMemFree(folder);
    return path;
}

// Format: UTF-16 text. Line 1 is the version, line 2 the window, then one image per line from back to front.
// The window line is left, top, right, bottom, state (1 = maximized, 2 = full screen, 3 = both), display scale.
// An image line is x, y, width, height, path. A * before the path means grayscale (paths cannot contain it).
void saveLayout() {
    KillTimer(g_wnd, kSaveTimer);
    const std::wstring path = layoutPath(L"SidelightViewer");
    if (!g_layoutReady || path.empty()) return;
    WINDOWPLACEMENT wp = {};
    wp.length = sizeof wp;
    if (g_fullscreen) wp = g_windowed;
    else GetWindowPlacement(g_wnd, &wp);
    const bool maximized = wp.showCmd == SW_SHOWMAXIMIZED ||
                           (wp.showCmd == SW_SHOWMINIMIZED && (wp.flags & WPF_RESTORETOMAXIMIZED));
    const RECT& r = wp.rcNormalPosition;
    wchar_t line[200];
    std::wstring text = L"\xfeffSidelightViewer 1\n";
    swprintf(line, 200, L"%ld %ld %ld %ld %d %f\n", r.left, r.top, r.right, r.bottom,
             int(maximized) + (g_fullscreen ? 2 : 0), g_ui);
    text += line;
    for (auto& i : g_images) {
        swprintf(line, 200, L"%f %f %f %f ", i->x, i->y, i->w, i->h);
        text += line;
        if (i->gray) text += L'*';
        text += i->path + L"\n";
    }
    CreateDirectoryW(path.substr(0, path.find_last_of(L'\\')).c_str(), nullptr);
    // Write to another file first, so that a crash while writing keeps the old layout.
    const std::wstring temp = path + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const DWORD bytes = DWORD(text.size() * sizeof(wchar_t));
    DWORD written = 0;
    const bool ok = WriteFile(file, text.data(), bytes, &written, nullptr) && written == bytes;
    CloseHandle(file);
    if (ok) MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::vector<std::wstring> readLayout() {
    std::vector<std::wstring> lines;
    HANDLE file = CreateFileW(layoutPath(L"SidelightViewer").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)  // use the layout saved by the preview build, before the app was renamed
        file = CreateFileW(layoutPath(L"ReferenceViewer").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return lines;
    std::wstring text(GetFileSize(file, nullptr) / sizeof(wchar_t), L'\0');
    DWORD got = 0;
    if (!ReadFile(file, &text[0], DWORD(text.size() * sizeof(wchar_t)), &got, nullptr)) got = 0;
    CloseHandle(file);
    text.resize(got / sizeof(wchar_t));
    for (size_t at = 0, end; (end = text.find(L'\n', at)) != std::wstring::npos; at = end + 1)
        lines.push_back(text.substr(at, end - at));
    if (lines.size() < 2 || (lines[0] != L"\xfeffSidelightViewer 1" && lines[0] != L"\xfeffReferenceViewer 1")) lines.clear();
    return lines;
}

// Shows the window where it was last time and puts the images back.
void showWithLayout(int show) {
    const std::vector<std::wstring> lines = readLayout();
    WINDOWPLACEMENT wp = {};
    wp.length = sizeof wp;
    RECT& r = wp.rcNormalPosition;
    int state = 0;
    float savedUi = 0;
    const bool valid = !lines.empty() &&
        swscanf(lines[1].c_str(), L"%ld %ld %ld %ld %d %f", &r.left, &r.top, &r.right, &r.bottom,
                &state, &savedUi) == 6 &&
        r.right > r.left && r.bottom > r.top && savedUi > 0.1f;
    if (valid) {
        const UINT windowed = state & 1 ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        const bool fullscreen = state & 2;
        wp.showCmd = fullscreen ? SW_HIDE : windowed;  // do not flash the window before full screen
        SetWindowPlacement(g_wnd, &wp);
        if (fullscreen) {
            setFullscreen(true);
            g_windowed.showCmd = windowed;
            SetWindowPos(g_wnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        }
    } else {
        ShowWindow(g_wnd, show);
    }
    if (valid) {
        const float k = g_ui / savedUi;
        for (size_t n = 2; n < lines.size(); ++n) {
            auto i = std::make_unique<Image>();
            int used = 0;
            if (swscanf(lines[n].c_str(), L"%f %f %f %f%n", &i->x, &i->y, &i->w, &i->h, &used) != 4 ||
                !(i->w >= 1 && i->h >= 1) || size_t(used) + 1 >= lines[n].size())
                continue;
            i->path = lines[n].substr(used + 1);
            i->gray = i->path[0] == L'*';
            if (i->gray) i->path.erase(0, 1);
            i->aspect = i->w / i->h;
            i->x *= k;
            i->y *= k;
            setWidth(*i, i->w * k);
            i->pending = true;
            keepReachable(*i);
            g_images.push_back(std::move(i));
        }
        UpdateWindow(g_wnd);
        for (auto& i : g_images) {
            i->missing = !loadBitmap(*i);
            i->pending = false;
            setWidth(*i, i->w);  // the file may have changed, so use its current aspect ratio
            keepReachable(*i);
            redraw();
            UpdateWindow(g_wnd);
        }
    }
    g_layoutReady = true;
}

// ---- Registering for "Open with" --------------------------------------------

const wchar_t kProgId[] = L"SidelightViewer.Image";
const wchar_t kOldProgId[] = L"ReferenceViewer.Image";  // name used by the preview build
const wchar_t* const kExtensions[] = {L".jpg", L".jpeg", L".jfif", L".png", L".bmp",
                                      L".gif", L".tif",  L".tiff", L".webp"};

void setReg(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, value.c_str(),
                    DWORD((value.size() + 1) * sizeof(wchar_t)));
}

std::wstring openCommandKey(const wchar_t* progId) {
    return std::wstring(L"Software\\Classes\\") + progId + L"\\shell\\open\\command";
}

std::wstring getReg(const std::wstring& key) {
    wchar_t value[MAX_PATH * 4 + 16] = L"";
    DWORD size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS)
        return L"";
    return value;
}

// Removes the app from the "Open with" list.
void removeCandidate(const wchar_t* app, const wchar_t* progId) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", app);
    for (const wchar_t* ext : kExtensions)
        RegDeleteKeyValueW(HKEY_CURRENT_USER,
                           (std::wstring(L"Software\\Classes\\") + ext + L"\\OpenWithProgids").c_str(), progId);
    RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(L"Software\\") + app).c_str());
}

// Registers for the current user only (no admin rights). If the exe moves, the next launch fixes the path.
void registerApp() {
    wchar_t exe[MAX_PATH * 4];
    const DWORD length = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    if (length == 0 || length == ARRAYSIZE(exe)) return;
    const std::wstring command = L"\"" + std::wstring(exe) + L"\" \"%1\"";

    // If the preview build was the default app, make its entry open this app.
    const std::wstring oldCommand = getReg(openCommandKey(kOldProgId));
    if (!oldCommand.empty() && oldCommand != command) {
        removeCandidate(L"ReferenceViewer", kOldProgId);
        const std::wstring oldKey = std::wstring(L"Software\\Classes\\") + kOldProgId;
        setReg(oldKey + L"\\Application", L"ApplicationName", kTitle);
        setReg(oldKey + L"\\shell\\open", L"FriendlyAppName", kTitle);
        setReg(openCommandKey(kOldProgId), nullptr, command);
    }

    const std::wstring progKey = std::wstring(L"Software\\Classes\\") + kProgId;
    if (getReg(openCommandKey(kProgId)) == command && getReg(progKey) == L"Image") return;
    const std::wstring capabilities = L"Software\\SidelightViewer\\Capabilities";
    setReg(progKey, nullptr, L"Image");
    setReg(progKey + L"\\Application", L"ApplicationName", kTitle);
    setReg(progKey + L"\\shell\\open", L"FriendlyAppName", kTitle);
    setReg(progKey + L"\\shell\\open", L"MultiSelectModel", L"Player");
    setReg(capabilities, L"ApplicationName", kTitle);
    setReg(capabilities, L"ApplicationDescription", L"Shows your reference images side by side");
    for (const wchar_t* ext : kExtensions) {
        setReg(capabilities + L"\\FileAssociations", ext, kProgId);
        setReg(std::wstring(L"Software\\Classes\\") + ext + L"\\OpenWithProgids", kProgId, L"");
    }
    setReg(L"Software\\RegisteredApplications", L"SidelightViewer", capabilities);
    setReg(openCommandKey(kProgId), nullptr, command);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

void unregisterApp() {
    removeCandidate(L"SidelightViewer", kProgId);
    removeCandidate(L"ReferenceViewer", kOldProgId);
    for (const wchar_t* progId : {kProgId, kOldProgId})
        RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(L"Software\\Classes\\") + progId).c_str());
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

// Sends files to the window that is already open. Waits a little if it is still starting.
bool handOver(const std::vector<std::wstring>& files) {
    HWND other = nullptr;
    for (int n = 0; n < 100 && !(other = FindWindowW(kClass, nullptr)); ++n) Sleep(50);
    if (!other) return false;
    std::wstring data;
    for (const std::wstring& f : files) data += f + L'\n';
    DWORD pid = 0;
    GetWindowThreadProcessId(other, &pid);
    AllowSetForegroundWindow(pid);
    COPYDATASTRUCT c = {kOpenRequest, DWORD(data.size() * sizeof(wchar_t)), &data[0]};
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(other, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&c), SMTO_NORMAL, 60000, &result) &&
           result == TRUE;
}

LRESULT CALLBACK wndProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT:
            paint();
            ValidateRect(wnd, nullptr);
            if (!g_target) redraw();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            if (wp == SIZE_MINIMIZED) return 0;
            if (g_target) g_target->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
            if (g_switchingScreen) return 0;
            for (auto& i : g_images) keepReachable(*i);
            redraw();
            return 0;
        case WM_DISPLAYCHANGE:  // the resolution changed or a monitor was unplugged
            if (g_fullscreen && !IsIconic(wnd)) fillMonitor();
            break;
        case WM_DPICHANGED: {
            // On a monitor with another scale, scale the layout by the same ratio.
            const float k = LOWORD(wp) / 96.f / g_ui;
            g_ui *= k;
            for (auto& i : g_images) {
                i->x *= k;
                i->y *= k;
                setWidth(*i, i->w * k);
            }
            const RECT* r = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(wnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            if (g_fullscreen) fillMonitor();
            redraw();
            return 0;
        }
        case WM_DROPFILES:
            onDrop(reinterpret_cast<HDROP>(wp));
            return 0;
        case WM_COPYDATA: {
            const COPYDATASTRUCT* c = reinterpret_cast<const COPYDATASTRUCT*>(lp);
            if (c->dwData != kOpenRequest) return FALSE;
            const std::wstring data(static_cast<const wchar_t*>(c->lpData), c->cbData / sizeof(wchar_t));
            for (size_t at = 0, end; (end = data.find(L'\n', at)) != std::wstring::npos; at = end + 1)
                g_openQueue.push_back(data.substr(at, end - at));
            PostMessageW(wnd, kOpenQueued, 0, 0);  // load later, so that the sender does not wait
            return TRUE;
        }
        case kOpenQueued:
            openQueued();
            return 0;
        case WM_LBUTTONDOWN: {
            const POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            const Hit hit = hitTest(float(p.x), float(p.y));
            if (hit.part == Close) {
                removeImage(hit.image);
                return 0;
            }
            select(hit.image);
            if (hit.image) {
                g_wheeling = nullptr;
                g_drag.active = true;
                g_drag.part = hit.part;
                g_drag.start = p;
                g_drag.x = hit.image->x;
                g_drag.y = hit.image->y;
                g_drag.w = hit.image->w;
                g_drag.h = hit.image->h;
                SetCapture(wnd);
            }
            redraw();
            return 0;
        }
        case WM_MOUSEMOVE: {
            const POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (g_drag.active) {
                dragTo(p);
                return 0;
            }
            const Hit hit = hitTest(float(p.x), float(p.y));
            if (!(hit == g_hover)) {
                g_hover = hit;
                redraw();
            }
            TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, wnd, 0};
            TrackMouseEvent(&t);
            return 0;
        }
        case WM_MOUSELEAVE:
            g_hover = Hit();
            redraw();
            return 0;
        case WM_LBUTTONUP:
            if (g_drag.active) ReleaseCapture();
            return 0;
        case WM_RBUTTONUP:
            if (!g_drag.active) showMenu({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            return 0;
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) != kFullscreenCommand) break;
            if (!g_drag.active) setFullscreen(!g_fullscreen);
            return 0;
        case WM_CAPTURECHANGED:
            if (g_drag.active) saveSoon();
            g_drag.active = false;
            redraw();
            return 0;
        case WM_MOUSEWHEEL: {
            if (g_drag.active) return 0;
            POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(wnd, &p);
            Image* i = hitTest(float(p.x), float(p.y)).image;
            if (!i) return 0;
            // Zoom while keeping the point under the cursor in place.
            const float old = i->w;
            setWidth(*i, i->w * std::pow(1.1f, GET_WHEEL_DELTA_WPARAM(wp) / float(WHEEL_DELTA)));
            const float k = i->w / old;
            i->x = p.x - (p.x - i->x) * k;
            i->y = p.y - (p.y - i->y) * k;
            keepReachable(*i);
            g_wheeling = i;
            SetTimer(wnd, kSettleTimer, 200, nullptr);
            saveSoon();
            redraw();
            return 0;
        }
        case WM_TIMER:
            if (wp == kSaveTimer) {
                saveLayout();
                return 0;
            }
            KillTimer(wnd, kSettleTimer);
            g_wheeling = nullptr;
            redraw();
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                POINT p;
                GetCursorPos(&p);
                ScreenToClient(wnd, &p);
                setCursorFor(g_drag.active ? g_drag.part : hitTest(float(p.x), float(p.y)).part);
                return TRUE;
            }
            break;
        case WM_KEYDOWN:
            if (wp == VK_DELETE && g_selected && !g_drag.active) removeImage(g_selected);
            // Ignore key repeat, so that holding F11 does not flicker.
            if (wp == VK_F11 && !(lp & (1 << 30)) && !g_drag.active) setFullscreen(!g_fullscreen);
            if (wp == VK_ESCAPE && !g_drag.active) setFullscreen(false);
            return 0;
        case WM_ENDSESSION:  // Windows is shutting down
            if (wp) saveLayout();
            return 0;
        case WM_CLOSE:
            saveLayout();
            DestroyWindow(wnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    std::vector<std::wstring> files;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int n = 1; n < argc; ++n) {
            if (lstrcmpiW(argv[n], L"/unregister") == 0) {
                unregisterApp();
                return 0;
            }
            const DWORD size = GetFullPathNameW(argv[n], 0, nullptr, nullptr);
            std::wstring full(size, L'\0');
            full.resize(GetFullPathNameW(argv[n], size, &full[0], nullptr));
            if (!full.empty()) files.push_back(full);
        }
        LocalFree(argv);
    }

    // Use one window only. Explorer starts one process per file, so gather them in the first one.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\SidelightViewer.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (handOver(files)) return 0;
        MessageBoxW(nullptr, L"Sidelight is already open but not responding.", kTitle, MB_ICONERROR);
        return 1;
    }
    registerApp();

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) ||
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
                                 reinterpret_cast<void**>(g_d2d.put()))) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(g_dwrite.put()))) ||
        FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                __uuidof(IWICImagingFactory), reinterpret_cast<void**>(g_wic.put())))) {
        MessageBoxW(nullptr, L"Sidelight can't start on this version of Windows.", kTitle, MB_ICONERROR);
        return 1;
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    g_wnd = CreateWindowExW(0, wc.lpszClassName, kTitle, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                            CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, instance, nullptr);
    if (!g_wnd) return 1;
    g_ui = GetDpiForWindow(g_wnd) / 96.f;
    extendTitleBarMenu();
    DragAcceptFiles(g_wnd, TRUE);
    showWithLayout(show);
    if (!files.empty()) {
        g_openQueue.insert(g_openQueue.begin(), files.begin(), files.end());
        PostMessageW(g_wnd, kOpenQueued, 0, 0);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_images.clear();
    g_brush.reset();
    g_target.reset();
    g_dwrite.reset();
    g_wic.reset();
    g_d2d.reset();
    CoUninitialize();
    CloseHandle(mutex);
    return 0;
}
