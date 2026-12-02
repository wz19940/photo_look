#include "app.h"
#include <math.h>
#include <wctype.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) { MessageBoxW(NULL, L"内存不足。", PB_APPNAME, MB_ICONERROR); ExitProcess(1); }
    return p;
}

void *xcalloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) { MessageBoxW(NULL, L"内存不足。", PB_APPNAME, MB_ICONERROR); ExitProcess(1); }
    return p;
}

void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) { MessageBoxW(NULL, L"内存不足。", PB_APPNAME, MB_ICONERROR); ExitProcess(1); }
    return q;
}

void xfree(void *p)
{
    if (p) free(p);
}

wchar_t *xwcsdup(const wchar_t *s)
{
    size_t n;
    wchar_t *p;
    if (!s) return NULL;
    n = wcslen(s) + 1;
    p = (wchar_t *)xmalloc(n * sizeof(wchar_t));
    memcpy(p, s, n * sizeof(wchar_t));
    return p;
}

void str_copy(wchar_t *dst, int cap, const wchar_t *src)
{
    if (cap <= 0) return;
    if (!src) { dst[0] = 0; return; }
    lstrcpynW(dst, src, cap);
    dst[cap - 1] = 0;
}

void str_append(wchar_t *dst, int cap, const wchar_t *src)
{
    int n;
    if (cap <= 0 || !src) return;
    n = lstrlenW(dst);
    if (n >= cap - 1) return;
    lstrcpynW(dst + n, src, cap - n);
    dst[cap - 1] = 0;
}

int str_ieq(const wchar_t *a, const wchar_t *b)
{
    if (!a || !b) return a == b;
    return _wcsicmp(a, b) == 0;
}

int str_icontains(const wchar_t *hay, const wchar_t *needle)
{
    if (!hay || !needle) return 0;
    if (!needle[0]) return 1;
    return StrStrIW(hay, needle) != NULL;
}

unsigned __int64 hash64(const wchar_t *s)
{
    unsigned __int64 h = 1469598103934665603ULL;
    if (!s) return h;
    while (*s) {
        h ^= (unsigned __int64)(unsigned short)*s;
        h *= 1099511628211ULL;
        s++;
    }
    return h;
}

unsigned __int64 hash_path(const wchar_t *s)
{
    unsigned __int64 h = 1469598103934665603ULL;
    if (!s) return h;
    while (*s) {
        wchar_t c = (wchar_t)towlower(*s);
        h ^= (unsigned __int64)(unsigned short)c;
        h *= 1099511628211ULL;
        s++;
    }
    return h;
}

void path_join(wchar_t *out, int cap, const wchar_t *dir, const wchar_t *name)
{
    int n;
    if (!dir || !dir[0]) { str_copy(out, cap, name); return; }
    str_copy(out, cap, dir);
    n = lstrlenW(out);
    if (n > 0 && out[n - 1] != L'\\' && out[n - 1] != L'/') str_append(out, cap, L"\\");
    str_append(out, cap, name ? name : L"");
    out[cap - 1] = 0;
}

const wchar_t *path_basename(const wchar_t *path)
{
    const wchar_t *p, *slash = path;
    if (!path) return L"";
    for (p = path; *p; p++) {
        if (*p == L'\\' || *p == L'/') slash = p + 1;
    }
    return slash;
}

void path_ext_of(const wchar_t *path, wchar_t *out, int cap)
{
    const wchar_t *base, *dot = NULL, *p;
    out[0] = 0;
    if (!path) return;
    base = path_basename(path);
    for (p = base; *p; p++) {
        if (*p == L'.') dot = p;
    }
    if (dot && dot != base) {
        str_copy(out, cap, dot + 1);
        CharLowerBuffW(out, lstrlenW(out));
    }
}

void path_parent_of(wchar_t *path)
{
    int n, i;
    if (!path) return;
    n = lstrlenW(path);
    while (n > 1 && (path[n - 1] == L'\\' || path[n - 1] == L'/')) n--;
    path[n] = 0;
    for (i = n - 1; i >= 0; i--) {
        if (path[i] == L'\\' || path[i] == L'/') {
            if (i == 2 && path[1] == L':') { path[3] = 0; return; }
            path[i] = 0;
            return;
        }
    }
    path[0] = 0;
}

