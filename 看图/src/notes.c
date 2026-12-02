#include "app.h"

#define NOTE_CLASS L"PBNote"

typedef struct {
    int id;
    HWND frame;
    HWND child;
    const wchar_t *key;
    const wchar_t *title;
    COLORREF accent;
    RECT rect;          /* 相对主窗口客户区 */
    int minW, minH;
    int saved;
    int dragging;
    int mode;           /* 16=移动，1/2/4/8=左/右/上/下缩放 */
    BOOL moved;
    POINT startCursor;
    RECT startRect;
} Note;

static Note s_notes[NOTE_COUNT];
static int s_canvasW = 0, s_canvasH = 0, s_top = 0, s_bottom = 0;
static BOOL s_initialized = FALSE;
static int s_active = NOTE_CONTENT;
static BOOL s_canvasMetaLoaded = FALSE;
static BOOL s_hasCanvasMeta = FALSE;
static int s_savedCanvasW = 0, s_savedCanvasH = 0, s_savedCanvasTop = 0;
static int s_designW = 0, s_designH = 0;

static int note_min_w(Note *n)
{
    double f = 1.0;
    if (s_designW > 0 && s_canvasW > 0) f = (double)s_canvasW / (double)s_designW;
    if (f < 0.35) f = 0.35;
    if (f > 1.0) f = 1.0;
    return (int)(n->minW * f);
}

static int note_min_h(Note *n)
{
    double f = 1.0;
    int ch = s_bottom - s_top;
    if (s_designH > 0 && ch > 0) f = (double)ch / (double)s_designH;
    if (f < 0.35) f = 0.35;
    if (f > 1.0) f = 1.0;
    return (int)(n->minH * f);
}

static int S(int v) { return MulDiv(v, g.dpi, 96); }
static int header_h(void) { return S(32); }
static int body_margin(void) { return S(6); }
static int edge_size(void) { return S(6); }

static Note *note_by_hwnd(HWND hwnd)
{
    int id = (int)(INT_PTR)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (id >= 0 && id < NOTE_COUNT) return &s_notes[id];
    return NULL;
}

