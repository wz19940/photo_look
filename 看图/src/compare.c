#include "app.h"

#define CMP_CLASS L"PBCompare"

static int S(int v) { return MulDiv(v, g.dpi, 96); }

typedef struct {
    wchar_t *path;
    HBITMAP bmp;
    int w, h;
    double zoom;
    double cx, cy;
    double fit;
    int failed;
} CmpPane;

static CmpPane s_panes[4];
static int s_count = 0;
static int s_focus = 0;
static int s_sync = 1;
static int s_panning = 0;
static POINT s_panStart;
static double s_cx0[4], s_cy0[4];
static RECT s_paneRects[4];
static RECT s_imgRects[4];

BOOL compare_is_open(void) { return g.compareHwnd != NULL; }

static void pane_free(CmpPane *p)
{
    if (p->bmp) { DeleteObject(p->bmp); p->bmp = NULL; }
    if (p->path) { free(p->path); p->path = NULL; }
}

static void compare_layout(RECT *panes, RECT *imgs, int width, int height)
{
    int top = S(50), bottom = height - S(34);
    int gap = S(4);
    int i;
    int cols = s_count == 4 ? 2 : s_count;
    int rows = s_count == 4 ? 2 : 1;
    int pw = (width - gap * (cols + 1)) / cols;
    int ph = (bottom - top - gap * (rows + 1)) / rows;
    for (i = 0; i < s_count; i++) {
        int r = i / cols, c = i % cols;
        RECT pr;
        pr.left = gap + c * (pw + gap);
        pr.top = top + gap + r * (ph + gap);
        pr.right = pr.left + pw;
        pr.bottom = pr.top + ph;
        panes[i] = pr;
        imgs[i] = pr;
        imgs[i].top += S(30);
    }
}

static void cmp_load_all(void)
{
    int i;
    for (i = 0; i < s_count; i++) {
        CmpPane *p = &s_panes[i];
        int w = 0, h = 0;
        p->zoom = 1.0;
        p->cx = 0.5;
        p->cy = 0.5;
        p->failed = 0;
        p->bmp = image_load_full(p->path, 2200, &w, &h);
        if (p->bmp) { p->w = w; p->h = h; }
        else p->failed = 1;
    }
}