void path_trim_slash(wchar_t *path)
{
    int n = lstrlenW(path);
    while (n > 3 && (path[n - 1] == L'\\' || path[n - 1] == L'/')) { path[n - 1] = 0; n--; }
}

int path_ieq(const wchar_t *a, const wchar_t *b)
{
    return _wcsicmp(a ? a : L"", b ? b : L"") == 0;
}

int path_is_sub(const wchar_t *child, const wchar_t *parent)
{
    wchar_t c[PB_MAX_PATH], p[PB_MAX_PATH];
    int n;
    if (!child || !parent) return 0;
    str_copy(c, PB_MAX_PATH, child);
    str_copy(p, PB_MAX_PATH, parent);
    path_trim_slash(c);
    path_trim_slash(p);
    if (!p[0]) return 0;
    n = lstrlenW(p);
    if (_wcsnicmp(c, p, n) != 0) return 0;
    if (c[n] == 0) return 1;
    if (c[n] == L'\\' || c[n] == L'/') return 1;
    return 0;
}

BOOL file_exists_w(const wchar_t *path)
{
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL dir_exists_w(const wchar_t *path)
{
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL ensure_dir_w(const wchar_t *path)
{
    int hr;
    if (!path || !path[0]) return FALSE;
    if (dir_exists_w(path)) return TRUE;
    hr = SHCreateDirectoryExW(NULL, path, NULL);
    return hr == ERROR_SUCCESS || hr == ERROR_ALREADY_EXISTS || dir_exists_w(path);
}

BOOL ensure_parent_dir(const wchar_t *path)
{
    wchar_t tmp[PB_MAX_PATH];
    str_copy(tmp, PB_MAX_PATH, path);
    path_parent_of(tmp);
    if (!tmp[0]) return TRUE;
    return ensure_dir_w(tmp);
}

void unique_path(const wchar_t *path, wchar_t *out, int cap)
{
    wchar_t dir[PB_MAX_PATH], base[512], ext[64], name[600], candidate[PB_MAX_PATH];
    int i;
    if (!file_exists_w(path) && !dir_exists_w(path)) { str_copy(out, cap, path); return; }
    str_copy(dir, PB_MAX_PATH, path);
    path_parent_of(dir);
    str_copy(base, 512, path_basename(path));
    path_ext_of(base, ext, 64);
    if (ext[0]) {
        int bl = lstrlenW(base), el = lstrlenW(ext);
        if (bl > el + 1) base[bl - el - 1] = 0;
    }
    for (i = 2; i < 10000; i++) {
        if (ext[0]) StringCchPrintfW(name, 600, L"%s (%d).%s", base, i, ext);
        else StringCchPrintfW(name, 600, L"%s (%d)", base, i);
        path_join(candidate, PB_MAX_PATH, dir, name);
        if (!file_exists_w(candidate) && !dir_exists_w(candidate)) {
            str_copy(out, cap, candidate);
            return;
        }
    }
    str_copy(out, cap, path);
}

void format_size(LONGLONG size, wchar_t *out, int cap)
{
    unsigned long long s = (unsigned long long)(size < 0 ? 0 : size);
    unsigned long long unit, tenths;
    const wchar_t *suffix;
    if (s < 1024ULL) {
        StringCchPrintfW(out, cap, L"%llu B", s);
        return;
    }
    if (s < 1024ULL * 1024ULL) { unit = 1024ULL; suffix = L"KB"; }
    else if (s < 1024ULL * 1024ULL * 1024ULL) { unit = 1024ULL * 1024ULL; suffix = L"MB"; }
    else { unit = 1024ULL * 1024ULL * 1024ULL; suffix = L"GB"; }
    tenths = (s * 10ULL + unit / 2ULL) / unit;
    StringCchPrintfW(out, cap, L"%llu.%llu %s", tenths / 10ULL, tenths % 10ULL, suffix);
}

void format_date(FILETIME ft, wchar_t *out, int cap)
{
    FILETIME local;
    SYSTEMTIME st;
    if (ft.dwLowDateTime == 0 && ft.dwHighDateTime == 0) { StringCchPrintfW(out, cap, L"—"); return; }
    FileTimeToLocalFileTime(&ft, &local);
    if (!FileTimeToSystemTime(&local, &st)) { StringCchPrintfW(out, cap, L"—"); return; }
    StringCchPrintfW(out, cap, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
}

void format_datetime(FILETIME ft, wchar_t *out, int cap)
{
    FILETIME local;
    SYSTEMTIME st;
    if (ft.dwLowDateTime == 0 && ft.dwHighDateTime == 0) { StringCchPrintfW(out, cap, L"—"); return; }
    FileTimeToLocalFileTime(&ft, &local);
    if (!FileTimeToSystemTime(&local, &st)) { StringCchPrintfW(out, cap, L"—"); return; }
    StringCchPrintfW(out, cap, L"%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
}

int is_image_ext(const wchar_t *ext)
{
    static const wchar_t *list[] = {
        L"jpg", L"jpeg", L"jpe", L"jfif", L"png", L"apng", L"gif", L"bmp",
        L"tif", L"tiff", L"webp", L"heic", L"heif", L"avif", L"jxl",
        L"psd", L"psb", L"ai", L"pdf",
        L"cr2", L"cr3", L"nef", L"arw", L"dng", L"orf", L"rw2", L"raf",
        L"srw", L"pef", L"x3f", L"mrw", L"nrw", L"rwl", L"raw", L"3fr",
        NULL
    };
    int i;
    if (!ext || !ext[0]) return 0;
    for (i = 0; list[i]; i++) {
        if (_wcsicmp(ext, list[i]) == 0) return 1;
    }
    return 0;
}

int is_video_ext(const wchar_t *ext)
{
    static const wchar_t *list[] = {
        L"mp4", L"m4v", L"mov", L"avi", L"wmv", L"mkv", L"webm",
        L"mpg", L"mpeg", L"m2ts", L"mts", L"3gp", L"3g2",
        L"ogv", L"flv", L"f4v", L"asf", L"rm", L"rmvb", L"vob",
        NULL
    };
    int i;
    if (!ext || !ext[0]) return 0;
    for (i = 0; list[i]; i++) {
        if (_wcsicmp(ext, list[i]) == 0) return 1;
    }
    return 0;
}

int ext_group(const wchar_t *ext)
{
    if (!ext || !ext[0]) return 6;
    if (is_video_ext(ext)) return 7;
    if (!_wcsicmp(ext, L"jpg") || !_wcsicmp(ext, L"jpeg") || !_wcsicmp(ext, L"jpe") || !_wcsicmp(ext, L"jfif")) return 1;
    if (!_wcsicmp(ext, L"cr2") || !_wcsicmp(ext, L"cr3") || !_wcsicmp(ext, L"nef") ||
        !_wcsicmp(ext, L"arw") || !_wcsicmp(ext, L"dng") || !_wcsicmp(ext, L"orf") ||
        !_wcsicmp(ext, L"rw2") || !_wcsicmp(ext, L"raf") || !_wcsicmp(ext, L"srw") ||
        !_wcsicmp(ext, L"pef") || !_wcsicmp(ext, L"x3f") || !_wcsicmp(ext, L"mrw") ||
        !_wcsicmp(ext, L"nrw") || !_wcsicmp(ext, L"rwl") || !_wcsicmp(ext, L"raw") ||
        !_wcsicmp(ext, L"3fr")) return 2;
    if (!_wcsicmp(ext, L"png") || !_wcsicmp(ext, L"apng")) return 3;
    if (!_wcsicmp(ext, L"psd") || !_wcsicmp(ext, L"psb")) return 4;
    if (!_wcsicmp(ext, L"pdf")) return 5;
    return 6;
}

int clamp_int(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void sanitize_filename(wchar_t *name)
{
    wchar_t *p;
    int n;
    for (p = name; *p; p++) {
        if (*p == L'\\' || *p == L'/' || *p == L':' || *p == L'*' ||
            *p == L'?' || *p == L'"' || *p == L'<' || *p == L'>' || *p == L'|') {
            *p = L'_';
        }
    }
    while (name[0] == L' ' || name[0] == L'.') {
        n = lstrlenW(name);
        memmove(name, name + 1, n * sizeof(wchar_t));
    }
    while ((n = lstrlenW(name)) > 0 && (name[n - 1] == L' ' || name[n - 1] == L'.')) name[n - 1] = 0;
}

BOOL is_protected_path(const wchar_t *path)
{
    wchar_t win[PB_MAX_PATH], pf[PB_MAX_PATH], pf86[PB_MAX_PATH], pd[PB_MAX_PATH];
    if (!path) return TRUE;
    if (GetWindowsDirectoryW(win, PB_MAX_PATH) > 0 && path_is_sub(path, win)) return TRUE;
    GetEnvironmentVariableW(L"ProgramFiles", pf, PB_MAX_PATH);
    GetEnvironmentVariableW(L"ProgramFiles(x86)", pf86, PB_MAX_PATH);
    GetEnvironmentVariableW(L"ProgramData", pd, PB_MAX_PATH);
    if (pf[0] && path_is_sub(path, pf)) return TRUE;
    if (pf86[0] && path_is_sub(path, pf86)) return TRUE;
    if (pd[0] && path_is_sub(path, pd)) return TRUE;
    if (path_is_sub(path, L"C:\\Windows")) return TRUE;
    return FALSE;
}

void upcase_ext(wchar_t *s)
{
    if (s) CharUpperBuffW(s, lstrlenW(s));
}

void app_log(const wchar_t *fmt, ...)
{
    wchar_t msg[2048];
    va_list ap;
    FILE *f;
    SYSTEMTIME st;
    va_start(ap, fmt);
    StringCchVPrintfW(msg, 2048, fmt, ap);
    va_end(ap);
    OutputDebugStringW(msg);
    OutputDebugStringW(L"\n");
    if (!g.logPath[0]) return;
    f = _wfopen(g.logPath, L"a, ccs=UTF-8");
    if (!f) return;
    GetLocalTime(&st);
    fwprintf(f, L"[%04d-%02d-%02d %02d:%02d:%02d] %s\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
    fclose(f);
}

/* ------------------------- GDI ------------------------- */

typedef struct {
    HWND hwnd;
    HDC mem;
    HBITMAP bmp;
    HBITMAP old;
    int w, h;
} BufCache;

static BufCache s_bufs[24];

static void buf_release(BufCache *b)
{
    if (!b->mem) return;
    SelectObject(b->mem, b->old);
    DeleteObject(b->bmp);
    DeleteDC(b->mem);
    memset(b, 0, sizeof(*b));
}

void paint_release_window(HWND hwnd)
{
    int i;
    for (i = 0; i < 24; i++) {
        if (s_bufs[i].hwnd == hwnd) buf_release(&s_bufs[i]);
    }
}

void paint_release_all(void)
{
    int i;
    for (i = 0; i < 24; i++) buf_release(&s_bufs[i]);
}

void paint_begin(HWND hwnd, PaintBuf *pb)
{
    RECT rc;
    int w, h, i, slot = -1;
    BufCache *b = NULL;
    pb->hwnd = hwnd;
    GetClientRect(hwnd, &rc);
    pb->rc = rc;
    pb->hdc = BeginPaint(hwnd, &pb->ps);
    w = rc.right - rc.left > 0 ? rc.right - rc.left : 1;
    h = rc.bottom - rc.top > 0 ? rc.bottom - rc.top : 1;
    for (i = 0; i < 24; i++) {
        if (s_bufs[i].hwnd == hwnd) {
            slot = i;
            if (s_bufs[i].w != w || s_bufs[i].h != h) {
                buf_release(&s_bufs[i]);
            } else {
                b = &s_bufs[i];
            }
            break;
        }
    }
    if (!b) {
        if (slot < 0) {
            for (i = 0; i < 24; i++) {
                if (!s_bufs[i].hwnd) { slot = i; break; }
            }
            if (slot < 0) { slot = 0; buf_release(&s_bufs[0]); }
        }
        b = &s_bufs[slot];
        b->hwnd = hwnd;
        b->w = w;
        b->h = h;
        b->mem = CreateCompatibleDC(pb->hdc);
        b->bmp = CreateCompatibleBitmap(pb->hdc, w, h);
        b->old = (HBITMAP)SelectObject(b->mem, b->bmp);
    }
    pb->mem = b->mem;
    pb->bmp = b->bmp;
    pb->old = NULL;
    (void)slot;
}

void paint_end(PaintBuf *pb)
{
    BitBlt(pb->hdc, 0, 0, pb->rc.right - pb->rc.left, pb->rc.bottom - pb->rc.top, pb->mem, 0, 0, SRCCOPY);
    EndPaint(pb->hwnd, &pb->ps);
}

HBRUSH brush_of(COLORREF c)
{
    static COLORREF colors[64];
    static HBRUSH brushes[64];
    static int count = 0;
    int i;
    for (i = 0; i < count; i++) {
        if (colors[i] == c) return brushes[i];
    }
    if (count < 64) {
        colors[count] = c;
        brushes[count] = CreateSolidBrush(c);
        return brushes[count++];
    }
    return (HBRUSH)GetStockObject(DC_BRUSH);
}

HPEN pen_of(COLORREF c, int width)
{
    static COLORREF colors[32];
    static int widths[32];
    static HPEN pens[32];
    static int count = 0;
    int i;
    for (i = 0; i < count; i++) {
        if (colors[i] == c && widths[i] == width) return pens[i];
    }
    if (count < 32) {
        colors[count] = c;
        widths[count] = width;
        pens[count] = CreatePen(PS_SOLID, width < 1 ? 1 : width, c);
        return pens[count++];
    }
    return (HPEN)GetStockObject(BLACK_PEN);
}

void draw_star(HDC hdc, int cx, int cy, int r, BOOL filled, COLORREF color)
{
    POINT pts[10];
    int i;
    double angle;
    HPEN pen, oldPen;
    HBRUSH brush, oldBrush;
    for (i = 0; i < 10; i++) {
        double rad = (i % 2 == 0) ? (double)r : (double)r * 0.42;
        angle = -M_PI / 2.0 + (double)i * M_PI / 5.0;
        pts[i].x = cx + (LONG)(cos(angle) * rad);
        pts[i].y = cy + (LONG)(sin(angle) * rad);
    }
    pen = pen_of(color, 1);
    brush = filled ? brush_of(color) : (HBRUSH)GetStockObject(NULL_BRUSH);
    oldPen = (HPEN)SelectObject(hdc, pen);
    oldBrush = (HBRUSH)SelectObject(hdc, brush);
    Polygon(hdc, pts, 10);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
}

void draw_round_rect(HDC hdc, RECT rc, int radius, COLORREF fill, COLORREF border)
{
    HPEN pen = pen_of(border, 1);
    HBRUSH brush = brush_of(fill);
    HPEN oldPen = (HPEN)SelectObject(hdc, pen);
    HBRUSH oldBrush = (HBRUSH)SelectObject(hdc, brush);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
}

void draw_text(HDC hdc, const wchar_t *text, RECT rc, COLORREF color, HFONT font, UINT flags)
{
    HFONT old = NULL;
    if (font) old = (HFONT)SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);
    DrawTextW(hdc, text ? text : L"", -1, &rc, flags | DT_NOPREFIX);
    if (old) SelectObject(hdc, old);
}

void draw_badge_dot(HDC hdc, int cx, int cy, int r, int colorIndex, BOOL selected)
{
    COLORREF fill = CLR_GRAYLABEL;
    HBRUSH br;
    HPEN pen, oldPen;
    HBRUSH oldBr;
    switch (colorIndex) {
    case COLOR_RED: fill = CLR_RED; break;
    case COLOR_YELLOW: fill = CLR_YELLOW; break;
    case COLOR_GREEN: fill = CLR_GREEN; break;
    case COLOR_BLUE: fill = CLR_BLUE; break;
    case COLOR_PURPLE: fill = CLR_PURPLE; break;
    default: fill = CLR_GRAYLABEL; break;
    }
    br = brush_of(fill);
    pen = pen_of(selected ? RGB(255, 255, 255) : RGB(20, 20, 20), selected ? 2 : 1);
    oldPen = (HPEN)SelectObject(hdc, pen);
    oldBr = (HBRUSH)SelectObject(hdc, br);
    Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBr);
}
