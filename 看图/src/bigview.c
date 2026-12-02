#include "app.h"

#define BIG_CLASS L"PBBig"

static int S(int v) { return MulDiv(v, g.dpi, 96); }

static HBITMAP s_bmp = NULL;
static int s_pw = 0, s_ph = 0;
static double s_zoom = 1.0;
static double s_fit = 1.0;
static int s_panX = 0, s_panY = 0;
static int s_panning = 0;
static POINT s_panStart;
static int s_panOriginX, s_panOriginY;
static int s_index = -1;
static wchar_t s_path[PB_MAX_PATH];
static int s_scaleW = 0, s_scaleH = 0;
static int s_loadFailed = 0;

static VideoPlayer *s_vp = NULL;
static BOOL s_isVideo = FALSE;
static BOOL s_videoLoaded = FALSE;
static BOOL s_videoFailed = FALSE;
static int s_videoDrag = 0;     /* 2=进度, 4=音量 */
static int s_vidW = 0, s_vidH = 0;

BOOL bigview_is_open(void) { return g.bigHwnd != NULL; }

static void big_areas(HWND hwnd, RECT *areaOut, RECT *barOut)
{
    RECT rc, area, bar;
    GetClientRect(hwnd, &rc);
    area.left = S(12);
    area.top = S(56) + S(8);
    area.right = rc.right - S(12);
    area.bottom = rc.bottom - S(34) - S(8);
    bar.left = bar.right = bar.top = bar.bottom = 0;
    if (s_isVideo) {
        bar = area;
        bar.top = area.bottom - S(34);
        area.bottom = bar.top;
    }
    if (areaOut) *areaOut = area;
    if (barOut) *barOut = bar;
}

static void big_video_sync_bounds(void)
{
    RECT area, bar;
    if (!s_vp || !g.bigHwnd) return;
    big_areas(g.bigHwnd, &area, &bar);
    video_set_bounds(s_vp, area, s_videoLoaded && IsWindowVisible(g.bigHwnd));
}

static void big_video_release(void)
{
    if (s_vp) video_close(s_vp);
    s_videoLoaded = FALSE;
    s_videoFailed = FALSE;
    s_videoDrag = 0;
    s_vidW = s_vidH = 0;
    if (g.bigHwnd) KillTimer(g.bigHwnd, 1);
}

static void big_load_index(int idx)
{
    FileEntry *fe;
    int w = 0, h = 0;
    HCURSOR old;
    if (idx < 0 || idx >= g.viewCount) return;
    s_index = idx;
    fe = g.view[idx];
    if (s_bmp) { DeleteObject(s_bmp); s_bmp = NULL; }
    big_video_release();
    s_isVideo = FALSE;
    s_pw = s_ph = 0;
    s_zoom = 1.0;
    s_panX = s_panY = 0;
    s_loadFailed = 0;
    str_copy(s_path, PB_MAX_PATH, fe->path);
    if (fe->isDir) { s_loadFailed = 1; return; }
    s_isVideo = fe->isVideo ? TRUE : FALSE;
    old = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    s_bmp = image_load_full(fe->path, 4096, &w, &h);
    SetCursor(old);
    if (s_bmp) {
        s_pw = w;
        s_ph = h;
        if (!s_isVideo) {
            g.previewW = w;
            g.previewH2 = h;
            fe->pixW = w;
            fe->pixH = h;
        }
    } else {
        s_loadFailed = 1;
    }
    if (s_isVideo) {
        if (!s_vp) s_vp = video_create(g.bigHwnd);
        if (!s_vp || !video_open(s_vp, fe->path)) {
            s_videoFailed = TRUE;
        } else {
            s_videoLoaded = TRUE;
            s_videoFailed = FALSE;
            video_get_native_size(s_vp, &s_vidW, &s_vidH);
            if (s_vidW > 0) {
                fe->pixW = s_vidW;
                fe->pixH = s_vidH;
                g.previewW = s_vidW;
                g.previewH2 = s_vidH;
            }
            big_video_sync_bounds();
            SetTimer(g.bigHwnd, 1, 250, NULL);
            video_play(s_vp);
        }
    }
    if (g.bigHwnd) InvalidateRect(g.bigHwnd, NULL, FALSE);
}