static void draw_pane(HDC hdc, int i)
{
    CmpPane *p = &s_panes[i];
    RECT pr = s_paneRects[i];
    RECT ir = s_imgRects[i];
    RECT hr;
    FileEntry *fe = NULL;
    Meta *m = NULL;
    int rating = 0, color = 0;
    int j;
    for (j = 0; j < g.viewCount; j++) {
        if (_wcsicmp(g.view[j]->path, p->path) == 0) { fe = g.view[j]; break; }
    }
    if (fe) m = db_get(fe->path);
    if (m) { rating = m->rating; color = m->color; }
    FillRect(hdc, &pr, brush_of(RGB(19, 19, 20)));
    hr = pr;
    hr.bottom = hr.top + S(30);
    FillRect(hdc, &hr, brush_of(RGB(32, 32, 34)));
    {
        RECT tr;
        wchar_t dims[64];
        tr.left = pr.left + S(10);
        tr.right = pr.right - S(100);
        tr.top = pr.top + S(3);
        tr.bottom = pr.top + S(26);
        draw_text(hdc, fe ? fe->name : path_basename(p->path), tr, RGB(230, 230, 230),
                  g.fontUI, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (p->w > 0) StringCchPrintfW(dims, 64, L"%d×%d", p->w, p->h);
        else StringCchPrintfW(dims, 64, L"—");
        tr.left = pr.right - S(180);
        tr.right = pr.right - S(40);
        draw_text(hdc, dims, tr, CLR_TEXT_FAINT, g.fontSmall,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        {
            int r0 = S(5), gap = S(2);
            int total = r0 * 2 * 5 + gap * 4;
            int x = pr.right - S(34) - total;
            int cy = pr.top + S(15);
            for (j = 0; j < 5; j++) {
                draw_star(hdc, x + r0, cy, r0, j < rating, j < rating ? CLR_STAR : RGB(82, 82, 84));
                x += r0 * 2 + gap;
            }
        }
        if (color) draw_badge_dot(hdc, pr.right - S(16), pr.top + S(15), S(5), color, FALSE);
    }
    if (p->bmp && p->w > 0 && p->h > 0) {
        int aw = ir.right - ir.left;
        int ah = ir.bottom - ir.top;
        int dw, dh, dx, dy;
        HDC mem;
        HGDIOBJ old;
        BLENDFUNCTION bf;
        p->fit = (double)aw / p->w;
        if ((double)ah / p->h < p->fit) p->fit = (double)ah / p->h;
        dw = (int)(p->w * p->fit * p->zoom);
        dh = (int)(p->h * p->fit * p->zoom);
        dx = (ir.left + ir.right) / 2 - (int)(p->cx * dw);
        dy = (ir.top + ir.bottom) / 2 - (int)(p->cy * dh);
        mem = CreateCompatibleDC(hdc);
        old = SelectObject(mem, p->bmp);
        bf.BlendOp = AC_SRC_OVER;
        bf.BlendFlags = 0;
        bf.SourceConstantAlpha = 255;
        bf.AlphaFormat = AC_SRC_ALPHA;
        SetStretchBltMode(hdc, HALFTONE);
        IntersectClipRect(hdc, ir.left, ir.top, ir.right, ir.bottom);
        AlphaBlend(hdc, dx, dy, dw, dh, mem, 0, 0, p->w, p->h, bf);
        SelectClipRgn(hdc, NULL);
        SelectObject(mem, old);
        DeleteDC(mem);
        {
            wchar_t pctText[32];
            RECT tr;
            StringCchPrintfW(pctText, 32, L"%d%%", (int)(p->fit * p->zoom * 100.0 + 0.5));
            tr.left = ir.right - S(60); tr.right = ir.right - S(6);
            tr.bottom = ir.bottom - S(4); tr.top = tr.bottom - S(16);
            draw_text(hdc, pctText, tr, RGB(120, 120, 122), g.fontSmall,
                      DT_RIGHT | DT_BOTTOM | DT_SINGLELINE);
        }
    } else {
        RECT tr = ir;
        tr.top = (ir.top + ir.bottom) / 2 - S(10);
        draw_text(hdc, p->failed ? L"无法解码此图片" : L"加载中…", tr, CLR_TEXT_FAINT,
                  g.fontUI, DT_CENTER | DT_TOP | DT_SINGLELINE);
    }
    {
        HPEN pen = CreatePen(PS_SOLID, i == s_focus ? S(2) : 1,
                             i == s_focus ? CLR_ACCENT : RGB(60, 60, 62));
        HGDIOBJ old = SelectObject(hdc, pen);
        HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Rectangle(hdc, pr.left, pr.top, pr.right, pr.bottom);
        SelectObject(hdc, old);
        SelectObject(hdc, oldBr);
        DeleteObject(pen);
    }
}

static void cmp_paint(HWND hwnd)
{
    PaintBuf pb;
    RECT rc, top, bottom;
    int i;
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &rc);
    FillRect(pb.mem, &rc, brush_of(RGB(12, 12, 12)));
    compare_layout(s_paneRects, s_imgRects, rc.right, rc.bottom);
    top.left = 0; top.right = rc.right; top.top = 0; top.bottom = S(50);
    bottom.left = 0; bottom.right = rc.right; bottom.bottom = rc.bottom; bottom.top = rc.bottom - S(34);
    FillRect(pb.mem, &top, brush_of(RGB(18, 18, 18)));
    FillRect(pb.mem, &bottom, brush_of(RGB(18, 18, 18)));
    {
        wchar_t title[100];
        RECT tr;
        StringCchPrintfW(title, 100, L"比较视图 · %d 张照片", s_count);
        tr.left = S(16); tr.right = rc.right / 2; tr.top = S(4); tr.bottom = S(44);
        draw_text(pb.mem, title, tr, RGB(235, 235, 235), g.fontTitle,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    {
        RECT tr;
        tr.left = rc.right - S(240); tr.right = rc.right - S(60); tr.top = S(15); tr.bottom = S(37);
        draw_round_rect(pb.mem, tr, S(3), s_sync ? CLR_ACCENT_DARK : CLR_PANEL3,
                        s_sync ? CLR_ACCENT : RGB(70, 70, 72));
        {
            RECT box = tr;
            box.left += S(6); box.right = box.left + S(14); box.top += S(3); box.bottom -= S(3);
            draw_round_rect(pb.mem, box, S(2), s_sync ? CLR_ACCENT : CLR_PANEL,
                            RGB(120, 120, 122));
            if (s_sync) {
                HPEN pen = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
                HGDIOBJ old = SelectObject(pb.mem, pen);
                MoveToEx(pb.mem, box.left + S(3), box.top + S(4), NULL);
                LineTo(pb.mem, box.left + S(6), box.top + S(8));
                LineTo(pb.mem, box.left + S(11), box.top + S(1));
                SelectObject(pb.mem, old);
                DeleteObject(pen);
            }
        }
        {
            RECT txt = tr;
            txt.left += S(24);
            draw_text(pb.mem, L"同步缩放 / 平移", txt, s_sync ? RGB(255, 255, 255) : CLR_TEXT_DIM,
                      g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    }
    {
        RECT ar;
        ar.left = rc.right - S(48); ar.right = rc.right - S(12); ar.top = S(8); ar.bottom = S(42);
        draw_text(pb.mem, L"✕", ar, RGB(210, 210, 210), g.fontLarge,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    for (i = 0; i < s_count; i++) draw_pane(pb.mem, i);
    {
        RECT tr = bottom;
        tr.left = S(16); tr.right = rc.right - S(16);
        draw_text(pb.mem, L"点击面板聚焦 · 滚轮缩放 · 拖动平移 · 0-5 星级 · 6-9 色标 · K 保留 · X 排除 · F 适应 · A 100% · Esc 关闭",
                  tr, RGB(150, 150, 152), g.fontUI,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    paint_end(&pb);
}

static int pane_at(POINT pt)
{
    int i;
    for (i = 0; i < s_count; i++) {
        RECT r = s_paneRects[i];
        if (pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom) return i;
    }
    return -1;
}

static void apply_zoom(int pane, double factor)
{
    int i;
    if (pane < 0 || pane >= s_count) return;
    if (s_sync) {
        double target = s_panes[pane].zoom * factor;
        if (target < 0.1) target = 0.1;
        if (target > 8.0) target = 8.0;
        for (i = 0; i < s_count; i++) s_panes[i].zoom = target;
    } else {
        s_panes[pane].zoom *= factor;
        if (s_panes[pane].zoom < 0.1) s_panes[pane].zoom = 0.1;
        if (s_panes[pane].zoom > 8.0) s_panes[pane].zoom = 8.0;
    }
}

static void apply_pan_delta(int pane, int dx, int dy)
{
    int i;
    double fx = 0, fy = 0;
    RECT ir;
    CmpPane *p;
    if (pane < 0 || pane >= s_count) return;
    p = &s_panes[pane];
    ir = s_imgRects[pane];
    if (p->w > 0 && p->fit > 0) {
        fx = (double)dx / (p->w * p->fit * p->zoom);
        fy = (double)dy / (p->h * p->fit * p->zoom);
    }
    if (s_sync) {
        for (i = 0; i < s_count; i++) {
            s_panes[i].cx = clamp_int((int)((s_panes[i].cx + fx) * 10000), 0, 10000) / 10000.0;
            s_panes[i].cy = clamp_int((int)((s_panes[i].cy + fy) * 10000), 0, 10000) / 10000.0;
        }
    } else {
        p->cx += fx;
        p->cy += fy;
        if (p->cx < 0) p->cx = 0;
        if (p->cx > 1) p->cx = 1;
        if (p->cy < 0) p->cy = 0;
        if (p->cy > 1) p->cy = 1;
    }
    (void)ir;
}

static void cmp_focus(int i)
{
    if (i < 0 || i >= s_count) return;
    s_focus = i;
    if (g.compareHwnd) InvalidateRect(g.compareHwnd, NULL, FALSE);
}

static void cmp_mark(int kind, int value)
{
    if (s_focus >= 0 && s_focus < s_count && s_panes[s_focus].path) {
        app_mark_path(s_panes[s_focus].path, kind, value);
        InvalidateRect(g.compareHwnd, NULL, FALSE);
    }
}

static LRESULT CALLBACK cmp_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: cmp_paint(hwnd); return 0;
    case WM_KEYDOWN:
        switch (wp) {
        case VK_ESCAPE: case VK_SPACE:
            compare_close();
            return 0;
        case VK_TAB:
            cmp_focus((s_focus + (GetKeyState(VK_SHIFT) & 0x8000 ? s_count - 1 : 1)) % s_count);
            return 0;
        case 'F':
            {
                int i;
                for (i = 0; i < s_count; i++) { s_panes[i].zoom = 1.0; s_panes[i].cx = 0.5; s_panes[i].cy = 0.5; }
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case 'A':
            if (s_focus >= 0) {
                CmpPane *p = &s_panes[s_focus];
                if (p->fit > 0.0001) p->zoom = 1.0 / p->fit;
                p->cx = p->cy = 0.5;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case 'K': cmp_mark(2, FLAG_KEEP); return 0;
        case 'X': cmp_mark(2, FLAG_REJECT); return 0;
        case 'U': cmp_mark(2, FLAG_NONE); return 0;
        default:
            if (wp >= '0' && wp <= '5') { cmp_mark(0, (int)(wp - '0')); return 0; }
            if (wp >= '6' && wp <= '9') {
                int color = (int)(wp - '6') + 1;
                if (GetKeyState(VK_SHIFT) & 0x8000) color = COLOR_PURPLE;
                cmp_mark(1, color);
                return 0;
            }
            break;
        }
        return 0;
    case WM_MOUSEWHEEL: {
        POINT pt;
        POINTSTOPOINT(pt, lp);
        ScreenToClient(hwnd, &pt);
        {
            int pane = pane_at(pt);
            if (pane < 0) pane = s_focus;
            apply_zoom(pane, GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1.2 : 1.0 / 1.2);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        POINT pt;
        RECT rc;
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        pt.x = x; pt.y = y;
        GetClientRect(hwnd, &rc);
        if (x > rc.right - S(44) && y < S(38)) { compare_close(); return 0; }
        if (x > rc.right - S(240) && x < rc.right - S(60) && y > S(15) && y < S(37)) {
            s_sync = !s_sync;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        {
            int pane = pane_at(pt);
            if (pane >= 0) {
                cmp_focus(pane);
                s_panning = 1;
                s_panStart = pt;
                {
                    int i;
                    for (i = 0; i < s_count; i++) { s_cx0[i] = s_panes[i].cx; s_cy0[i] = s_panes[i].cy; }
                }
                SetFocus(hwnd);
                SetCapture(hwnd);
            }
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (s_panning) {
            int dx = GET_X_LPARAM(lp) - s_panStart.x;
            int dy = GET_Y_LPARAM(lp) - s_panStart.y;
            int i;
            if (s_sync) {
                for (i = 0; i < s_count; i++) s_panes[i].cx = s_cx0[i], s_panes[i].cy = s_cy0[i];
            } else {
                s_panes[s_focus].cx = s_cx0[s_focus];
                s_panes[s_focus].cy = s_cy0[s_focus];
            }
            s_panStart.x += dx;
            s_panStart.y += dy;
            apply_pan_delta(s_focus, dx, dy);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        s_panning = 0;
        ReleaseCapture();
        return 0;
    case WM_RBUTTONUP: {
        POINT pt;
        pt.x = GET_X_LPARAM(lp);
        pt.y = GET_Y_LPARAM(lp);
        {
            int pane = pane_at(pt);
            if (pane >= 0) {
                cmp_focus(pane);
                SetForegroundWindow(g.hwnd);
            }
        }
        return 0;
    }
    case WM_CLOSE:
        compare_close();
        return 0;
    case WM_DESTROY:
        paint_release_window(hwnd);
        g.compareHwnd = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

BOOL compare_register(HINSTANCE inst)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = cmp_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = CMP_CLASS;
    return RegisterClassExW(&wc) != 0;
}

void compare_open(void)
{
    int sel[64], n = 0, i, total = 0;
    RECT work;
    MONITORINFO mi;
    if (g.compareHwnd) { SetForegroundWindow(g.compareHwnd); return; }
    for (i = 0; i < g.viewCount && n < 64; i++) {
        if (g.view[i]->selected && !g.view[i]->isDir && !g.view[i]->isVideo) sel[n++] = i;
    }
    if (n < 2) {
        MessageBoxW(g.hwnd, L"请先选择 2 到 4 张照片进行比较。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    if (n > 4) {
        MessageBoxW(g.hwnd, L"最多选择 4 张进行比较。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    /* 去重（同一路径不会重复出现在视图里） */
    for (i = 0; i < n; i++) {
        CmpPane *p = &s_panes[i];
        memset(p, 0, sizeof(*p));
        p->path = xwcsdup(g.view[sel[i]]->path);
        p->zoom = 1.0;
        p->cx = p->cy = 0.5;
    }
    s_count = n;
    s_focus = 0;
    s_sync = 1;
    s_panning = 0;
    total = n;
    (void)total;
    {
        HCURSOR old = SetCursor(LoadCursorW(NULL, IDC_WAIT));
        cmp_load_all();
        SetCursor(old);
    }
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    work = mi.rcWork;
    {
        int w = work.right - work.left;
        int h = work.bottom - work.top;
        RECT wr;
        wr.left = work.left + w / 40;
        wr.top = work.top + h / 30;
        wr.right = work.right - w / 40;
        wr.bottom = work.bottom - h / 30;
        g.compareHwnd = CreateWindowExW(WS_EX_TOOLWINDOW, CMP_CLASS, L"照片比较",
                                        WS_POPUP | WS_BORDER,
                                        wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top,
                                        g.hwnd, NULL, g.inst, NULL);
    }
    if (!g.compareHwnd) return;
    ShowWindow(g.compareHwnd, SW_SHOW);
    SetForegroundWindow(g.compareHwnd);
    SetFocus(g.compareHwnd);
}

void compare_close(void)
{
    int i;
    for (i = 0; i < s_count; i++) pane_free(&s_panes[i]);
    s_count = 0;
    if (g.compareHwnd) {
        DestroyWindow(g.compareHwnd);
        g.compareHwnd = NULL;
    }
    if (g.content) SetFocus(g.content);
}

void compare_reload(void)
{
    if (!g.compareHwnd) return;
    {
        int i;
        for (i = 0; i < s_count; i++) {
            CmpPane *p = &s_panes[i];
            int w = 0, h = 0;
            if (p->bmp) { DeleteObject(p->bmp); p->bmp = NULL; }
            p->bmp = image_load_full(p->path, 2200, &w, &h);
            if (p->bmp) { p->w = w; p->h = h; p->failed = 0; }
            else p->failed = 1;
        }
        InvalidateRect(g.compareHwnd, NULL, FALSE);
    }
}