static void note_child_layout(Note *n)
{
    RECT rc;
    int w, h;
    if (!n || !n->frame || !n->child) return;
    GetClientRect(n->frame, &rc);
    w = rc.right - body_margin() * 2;
    h = rc.bottom - header_h() - body_margin();
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    SetWindowPos(n->child, NULL, body_margin(), header_h(), w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

static void note_frame_rect_to_parent(Note *n, RECT *out)
{
    RECT r;
    POINT pts[2];
    GetWindowRect(n->frame, &r);
    pts[0].x = r.left; pts[0].y = r.top;
    pts[1].x = r.right; pts[1].y = r.bottom;
    MapWindowPoints(HWND_DESKTOP, GetParent(n->frame), pts, 2);
    out->left = pts[0].x; out->top = pts[0].y;
    out->right = pts[1].x; out->bottom = pts[1].y;
}

static void note_clamp_rect(Note *n, RECT *r)
{
    int minW = note_min_w(n), minH = note_min_h(n);
    int maxW = s_canvasW, maxH = s_bottom - s_top;
    int w = r->right - r->left, h = r->bottom - r->top;
    if (maxW < minW) minW = maxW;
    if (maxH < minH) minH = maxH;
    if (w < minW) w = minW;
    if (h < minH) h = minH;
    if (w > maxW) w = maxW;
    if (h > maxH) h = maxH;
    r->left = clamp_int(r->left, 0, s_canvasW - w);
    r->top = clamp_int(r->top, s_top, s_bottom - h);
    r->right = r->left + w;
    r->bottom = r->top + h;
}

static void note_activate(int id)
{
    int old;
    if (id < 0 || id >= NOTE_COUNT || !s_notes[id].frame) return;
    if (!IsWindowVisible(s_notes[id].frame)) return;
    old = s_active;
    s_active = id;
    SetWindowPos(s_notes[id].frame, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (id != NOTE_QUICK && s_notes[NOTE_QUICK].frame &&
        IsWindowVisible(s_notes[NOTE_QUICK].frame)) {
        SetWindowPos(s_notes[NOTE_QUICK].frame, HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (old != id && old >= 0 && old < NOTE_COUNT && s_notes[old].frame)
        InvalidateRect(s_notes[old].frame, NULL, FALSE);
    InvalidateRect(s_notes[id].frame, NULL, FALSE);
}

void notes_activate(int id)
{
    note_activate(id);
}

void notes_set_visible(int id, BOOL visible)
{
    Note *n;
    wchar_t key[128], buf[8];
    if (id < 0 || id >= NOTE_COUNT) return;
    n = &s_notes[id];
    if (!n->frame) return;
    ShowWindow(n->frame, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (visible) {
        SetWindowPos(n->frame, HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        InvalidateRect(n->frame, NULL, FALSE);
    }
    StringCchPrintfW(key, 128, L"note.%s.hidden", n->key);
    StringCchPrintfW(buf, 8, L"%d", visible ? 0 : 1);
    cfg_set(key, buf);
}

BOOL notes_is_visible(int id)
{
    if (id < 0 || id >= NOTE_COUNT) return FALSE;
    return s_notes[id].frame && IsWindowVisible(s_notes[id].frame);
}

static void note_canvas_meta_load(void)
{
    const wchar_t *w, *h, *t;
    if (s_canvasMetaLoaded) return;
    s_canvasMetaLoaded = TRUE;
    w = cfg_get(L"note.canvas.w", NULL);
    h = cfg_get(L"note.canvas.h", NULL);
    t = cfg_get(L"note.canvas.top", NULL);
    if (w && h && t) {
        s_savedCanvasW = S(_wtoi(w));
        s_savedCanvasH = S(_wtoi(h));
        s_savedCanvasTop = S(_wtoi(t));
        s_hasCanvasMeta = (s_savedCanvasW > 0 && s_savedCanvasH > 0);
    }
}

static void note_canvas_meta_save(void)
{
    wchar_t buf[32];
    if (s_canvasW <= 0 || s_bottom <= s_top) return;
    StringCchPrintfW(buf, 32, L"%d", MulDiv(s_canvasW, 96, g.dpi));
    cfg_set(L"note.canvas.w", buf);
    StringCchPrintfW(buf, 32, L"%d", MulDiv(s_bottom - s_top, 96, g.dpi));
    cfg_set(L"note.canvas.h", buf);
    StringCchPrintfW(buf, 32, L"%d", MulDiv(s_top, 96, g.dpi));
    cfg_set(L"note.canvas.top", buf);
}

static void note_save(Note *n)
{
    RECT r;
    wchar_t key[128], buf[32];
    if (!n || !n->frame) return;
    note_canvas_meta_save();
    note_frame_rect_to_parent(n, &r);
    StringCchPrintfW(buf, 32, L"%d", MulDiv(r.left, 96, g.dpi));
    StringCchPrintfW(key, 128, L"note.%s.x", n->key);
    cfg_set(key, buf);
    StringCchPrintfW(buf, 32, L"%d", MulDiv(r.top, 96, g.dpi));
    StringCchPrintfW(key, 128, L"note.%s.y", n->key);
    cfg_set(key, buf);
    StringCchPrintfW(buf, 32, L"%d", MulDiv(r.right - r.left, 96, g.dpi));
    StringCchPrintfW(key, 128, L"note.%s.w", n->key);
    cfg_set(key, buf);
    StringCchPrintfW(buf, 32, L"%d", MulDiv(r.bottom - r.top, 96, g.dpi));
    StringCchPrintfW(key, 128, L"note.%s.h", n->key);
    cfg_set(key, buf);
    n->saved = 1;
}

void notes_save_all(void)
{
    int i;
    note_canvas_meta_save();
    for (i = 0; i < NOTE_COUNT; i++) note_save(&s_notes[i]);
}

static int note_edge_flags(Note *n, int x, int y)
{
    RECT rc;
    int e = edge_size(), f = 0;
    GetClientRect(n->frame, &rc);
    if (x < e) f |= 1;
    if (x > rc.right - e) f |= 2;
    if (y < e) f |= 4;
    if (y > rc.bottom - e) f |= 8;
    return f;
}

static void note_paint(Note *n, HWND hwnd)
{
    PaintBuf pb;
    RECT rc, header, accent, grip;
    HPEN pen, oldPen;
    HGDIOBJ oldBr;
    int i;
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &rc);
    FillRect(pb.mem, &rc, brush_of(CLR_BG));
    {
        HBRUSH br = CreateSolidBrush(RGB(40, 40, 42));
        HBRUSH ob = (HBRUSH)SelectObject(pb.mem, br);
        HPEN p = CreatePen(PS_SOLID, 1, RGB(40, 40, 42));
        HPEN op = (HPEN)SelectObject(pb.mem, p);
        RoundRect(pb.mem, 0, 0, rc.right, rc.bottom, S(10), S(10));
        SelectObject(pb.mem, op);
        SelectObject(pb.mem, ob);
        DeleteObject(p);
        DeleteObject(br);
    }
    header.left = 0; header.top = 0; header.right = rc.right; header.bottom = header_h();
    {
        HRGN rgn = CreateRoundRectRgn(0, 0, rc.right + 1, rc.bottom + 1, S(10), S(10));
        SelectClipRgn(pb.mem, rgn);
        FillRect(pb.mem, &header, brush_of(RGB(52, 52, 55)));
        SelectClipRgn(pb.mem, NULL);
        DeleteObject(rgn);
    }
    {
        RECT line;
        line.left = 0; line.right = rc.right; line.top = header.bottom - 1; line.bottom = header.bottom;
        FillRect(pb.mem, &line, brush_of(RGB(66, 66, 69)));
    }
    accent.left = S(9);
    accent.top = S(9);
    accent.right = accent.left + S(4);
    accent.bottom = header.bottom - S(9);
    FillRect(pb.mem, &accent, brush_of(n->accent));
    {
        RECT tr, calc, dr;
        int th, ty;
        tr.left = S(22);
        tr.right = rc.right - S(34);
        tr.top = 0;
        tr.bottom = header.bottom;
        calc = tr;
        calc.bottom = header.bottom;
        {
            HFONT oldFont = (HFONT)SelectObject(pb.mem, g.fontBold);
            DrawTextW(pb.mem, n->title, -1, &calc,
                      DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
            SelectObject(pb.mem, oldFont);
        }
        th = calc.bottom - calc.top;
        ty = (header.bottom - th) / 2;
        if (ty < 0) ty = 0;
        dr = tr;
        dr.top = ty;
        dr.bottom = ty + th;
        draw_text(pb.mem, n->title, dr, RGB(232, 232, 232), g.fontBold,
                  DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    }
    grip.left = rc.right - S(28);
    grip.right = rc.right - S(14);
    grip.top = header.bottom / 2 - S(4);
    grip.bottom = grip.top + S(1);
    for (i = 0; i < 3; i++) {
        RECT gl = grip;
        gl.top += i * S(4);
        gl.bottom = gl.top + S(1);
        FillRect(pb.mem, &gl, brush_of(RGB(140, 140, 142)));
    }
    pen = CreatePen(PS_SOLID, S(1), n->id == s_active ? n->accent : RGB(78, 78, 81));
    oldPen = (HPEN)SelectObject(pb.mem, pen);
    oldBr = SelectObject(pb.mem, GetStockObject(NULL_BRUSH));
    RoundRect(pb.mem, 0, 0, rc.right, rc.bottom, S(10), S(10));
    SelectObject(pb.mem, oldBr);
    SelectObject(pb.mem, oldPen);
    DeleteObject(pen);
    {
        HPEN g = CreatePen(PS_SOLID, S(1), RGB(105, 105, 108));
        HPEN og = (HPEN)SelectObject(pb.mem, g);
        for (i = 0; i < 3; i++) {
            int off = S(5) + i * S(4);
            MoveToEx(pb.mem, rc.right - off, rc.bottom - S(4), NULL);
            LineTo(pb.mem, rc.right - S(4), rc.bottom - off);
        }
        SelectObject(pb.mem, og);
        DeleteObject(g);
    }
    paint_end(&pb);
}

static int note_snap_move_axis(Note *self, int value, int size, BOOL isX)
{
    int threshold = S(11);
    int bestDelta = 0, bestAbs = threshold + 1;
    int canvasMax = isX ? s_canvasW : s_bottom;
    int canvasMin = isX ? 0 : s_top;
    int targets[4];
    int i, k;
    targets[0] = canvasMin;
    targets[1] = canvasMax - size;
    for (k = 0; k < 2; k++) {
        int delta = targets[k] - value;
        if (delta != 0 && abs(delta) <= threshold && abs(delta) < bestAbs) {
            bestAbs = abs(delta);
            bestDelta = delta;
        }
    }
    for (i = 0; i < NOTE_COUNT; i++) {
        RECT o;
        if (i == self->id || !s_notes[i].frame) continue;
        o = s_notes[i].rect;
        if (isX) {
            int cand[4];
            cand[0] = o.left;
            cand[1] = o.right;
            cand[2] = o.left - size;
            cand[3] = o.right - size;
            for (k = 0; k < 4; k++) {
                int delta = cand[k] - value;
                if (delta != 0 && abs(delta) <= threshold && abs(delta) < bestAbs) {
                    bestAbs = abs(delta);
                    bestDelta = delta;
                }
            }
        } else {
            int cand[4];
            cand[0] = o.top;
            cand[1] = o.bottom;
            cand[2] = o.top - size;
            cand[3] = o.bottom - size;
            for (k = 0; k < 4; k++) {
                int delta = cand[k] - value;
                if (delta != 0 && abs(delta) <= threshold && abs(delta) < bestAbs) {
                    bestAbs = abs(delta);
                    bestDelta = delta;
                }
            }
        }
    }
    return value + bestDelta;
}

static int note_snap_resize_edge(Note *self, int value, BOOL isX, BOOL lowEdge)
{
    int threshold = S(11);
    int bestDelta = 0, bestAbs = threshold + 1;
    int canvasEdge = isX ? (lowEdge ? 0 : s_canvasW) : (lowEdge ? s_top : s_bottom);
    int delta = canvasEdge - value;
    int i, k;
    if (delta != 0 && abs(delta) <= threshold && abs(delta) < bestAbs) {
        bestAbs = abs(delta);
        bestDelta = delta;
    }
    for (i = 0; i < NOTE_COUNT; i++) {
        RECT o;
        int cand[2];
        if (i == self->id || !s_notes[i].frame) continue;
        o = s_notes[i].rect;
        if (isX) { cand[0] = o.left; cand[1] = o.right; }
        else { cand[0] = o.top; cand[1] = o.bottom; }
        for (k = 0; k < 2; k++) {
            delta = cand[k] - value;
            if (delta != 0 && abs(delta) <= threshold && abs(delta) < bestAbs) {
                bestAbs = abs(delta);
                bestDelta = delta;
            }
        }
    }
    return value + bestDelta;
}

static void note_snap_rect(Note *n, RECT *r, int mode)
{
    if (mode == 16) {
        int w = r->right - r->left, h = r->bottom - r->top;
        r->left = note_snap_move_axis(n, r->left, w, TRUE);
        r->top = note_snap_move_axis(n, r->top, h, FALSE);
        r->right = r->left + w;
        r->bottom = r->top + h;
    } else {
        if (mode & 1) r->left = note_snap_resize_edge(n, r->left, TRUE, TRUE);
        if (mode & 2) r->right = note_snap_resize_edge(n, r->right, TRUE, FALSE);
        if (mode & 4) r->top = note_snap_resize_edge(n, r->top, FALSE, TRUE);
        if (mode & 8) r->bottom = note_snap_resize_edge(n, r->bottom, FALSE, FALSE);
    }
}

static void note_set_rect(Note *n, RECT *r)
{
    RECT old = n->rect;
    note_clamp_rect(n, r);
    n->rect = *r;
    SetWindowPos(n->frame, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(GetParent(n->frame), &old, FALSE);
}

static LRESULT CALLBACK note_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Note *n = note_by_hwnd(hwnd);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (n) note_paint(n, hwnd);
        return 0;
    case WM_SIZE:
        if (n) {
            note_child_layout(n);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_PARENTNOTIFY:
        if (n && (LOWORD(wp) == WM_LBUTTONDOWN || LOWORD(wp) == WM_RBUTTONDOWN)) {
            note_activate(n->id);
        }
        break;
    case WM_NOTIFY:
        return SendMessageW(GetParent(hwnd), WM_NOTIFY, wp, lp);
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        int flags;
        if (!n) return 0;
        note_activate(n->id);
        flags = note_edge_flags(n, x, y);
        if (flags) {
            n->mode = flags;
        } else if (y < header_h()) {
            n->mode = 16;
        } else {
            return 0;
        }
        n->dragging = 1;
        n->moved = FALSE;
        GetCursorPos(&n->startCursor);
        note_frame_rect_to_parent(n, &n->startRect);
        SetCapture(hwnd);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (n && n->dragging) {
            POINT pt;
            RECT r = n->startRect;
            int dx, dy;
            GetCursorPos(&pt);
            dx = pt.x - n->startCursor.x;
            dy = pt.y - n->startCursor.y;
            if (dx || dy) n->moved = TRUE;
            if (n->mode == 16) {
                r.left += dx; r.right += dx;
                r.top += dy; r.bottom += dy;
            } else {
                if (n->mode & 1) r.left += dx;
                if (n->mode & 2) r.right += dx;
                if (n->mode & 4) r.top += dy;
                if (n->mode & 8) r.bottom += dy;
                if (r.right - r.left < note_min_w(n)) {
                    int mw = note_min_w(n);
                    if (n->mode & 1) r.left = r.right - mw;
                    else r.right = r.left + mw;
                }
                if (r.bottom - r.top < note_min_h(n)) {
                    int mh = note_min_h(n);
                    if (n->mode & 4) r.top = r.bottom - mh;
                    else r.bottom = r.top + mh;
                }
            }
            {
                RECT old = n->rect;
                note_snap_rect(n, &r, n->mode);
                note_set_rect(n, &r);
                if (old.left != r.left || old.top != r.top || old.right != r.right || old.bottom != r.bottom) {
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (n && n->dragging) {
            n->dragging = 0;
            ReleaseCapture();
            if (n->moved) note_save(n);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (n) n->dragging = 0;
        return 0;
    case WM_SETCURSOR: {
        POINT pt;
        int flags;
        if (!n) break;
        GetCursorPos(&pt);
        ScreenToClient(hwnd, &pt);
        flags = note_edge_flags(n, pt.x, pt.y);
        if ((flags & 1) && (flags & 4)) SetCursor(LoadCursorW(NULL, IDC_SIZENWSE));
        else if ((flags & 2) && (flags & 4)) SetCursor(LoadCursorW(NULL, IDC_SIZENESW));
        else if ((flags & 1) && (flags & 8)) SetCursor(LoadCursorW(NULL, IDC_SIZENESW));
        else if ((flags & 2) && (flags & 8)) SetCursor(LoadCursorW(NULL, IDC_SIZENWSE));
        else if (flags & 3) SetCursor(LoadCursorW(NULL, IDC_SIZEWE));
        else if (flags & 12) SetCursor(LoadCursorW(NULL, IDC_SIZENS));
        else if (pt.y < header_h()) SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
        else SetCursor(LoadCursorW(NULL, IDC_ARROW));
        return TRUE;
    }
    case WM_CLOSE:
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

BOOL notes_register(HINSTANCE inst)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = note_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = NOTE_CLASS;
    return RegisterClassExW(&wc) != 0;
}

HWND notes_create(HWND parent, int id, const wchar_t *key, const wchar_t *title, COLORREF accent)
{
    wchar_t k[128];
    const wchar_t *sx, *sy, *sw, *sh;
    RECT r;
    Note *n;
    if (id < 0 || id >= NOTE_COUNT) return NULL;
    note_canvas_meta_load();
    n = &s_notes[id];
    memset(n, 0, sizeof(*n));
    n->id = id;
    n->key = key;
    n->title = title;
    n->accent = accent;
    n->minW = S(200);
    n->minH = S(220);
    switch (id) {
    case NOTE_TREE: n->minW = S(200); n->minH = S(240); break;
    case NOTE_CONTENT: n->minW = S(360); n->minH = S(260); break;
    case NOTE_PREVIEW: n->minW = S(280); n->minH = S(200); break;
    case NOTE_META: n->minW = S(300); n->minH = S(230); break;
    case NOTE_FILTER: n->minW = S(320); n->minH = S(280); break;
    case NOTE_QUICK: n->minW = S(260); n->minH = S(170); break;
    }
    StringCchPrintfW(k, 128, L"note.%s.x", key);
    sx = cfg_get(k, NULL);
    StringCchPrintfW(k, 128, L"note.%s.y", key);
    sy = cfg_get(k, NULL);
    StringCchPrintfW(k, 128, L"note.%s.w", key);
    sw = cfg_get(k, NULL);
    StringCchPrintfW(k, 128, L"note.%s.h", key);
    sh = cfg_get(k, NULL);
    if (sx && sy && sw && sh) {
        r.left = S(_wtoi(sx));
        r.top = S(_wtoi(sy));
        r.right = r.left + S(_wtoi(sw));
        r.bottom = r.top + S(_wtoi(sh));
        n->saved = 1;
    } else {
        r.left = S(20);
        r.top = S(60);
        r.right = r.left + n->minW;
        r.bottom = r.top + n->minH;
        n->saved = 0;
    }
    n->rect = r;
    n->frame = CreateWindowExW(0, NOTE_CLASS, title,
        WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
        r.left, r.top, r.right - r.left, r.bottom - r.top,
        parent, (HMENU)(INT_PTR)(id + 1), g.inst, NULL);
    if (!n->frame) return NULL;
    SetWindowLongPtrW(n->frame, GWLP_USERDATA, (LONG_PTR)id);
    {
        wchar_t hk[128];
        StringCchPrintfW(hk, 128, L"note.%s.hidden", key);
        if (_wtoi(cfg_get(hk, L"0"))) ShowWindow(n->frame, SW_HIDE);
    }
    return n->frame;
}

void notes_attach(int id, HWND child)
{
    Note *n;
    if (id < 0 || id >= NOTE_COUNT) return;
    n = &s_notes[id];
    n->child = child;
    if (child) note_child_layout(n);
}

static void note_default_rect(int id, RECT *r)
{
    int gap = S(8);
    int leftW = S(260);
    int rightW = S(340);
    int canvasH = s_bottom - s_top;
    int rightX = s_canvasW - rightW - gap;
    switch (id) {
    case NOTE_TREE:
        r->left = gap;
        r->top = s_top + gap;
        r->right = r->left + leftW;
        r->bottom = s_bottom - gap;
        break;
    case NOTE_CONTENT:
        r->left = gap + leftW + gap;
        r->top = s_top + gap;
        r->right = rightX - gap;
        r->bottom = s_bottom - gap;
        break;
    case NOTE_PREVIEW:
        r->left = rightX;
        r->top = s_top + gap;
        r->right = s_canvasW - gap;
        r->bottom = r->top + S(240);
        break;
    case NOTE_META:
        r->left = rightX;
        r->top = s_notes[NOTE_PREVIEW].rect.bottom + gap;
        r->right = s_canvasW - gap;
        r->bottom = r->top + S(220);
        break;
    case NOTE_FILTER:
        r->left = rightX;
        r->top = s_notes[NOTE_META].rect.bottom + gap;
        r->right = s_canvasW - gap;
        r->bottom = s_bottom - gap;
        break;
    case NOTE_QUICK:
        r->left = rightX;
        r->right = s_canvasW - gap;
        r->bottom = s_bottom - gap;
        r->top = r->bottom - S(190);
        if (s_notes[NOTE_FILTER].frame) {
            RECT *f = &s_notes[NOTE_FILTER].rect;
            int nb = r->top - gap;
            if (nb - f->top >= note_min_h(&s_notes[NOTE_FILTER])) {
                f->bottom = nb;
                SetWindowPos(s_notes[NOTE_FILTER].frame, NULL, f->left, f->top,
                             f->right - f->left, f->bottom - f->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        break;
    default:
        break;
    }
    if (r->right - r->left < note_min_w(&s_notes[id])) r->right = r->left + note_min_w(&s_notes[id]);
    if (r->bottom - r->top < note_min_h(&s_notes[id])) r->bottom = r->top + note_min_h(&s_notes[id]);
    (void)canvasH;
}

void notes_layout(int clientW, int clientH, int top, int bottom)
{
    int i;
    int oldW, oldH, oldTop;
    BOOL hadLayout;
    if (clientW < S(200) || bottom - top < S(120)) return;
    for (i = 0; i < NOTE_COUNT; i++) if (!s_notes[i].frame) return;
    oldW = s_canvasW;
    oldH = s_bottom - s_top;
    oldTop = s_top;
    hadLayout = s_initialized && oldW > 0 && oldH > 0;
    s_canvasW = clientW;
    s_canvasH = clientH;
    s_top = top;
    s_bottom = bottom;
    if (!s_initialized) {
        BOOL canScale = s_hasCanvasMeta && s_savedCanvasW > 0 && s_savedCanvasH > 0;
        double sx;
        double sy;
        if (canScale) {
            s_designW = s_savedCanvasW;
            s_designH = s_savedCanvasH;
        } else {
            s_designW = s_canvasW;
            s_designH = s_bottom - s_top;
        }
        sx = canScale ? (double)s_canvasW / (double)s_savedCanvasW : 1.0;
        sy = canScale ? (double)(s_bottom - s_top) / (double)s_savedCanvasH : 1.0;
        for (i = 0; i < NOTE_COUNT; i++) {
            RECT r;
            if (s_notes[i].saved && canScale) {
                int relY, nx, ny, nw, nh;
                r = s_notes[i].rect;
                relY = r.top - s_savedCanvasTop;
                nw = (int)((r.right - r.left) * sx);
                nh = (int)((r.bottom - r.top) * sy);
                nx = (int)(r.left * sx);
                ny = s_top + (int)(relY * sy);
                r.left = nx; r.top = ny;
                r.right = nx + nw; r.bottom = ny + nh;
            } else {
                if (s_notes[i].saved) s_notes[i].saved = 0;
                note_default_rect(i, &r);
            }
            note_clamp_rect(&s_notes[i], &r);
            s_notes[i].rect = r;
        }
        s_initialized = TRUE;
    } else {
        if (hadLayout && (oldW != clientW || oldH != bottom - top)) {
            double sx = (double)clientW / (double)oldW;
            double sy = (double)(bottom - top) / (double)oldH;
            for (i = 0; i < NOTE_COUNT; i++) {
                RECT r = s_notes[i].rect;
                int relY = r.top - oldTop;
                int nw = (int)((r.right - r.left) * sx);
                int nh = (int)((r.bottom - r.top) * sy);
                int nx = (int)(r.left * sx);
                int ny = top + (int)(relY * sy);
                r.left = nx; r.top = ny;
                r.right = nx + nw; r.bottom = ny + nh;
                if (nw < note_min_w(&s_notes[i])) r.right = r.left + note_min_w(&s_notes[i]);
                if (nh < note_min_h(&s_notes[i])) r.bottom = r.top + note_min_h(&s_notes[i]);
                s_notes[i].rect = r;
            }
        }
        for (i = 0; i < NOTE_COUNT; i++) {
            RECT r = s_notes[i].rect;
            note_clamp_rect(&s_notes[i], &r);
            s_notes[i].rect = r;
        }
    }
    for (i = 0; i < NOTE_COUNT; i++) {
        Note *n = &s_notes[i];
        SetWindowPos(n->frame, NULL, n->rect.left, n->rect.top,
                     n->rect.right - n->rect.left, n->rect.bottom - n->rect.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(n->frame, SW_SHOWNA);
    }
}

void notes_reset_layout(void)
{
    int i;
    if (s_canvasW <= 0) return;
    s_initialized = FALSE;
    for (i = 0; i < NOTE_COUNT; i++) s_notes[i].saved = 0;
    s_designW = s_canvasW;
    s_designH = s_bottom - s_top;
    notes_layout(s_canvasW, s_canvasH, s_top, s_bottom);
    notes_save_all();
}
