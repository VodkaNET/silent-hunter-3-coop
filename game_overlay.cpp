#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ui_text.h"
#include "game_overlay.h"
#include "panel_assets.h"
#include "panel_graphics.h"

#include <algorithm>
#include <utility>

namespace {

constexpr wchar_t windowClass[] = L"SH3CoopOverlayV8";
constexpr COLORREF white = RGB(245, 246, 247);
constexpr COLORREF soft = RGB(188, 198, 201);
constexpr COLORREF accent = RGB(109, 207, 196);
constexpr COLORREF outline = RGB(79, 91, 94);

void text(HDC dc, const wchar_t* value, RECT bounds, COLORREF color, UINT alignment = DT_LEFT) {
    SetTextColor(dc, color);
    DrawTextW(dc, value, -1, &bounds, alignment | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}

void drawAvatar(HDC dc, const OverlayAvatar& avatar, int x, int y, int side) {
    constexpr int size = OverlayAvatar::side;
    BITMAPINFO dib{};
    dib.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    dib.bmiHeader.biWidth = size;
    dib.bmiHeader.biHeight = -size;
    dib.bmiHeader.biPlanes = 1;
    dib.bmiHeader.biBitCount = 32;
    const auto oldMode = SetStretchBltMode(dc, HALFTONE);
    POINT oldOrigin{};
    SetBrushOrgEx(dc, 0, 0, &oldOrigin);
    StretchDIBits(dc, x, y, side, side, 0, 0, size, size, avatar.bgra.data(), &dib, DIB_RGB_COLORS, SRCCOPY);
    SetBrushOrgEx(dc, oldOrigin.x, oldOrigin.y, nullptr);
    SetStretchBltMode(dc, oldMode);
}

} // namespace

GameOverlay::~GameOverlay() {
    if (window_) DestroyWindow(window_);
}

bool GameOverlay::registerClass(HINSTANCE instance) {
    WNDCLASSEXW type{sizeof(WNDCLASSEXW)};
    type.hInstance = instance;
    type.lpfnWndProc = windowProc;
    type.lpszClassName = windowClass;
    return RegisterClassExW(&type) != 0;
}

void GameOverlay::initialize(HINSTANCE instance) {
    window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                              windowClass, SH3_TOOLS_TITLE, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, this);
    if (window_) SetLayeredWindowAttributes(window_, 0, 224, LWA_ALPHA);
}

void GameOverlay::update(HWND game, OverlayContent content) {
    if (!window_) return;
    POINT corner{};
    RECT area{};
    if (!game || (!content.score && content.caption.empty()) ||
        !ClientToScreen(game, &corner) || !GetClientRect(game, &area)) {
        if (IsWindowVisible(window_)) ShowWindow(window_, SW_HIDE);
        return;
    }

    const int dpi = static_cast<int>(GetDpiForWindow(game));
    const auto px = [dpi](int value) { return MulDiv(value, dpi, 96); };
    const int margin = px(15);
    const int width = std::min<int>(area.right - 2 * margin, px(content.score ? 664 : 418));
    const int height = px(content.score ? 144 + 36 * content.count : 88);
    if (width < px(200) || area.bottom < height + margin) {
        ShowWindow(window_, SW_HIDE);
        return;
    }
    const bool changed = content_.count != content.count || content_.caption != content.caption || content_.score != content.score ||
                         content_.avatars != content.avatars || content_.combat != content.combat || content_.patrol != content.patrol || content_.rows != content.rows;
    content_ = std::move(content);
    RECT bounds{};
    GetWindowRect(window_, &bounds);
    const int x = corner.x + margin;
    const int y = corner.y + std::min<int>(px(45), area.bottom - height);
    if (!IsWindowVisible(window_) || bounds.left != x || bounds.top != y ||
        bounds.right - bounds.left != width || bounds.bottom - bounds.top != height) {
        SetWindowPos(window_, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    if (changed) InvalidateRect(window_, nullptr, FALSE);
}

LRESULT CALLBACK GameOverlay::windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return TRUE;
    }
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_ERASEBKGND) return TRUE;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        auto* self = reinterpret_cast<GameOverlay*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self) self->paint(dc);
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void GameOverlay::paint(HDC dc) const {
    RECT bounds{};
    GetClientRect(window_, &bounds);
    FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, outline);
    FrameRect(dc, &bounds, brush);
    SetBkMode(dc, TRANSPARENT);

    const int dpi = static_cast<int>(GetDpiForWindow(window_));
    const auto px = [dpi](int value) { return MulDiv(value, dpi, 96); };
    const auto font = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                   DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    const auto previous = SelectObject(dc, font);
    graphics_.drawOverlayLogo(dc, px(12), px(9), px(125), px(40));
    text(dc, SH3_TOOLS_TITLE, {px(148), px(8), bounds.right - px(12), px(50)}, white);

    const RECT divider{px(12), px(54), bounds.right - px(12), px(55)};
    FillRect(dc, &divider, brush);
    text(dc, content_.caption.c_str(), {px(12), px(59), bounds.right - px(12), px(83)}, white);
    if (content_.score) {
        const auto headings = content_.patrol && !content_.combat ? std::array{l10n::overlayPlayer(), l10n::overlayTotalT(), L"", l10n::overlayMerchT(), l10n::overlayWarT(), l10n::overlayRenown()} :
            std::array{l10n::overlayPlayer(), l10n::overlayTonnage(), l10n::overlayTotal(), l10n::overlayMerchants(), l10n::overlayWarships(), content_.combat ? l10n::overlayPlanes() : l10n::overlayOther()};
        const auto fractions = content_.combat ? std::array{0, 34, 48, 57, 72, 85, 100} : content_.patrol ? std::array{0, 39, 54, 54, 69, 84, 100} : std::array{0, 37, 51, 60, 75, 89, 100};
        const int contentWidth = bounds.right - 2 * px(12);
        constexpr int rowStart = 105, rowHeight = 36, avatarSide = 28;
        const int ruleY = rowStart + content_.count*rowHeight + 3;
        const RECT rule{px(12), px(ruleY), bounds.right - px(12), px(ruleY + 1)};
        FillRect(dc, &rule, brush);
        for (size_t column = 0; column < headings.size(); ++column) {
            if (!headings[column][0]) continue;
            const int left = px(12) + MulDiv(contentWidth, fractions[column], 100);
            const int right = px(12) + MulDiv(contentWidth, fractions[column + 1], 100) - px(3);
            text(dc, headings[column], {left, px(83), right, px(104)}, soft);
            for (size_t row = 0; row < static_cast<size_t>(content_.count); ++row) {
                const int y = rowStart + static_cast<int>(row) * rowHeight;
                if (column == 0 && content_.avatars[row])
                    drawAvatar(dc, *content_.avatars[row], left, px(y + (rowHeight-avatarSide)/2), px(avatarSide));
                const int start = column == 0 ? left + px(avatarSide + 8) : left;
                text(dc, content_.rows[row][column].c_str(), {start, px(y), right, px(y + rowHeight)}, white);
            }
            text(dc, content_.rows[content_.count][column].c_str(), {left, px(ruleY + 4), right, px(ruleY + 30)}, accent);
        }
    }
    SelectObject(dc, previous);
    DeleteObject(font);
}