static void big_set_index(int idx, BOOL notify)
{
    if (idx < 0) return;
    if (idx >= g.viewCount) idx = g.viewCount - 1;
    if (notify) view_focus_item(idx, TRUE);
    big_load_index(idx);
    if (g.bigHwnd) InvalidateRect(g.bigHwnd, NULL, FALSE);
}

static void big_paint(HWND hwnd)
{
    PaintBuf pb;
    RECT rc, top, bottom, area, bar;
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &rc);
    FillRect(pb.mem, &rc, brush_of(RGB(8, 8, 8)));
    top.left = 0; top.right = rc.right; top.top = 0; top.bottom = S(56);
    bottom.left = 0; bottom.right = rc.right; bottom.bottom = rc.bottom; bottom.top = rc.bottom - S(34);
    FillRect(pb.mem, &top, brush_of(RGB(18, 18, 18)));
    FillRect(pb.mem, &bottom, brush_of(RGB(18, 18, 18)));
    big_areas(hwnd, &area, &bar);
    if (s_bmp && s_pw > 0 && s_ph > 0) {
        int aw = area.right - area.left;
        int ah = area.bottom - area.top;
        double scale;
        int dw, dh, dx, dy;
        HDC mem;
        HGDIOBJ old;
        BLENDFUNCTION bf;
        s_fit = (double)aw / s_pw;
        if ((double)ah / s_ph < s_fit) s_fit = (double)ah / s_ph;
        scale = s_fit * s_zoom;
        dw = (int)(s_pw * scale);
        dh = (int)(s_ph * scale);
        if (dw <= aw) s_panX = 0;
        else {
            int limit = (dw - aw) / 2;
            if (s_panX > limit) s_panX = limit;
            if (s_panX < -limit) s_panX = -limit;
        }
        if (dh <= ah) s_panY = 0;
        else {
            int limit = (dh - ah) / 2;
            if (s_panY > limit) s_panY = limit;
            if (s_panY < -limit) s_panY = -limit;
        }
        s_scaleW = dw;
        s_scaleH = dh;
        dx = area.left + (aw - dw) / 2 + s_panX;
        dy = area.top + (ah - dh) / 2 + s_panY;
        mem = CreateCompatibleDC(pb.mem);
        old = SelectObject(mem, s_bmp);
        bf.BlendOp = AC_SRC_OVER;
        bf.BlendFlags = 0;
        bf.SourceConstantAlpha = 255;
        bf.AlphaFormat = AC_SRC_ALPHA;
        SetStretchBltMode(pb.mem, HALFTONE);
        SetBrushOrgEx(pb.mem, 0, 0, NULL);
        IntersectClipRect(pb.mem, area.left, area.top, area.right, area.bottom);
        AlphaBlend(pb.mem, dx, dy, dw, dh, mem, 0, 0, s_pw, s_ph, bf);
        SelectClipRgn(pb.mem, NULL);
        SelectObject(mem, old);
        DeleteDC(mem);
    } else if (!s_videoLoaded) {
        RECT r = area;
        r.top = (area.top + area.bottom) / 2 - S(20);
        draw_text(pb.mem, s_loadFailed ? L"无法解码此格式，或文件已损坏" : L"加载中…",
                  r, RGB(170, 170, 170), g.fontTitle, DT_CENTER | DT_TOP | DT_SINGLELINE);
        r.top += S(30);
        draw_text(pb.mem, L"可以使用左右方向键继续浏览其他项目", r, RGB(110, 110, 110), g.fontSmall,
                  DT_CENTER | DT_TOP | DT_SINGLELINE);
    }
    if (s_isVideo) {
        if (s_videoFailed) {
            RECT r = area;
            r.top = (area.top + area.bottom) / 2 - S(20);
            draw_text(pb.mem, L"无法内置播放此视频格式", r, RGB(232, 164, 164), g.fontTitle,
                      DT_CENTER | DT_TOP | DT_SINGLELINE);
            r.top += S(32);
            draw_text(pb.mem, L"双击此处可用系统默认播放器打开", r, RGB(150, 150, 152), g.fontUI,
                      DT_CENTER | DT_TOP | DT_SINGLELINE);
        }
        video_draw_bar(pb.mem, bar, s_vp);
    }
    /* 顶部信息 */
    if (s_index >= 0 && s_index < g.viewCount) {
        FileEntry *fe = g.view[s_index];
        Meta *m = db_get(fe->path);
        RECT r, tr;
        wchar_t info[256], dims[64], sizetext[64];
        r.left = S(16); r.right = rc.right - S(280); r.top = S(2); r.bottom = S(30);
        draw_text(pb.mem, fe->name, r, RGB(240, 240, 240), g.fontTitle,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (s_isVideo && s_vidW > 0) StringCchPrintfW(dims, 64, L"%d × %d", s_vidW, s_vidH);
        else if (s_pw > 0) StringCchPrintfW(dims, 64, L"%d × %d", s_pw, s_ph);
        else StringCchPrintfW(dims, 64, L"—");
        format_size(fe->size, sizetext, 64);
        if (s_isVideo) {
            wchar_t dur[32];
            video_format_time(video_duration(s_vp), dur, 32);
            StringCchPrintfW(info, 256, L"%s  ·  %s  ·  视频 %s  ·  第 %d / %d 项",
                             dims, sizetext, dur, s_index + 1, g.viewCount);
        } else {
            StringCchPrintfW(info, 256, L"%s  ·  %s  ·  第 %d / %d 张", dims, sizetext, s_index + 1, g.viewCount);
        }
        r.top = S(30); r.bottom = S(52);
        draw_text(pb.mem, info, r, RGB(155, 155, 157), g.fontUI,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
        tr.left = rc.right - S(280); tr.right = rc.right - S(92); tr.top = S(14); tr.bottom = S(42);
        {
            int i, rating = m ? m->rating : 0;
            int r0 = S(7), gap = S(4);
            int total = r0 * 2 * 5 + gap * 4;
            int x = tr.left + (tr.right - tr.left - total) / 2;
            for (i = 0; i < 5; i++) {
                draw_star(pb.mem, x + r0, (tr.top + tr.bottom) / 2, r0, i < rating,
                          i < rating ? CLR_STAR : RGB(80, 80, 82));
                x += r0 * 2 + gap;
            }
        }
        if (m && m->color) draw_badge_dot(pb.mem, rc.right - S(70), S(28), S(8), m->color, FALSE);
        {
            RECT ar;
            ar.left = rc.right - S(48); ar.right = rc.right - S(14); ar.top = S(10); ar.bottom = S(44);
            draw_text(pb.mem, L"✕", ar, RGB(210, 210, 210), g.fontLarge,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }
    {
        RECT r = bottom;
        wchar_t text[256];
        if (s_isVideo) {
            if (s_videoFailed)
                StringCchPrintfW(text, 256, L"双击用系统播放器打开   ← → 切换   Esc / 空格 关闭");
            else
                StringCchPrintfW(text, 256, L"空格 播放/暂停   ← → 快退/快进 5 秒   Esc 关闭");
        } else {
            int pct = (int)(s_fit * s_zoom * 100.0 + 0.5);
            StringCchPrintfW(text, 256, L"%d%%   ← → 切换   + / - 缩放   F 适应窗口   1 实际像素   0-5 星级   6-9 色标   K 保留   X 排除   Esc / 空格 关闭", pct);
        }
        r.left = S(16); r.right = rc.right - S(16);
        draw_text(pb.mem, text, r, RGB(150, 150, 152), g.fontUI,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    paint_end(&pb);
}

static void big_close_internal(void)
{
    big_video_release();
    video_destroy(&s_vp);
    s_isVideo = FALSE;
    if (s_bmp) { DeleteObject(s_bmp); s_bmp = NULL; }
    if (g.bigHwnd) {
        DestroyWindow(g.bigHwnd);
        g.bigHwnd = NULL;
    }
    if (g.content) {
        SetFocus(g.content);
        if (s_index >= 0 && s_index < g.viewCount) view_ensure_index_visible(s_index);
    }
    if (g.hwnd) SetTimer(g.hwnd, TIMER_PREVIEW, 60, NULL);
}

static void big_zoom(double factor)
{
    s_zoom *= factor;
    if (s_zoom < 0.1) s_zoom = 0.1;
    if (s_zoom > 10.0) s_zoom = 10.0;
    if (g.bigHwnd) InvalidateRect(g.bigHwnd, NULL, FALSE);
}

static LRESULT CALLBACK big_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: big_paint(hwnd); return 0;
    case WM_SIZE:
        big_video_sync_bounds();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_SHOWWINDOW:
        big_video_sync_bounds();
        return 0;
    case WM_TIMER:
        if (wp == 1 && g.bigHwnd) {
            RECT area, bar;
            big_areas(hwnd, &area, &bar);
            InvalidateRect(hwnd, &bar, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        switch (wp) {
        case VK_ESCAPE:
            bigview_close();
            return 0;
        case VK_SPACE:
            if (s_isVideo && s_videoLoaded) {
                video_toggle(s_vp);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            bigview_close();
            return 0;
        case VK_LEFT: case VK_UP:
            if (s_isVideo && s_videoLoaded) {
                video_seek_relative(s_vp, -50000000LL);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (s_index > 0) big_set_index(s_index - 1, TRUE);
            return 0;
        case VK_RIGHT: case VK_DOWN:
            if (s_isVideo && s_videoLoaded) {
                video_seek_relative(s_vp, 50000000LL);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (s_index + 1 < g.viewCount) big_set_index(s_index + 1, TRUE);
            return 0;
        case VK_ADD: case VK_OEM_PLUS:
            if (!s_isVideo) big_zoom(1.2);
            return 0;
        case VK_SUBTRACT: case VK_OEM_MINUS:
            if (!s_isVideo) big_zoom(1.0 / 1.2);
            return 0;
        case 'F':
            if (s_isVideo) return 0;
            s_zoom = 1.0; s_panX = s_panY = 0; InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case '1':
            if (s_isVideo) return 0;
            if (s_fit > 0) { s_zoom = 1.0 / s_fit; s_panX = s_panY = 0; InvalidateRect(hwnd, NULL, FALSE); }
            return 0;
        case 'K':
            if (s_index >= 0) { app_mark_path(g.view[s_index]->path, 2, FLAG_KEEP); InvalidateRect(hwnd, NULL, FALSE); }
            return 0;
        case 'X':
            if (s_index >= 0) { app_mark_path(g.view[s_index]->path, 2, FLAG_REJECT); InvalidateRect(hwnd, NULL, FALSE); }
            return 0;
        case 'U':
            if (s_index >= 0) { app_mark_path(g.view[s_index]->path, 2, FLAG_NONE); InvalidateRect(hwnd, NULL, FALSE); }
            return 0;
        default:
            if (wp >= '0' && wp <= '5' && s_index >= 0) {
                app_mark_path(g.view[s_index]->path, 0, (int)(wp - '0'));
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            if (wp >= '6' && wp <= '9' && s_index >= 0) {
                int color = (int)(wp - '6') + 1;
                if (GetKeyState(VK_SHIFT) & 0x8000) color = COLOR_PURPLE;
                app_mark_path(g.view[s_index]->path, 1, color);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            break;
        }
        return 0;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (s_isVideo) return 0;
        big_zoom(delta > 0 ? 1.2 : 1.0 / 1.2);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        RECT rc, area, bar;
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        GetClientRect(hwnd, &rc);
        if (x > rc.right - S(44) && y < S(38)) {
            bigview_close();
            return 0;
        }
        SetFocus(hwnd);
        if (s_isVideo) {
            int hit;
            big_areas(hwnd, &area, &bar);
            hit = video_bar_hit(bar, x, y);
            if (hit == 1 && s_videoLoaded) {
                video_toggle(s_vp);
                InvalidateRect(hwnd, NULL, FALSE);
            } else if (hit == 2 && s_videoLoaded) {
                double f = 0.0;
                s_videoDrag = 2;
                SetCapture(hwnd);
                if (video_bar_seek_fraction(bar, x, &f)) {
                    video_seek_fraction(s_vp, f);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            } else if (hit == 3 && s_videoLoaded) {
                video_set_muted(s_vp, !video_is_muted(s_vp));
                InvalidateRect(hwnd, &bar, FALSE);
            } else if (hit == 4 && s_videoLoaded) {
                double f = 0.0;
                s_videoDrag = 4;
                SetCapture(hwnd);
                if (video_bar_volume_fraction(bar, x, &f)) {
                    video_set_volume(s_vp, (float)f);
                    if (f > 0.01) video_set_muted(s_vp, FALSE);
                    InvalidateRect(hwnd, &bar, FALSE);
                }
            }
            return 0;
        }
        s_panning = 1;
        s_panStart.x = x;
        s_panStart.y = y;
        s_panOriginX = s_panX;
        s_panOriginY = s_panY;
        SetCapture(hwnd);
        SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
        return 0;
    }
    case WM_MOUSEMOVE:
        if (s_videoDrag && s_videoLoaded) {
            RECT area, bar;
            double f = 0.0;
            big_areas(hwnd, &area, &bar);
            if (s_videoDrag == 2) {
                if (video_bar_seek_fraction(bar, GET_X_LPARAM(lp), &f)) video_seek_fraction(s_vp, f);
            } else if (s_videoDrag == 4) {
                if (video_bar_volume_fraction(bar, GET_X_LPARAM(lp), &f)) {
                    video_set_volume(s_vp, (float)f);
                    if (f > 0.01) video_set_muted(s_vp, FALSE);
                }
            }
            InvalidateRect(hwnd, &bar, FALSE);
            return 0;
        }
        if (s_panning) {
            s_panX = s_panOriginX + GET_X_LPARAM(lp) - s_panStart.x;
            s_panY = s_panOriginY + GET_Y_LPARAM(lp) - s_panStart.y;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (s_videoDrag) {
            s_videoDrag = 0;
            ReleaseCapture();
            return 0;
        }
        s_panning = 0;
        ReleaseCapture();
        SetCursor(LoadCursorW(NULL, IDC_ARROW));
        return 0;
    case WM_LBUTTONDBLCLK:
        if (s_isVideo) {
            if (s_videoFailed) open_default(s_path);
            else if (s_videoLoaded) {
                video_toggle(s_vp);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        if (s_zoom > 1.05) { s_zoom = 1.0; s_panX = s_panY = 0; }
        else if (s_fit > 0) { s_zoom = 1.0 / s_fit; s_panX = s_panY = 0; }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_CLOSE:
        bigview_close();
        return 0;
    case WM_DESTROY:
        big_video_release();
        video_destroy(&s_vp);
        paint_release_window(hwnd);
        g.bigHwnd = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

BOOL bigview_register(HINSTANCE inst)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = big_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = BIG_CLASS;
    return RegisterClassExW(&wc) != 0;
}

static void bigview_show_index(int idx)
{
    RECT work;
    MONITORINFO mi;
    if (idx < 0 || idx >= g.viewCount) return;
    panels_stop_video();
    if (g.bigHwnd) {
        big_set_index(idx, FALSE);
        SetForegroundWindow(g.bigHwnd);
        return;
    }
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    work = mi.rcWork;
    g.bigHwnd = CreateWindowExW(WS_EX_TOOLWINDOW, BIG_CLASS, L"大图预览",
                                WS_POPUP | WS_BORDER,
                                work.left, work.top, work.right - work.left, work.bottom - work.top,
                                g.hwnd, NULL, g.inst, NULL);
    if (!g.bigHwnd) return;
    big_load_index(idx);
    ShowWindow(g.bigHwnd, SW_SHOW);
    SetForegroundWindow(g.bigHwnd);
    SetFocus(g.bigHwnd);
}

void bigview_open(void)
{
    int idx = -1, i;
    if (g.viewCount == 0) {
        MessageBoxW(g.hwnd, L"没有可预览的照片。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    for (i = 0; i < g.viewCount; i++) if (g.view[i]->selected && !g.view[i]->isDir) { idx = i; break; }
    if (idx < 0 && g.anchorView >= 0 && g.anchorView < g.viewCount && !g.view[g.anchorView]->isDir) idx = g.anchorView;
    if (idx < 0) {
        for (i = 0; i < g.viewCount; i++) if (!g.view[i]->isDir) { idx = i; break; }
    }
    if (idx < 0 || idx >= g.viewCount) {
        MessageBoxW(g.hwnd, L"请先选择一张照片。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    bigview_show_index(idx);
}

void bigview_open_path(const wchar_t *path)
{
    int i;
    if (!path) { bigview_open(); return; }
    for (i = 0; i < g.viewCount; i++) {
        if (!g.view[i]->isDir && _wcsicmp(g.view[i]->path, path) == 0) {
            bigview_show_index(i);
            return;
        }
    }
    bigview_open();
}

void bigview_close(void)
{
    big_close_internal();
}

void bigview_reload(void)
{
    if (g.bigHwnd && s_index >= 0) {
        big_load_index(s_index);
        InvalidateRect(g.bigHwnd, NULL, FALSE);
    }
}
