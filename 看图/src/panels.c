#include "app.h"

#define PREVIEW_CLASS L"PBPreview"
#define META_CLASS    L"PBMeta"
#define FILTER_CLASS  L"PBFilter"

static int S(int v) { return MulDiv(v, g.dpi, 96); }

/* ========================= 预览面板（1-4 张） ========================= */

typedef struct {
    HBITMAP bmp;
    int w, h;
    wchar_t path[PB_MAX_PATH];
    double zoom;
    int panX, panY;
    double fit;
    BOOL loading;
    BOOL failed;
    BOOL isVideo;
    unsigned cacheGen;  /* 位图所属的预览缓存代，刷新后旧的位图不再回填 */
    int rot;            /* 顺时针旋转 90° 的次数（0..3） */
    HBITMAP rotBmp;     /* 旋转后的位图缓存 */
    int rotW, rotH;
} PreviewPane;

static PreviewPane s_pv[4];
static int s_pvCount = 0;
static int s_pvFocus = -1;
static int s_pvHover = -1;
static int s_pvBtnHover = -1;   /* 索引*2：0=左旋转，1=右旋转 */
static int s_pvSelectedTotal = 0;
static unsigned s_pvGen = 0;
static int s_pvPanning = 0;
static POINT s_pvPanStart;
static int s_pvPanOriginX, s_pvPanOriginY;
static int s_pvHoverTracked = 0;

/* 预览缓存：预加载后面几张，并保留最近看过的图片，重复点击无需重解码 */
#define PREVIEW_PRELOAD_MAX 14   /* 10 张预热 + 最近看过的图片 */
#define PREVIEW_WINDOW 10
#define PREVIEW_SLOT_PRELOAD (-100)
typedef struct {
    wchar_t path[PB_MAX_PATH];
    HBITMAP bmp;
    int w, h;
} PreloadItem;
static PreloadItem s_preCache[PREVIEW_PRELOAD_MAX];
static int s_preCacheCount = 0;
static wchar_t s_prePending[PREVIEW_PRELOAD_MAX][PB_MAX_PATH];
static int s_prePendingCount = 0;
static unsigned s_preGen = 0;

static void pre_cache_clear(void)
{
    int i;
    for (i = 0; i < s_preCacheCount; i++) {
        if (s_preCache[i].bmp) DeleteObject(s_preCache[i].bmp);
        s_preCache[i].bmp = NULL;
    }
    s_preCacheCount = 0;
}

static BOOL pre_cache_has(const wchar_t *path)
{
    int i;
    for (i = 0; i < s_preCacheCount; i++)
        if (_wcsicmp(s_preCache[i].path, path) == 0) return TRUE;
    return FALSE;
}

static HBITMAP pre_cache_take(const wchar_t *path, int *w, int *h)
{
    int i;
    for (i = 0; i < s_preCacheCount; i++) {
        if (_wcsicmp(s_preCache[i].path, path) == 0) {
            HBITMAP bmp = s_preCache[i].bmp;
            *w = s_preCache[i].w;
            *h = s_preCache[i].h;
            memmove(&s_preCache[i], &s_preCache[i + 1],
                    (size_t)(s_preCacheCount - i - 1) * sizeof(PreloadItem));
            s_preCacheCount--;
            memset(&s_preCache[s_preCacheCount], 0, sizeof(PreloadItem));
            return bmp;
        }
    }
    return NULL;
}

static void pre_cache_put(const wchar_t *path, HBITMAP bmp, int w, int h)
{
    int i;
    if (!bmp) return;
    for (i = 0; i < s_preCacheCount; i++) {
        if (_wcsicmp(s_preCache[i].path, path) == 0) {
            if (s_preCache[i].bmp) DeleteObject(s_preCache[i].bmp);
            s_preCache[i].bmp = bmp;
            s_preCache[i].w = w;
            s_preCache[i].h = h;
            return;
        }
    }
    if (s_preCacheCount >= PREVIEW_PRELOAD_MAX) {
        if (s_preCache[0].bmp) DeleteObject(s_preCache[0].bmp);
        memmove(&s_preCache[0], &s_preCache[1],
                (size_t)(s_preCacheCount - 1) * sizeof(PreloadItem));
        s_preCacheCount--;
    }
    str_copy(s_preCache[s_preCacheCount].path, PB_MAX_PATH, path);
    s_preCache[s_preCacheCount].bmp = bmp;
    s_preCache[s_preCacheCount].w = w;
    s_preCache[s_preCacheCount].h = h;
    s_preCacheCount++;
}

static BOOL pre_pending_has(const wchar_t *path)
{
    int i;
    for (i = 0; i < s_prePendingCount; i++)
        if (_wcsicmp(s_prePending[i], path) == 0) return TRUE;
    return FALSE;
}

static void pre_pending_add(const wchar_t *path)
{
    if (s_prePendingCount >= PREVIEW_PRELOAD_MAX || pre_pending_has(path)) return;
    str_copy(s_prePending[s_prePendingCount], PB_MAX_PATH, path);
    s_prePendingCount++;
}

static void pre_pending_remove(const wchar_t *path)
{
    int i;
    for (i = 0; i < s_prePendingCount; i++) {
        if (_wcsicmp(s_prePending[i], path) == 0) {
            memmove(&s_prePending[i], &s_prePending[i + 1],
                    (size_t)(s_prePendingCount - i - 1) * PB_MAX_PATH * sizeof(wchar_t));
            s_prePendingCount--;
            return;
        }
    }
}

static BOOL view_has_path(const wchar_t *path)
{
    int i;
    for (i = 0; i < g.viewCount; i++) {
        if (g.view[i] && _wcsicmp(g.view[i]->path, path) == 0) return TRUE;
    }
    return FALSE;
}

/* 可预览的非视频图片，包含 PNG/WebP/TIFF/RAW/PSD 等（PDF/AI 单独排除） */
static BOOL preview_image_ext(const wchar_t *ext)
{
    if (!is_image_ext(ext)) return FALSE;
    if (ext_group(ext) == 5 || _wcsicmp(ext, L"ai") == 0) return FALSE;
    return TRUE;
}

void panels_preview_invalidate_cache(void)
{
    s_preGen++;
    image_preview_cancel();
    pre_cache_clear();
    s_prePendingCount = 0;
}

static VideoPlayer *s_video = NULL;
static BOOL s_videoLoaded = FALSE;
static BOOL s_videoFailed = FALSE;
static int s_videoDrag = 0;     /* 2=进度, 4=音量 */

static BOOL preview_single_video(void)
{
    return s_pvCount == 1 && s_pv[0].isVideo;
}

static void preview_free_rot(PreviewPane *p);

static void preview_video_activate(void);

BOOL panels_toggle_video(void)
{
    if (!preview_single_video()) return FALSE;
    if (!notes_is_visible(NOTE_PREVIEW)) return FALSE;
    preview_video_activate();
    return TRUE;
}

static void preview_video_close(void)
{
    if (s_video) video_destroy(&s_video);
    s_videoLoaded = FALSE;
    s_videoFailed = FALSE;
    s_videoDrag = 0;
    if (g.preview) KillTimer(g.preview, 1);
}

static void preview_free_panes(void)
{
    int i;
    preview_video_close();
    for (i = 0; i < 4; i++) {
        if (s_pv[i].bmp) {
            /* 已显示的完整预览放回缓存，来回点击时无需重新解码 */
            if (!s_pv[i].isVideo && s_pv[i].w > 0 &&
                s_pv[i].cacheGen == s_preGen && view_has_path(s_pv[i].path)) {
                pre_cache_put(s_pv[i].path, s_pv[i].bmp, s_pv[i].w, s_pv[i].h);
                s_pv[i].bmp = NULL;
            }
        }
        if (s_pv[i].bmp) DeleteObject(s_pv[i].bmp);
        preview_free_rot(&s_pv[i]);
        memset(&s_pv[i], 0, sizeof(s_pv[i]));
    }
    s_pvCount = 0;
    s_pvFocus = -1;
    s_pvHover = -1;
    s_pvBtnHover = -1;
    s_pvPanning = 0;
}

void panels_stop_video(void)
{
    preview_video_close();
    if (g.preview) InvalidateRect(g.preview, NULL, FALSE);
}

void panels_release_preview(void)
{
    s_pvGen++;
    image_preview_cancel();
    preview_free_panes();
    panels_preview_invalidate_cache();
    if (g.preview) InvalidateRect(g.preview, NULL, FALSE);
}

static void preview_layout_rects(RECT client, RECT *out)
{
    int gap = S(4), i;
    int cols, rows, pw, ph;
    int n = s_pvCount;
    client.bottom -= S(38);
    if (n <= 0) return;
    if (n == 1) { cols = 1; rows = 1; }
    else if (n == 2) { cols = 2; rows = 1; }
    else if (n == 3) { cols = 3; rows = 1; }
    else { cols = 2; rows = 2; }
    if (n == 1) {
        out[0] = client;
        return;
    }
    pw = (client.right - client.left - gap * (cols + 1)) / cols;
    ph = (client.bottom - client.top - gap * (rows + 1)) / rows;
    for (i = 0; i < n; i++) {
        int r = i / cols, c = i % cols;
        out[i].left = client.left + gap + c * (pw + gap);
        out[i].top = client.top + gap + r * (ph + gap);
        out[i].right = out[i].left + pw;
        out[i].bottom = out[i].top + ph;
    }
}

static int preview_pane_at(int x, int y)
{
    RECT rc, panes[4];
    int i;
    if (s_pvCount <= 0) return -1;
    GetClientRect(g.preview, &rc);
    if (s_pvCount == 1) {
        if (y >= rc.bottom - S(38)) return -1;
        return 0;
    }
    preview_layout_rects(rc, panes);
    for (i = 0; i < s_pvCount; i++) {
        if (x >= panes[i].left && x < panes[i].right && y >= panes[i].top && y < panes[i].bottom)
            return i;
    }
    return -1;
}

static RECT preview_pane_image(RECT pane, RECT *bar, BOOL *hasBar)
{
    RECT ia = pane;
    ia.left += S(4);
    ia.right -= S(4);
    ia.top += S(3);
    ia.bottom -= S(4);
    if (bar) memset(bar, 0, sizeof(*bar));
    if (hasBar) *hasBar = FALSE;
    if (preview_single_video()) {
        RECT b = ia;
        b.top = b.bottom - S(30);
        ia.bottom = b.top - S(2);
        if (bar) *bar = b;
        if (hasBar) *hasBar = TRUE;
    }
    return ia;
}

/* ---------------- 预览旋转 ---------------- */

static HBITMAP preview_dib_create(int w, int h, void **bits)
{
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    return CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, bits, NULL, 0);
}

static void preview_free_rot(PreviewPane *p)
{
    if (!p) return;
    if (p->rotBmp) DeleteObject(p->rotBmp);
    p->rotBmp = NULL;
    p->rotW = p->rotH = 0;
}

static BOOL preview_build_rot(PreviewPane *p)
{
    DIBSECTION ds;
    BYTE *srcBits;
    void *dstBits = NULL;
    HBITMAP dst;
    int sw, sh, ow, oh, x, y;
    if (!p || !p->bmp || p->rot == 0) return FALSE;
    if (p->rotBmp) return TRUE;
    if (GetObjectW(p->bmp, sizeof(ds), &ds) != sizeof(ds) || !ds.dsBm.bmBits) return FALSE;
    sw = ds.dsBm.bmWidth;
    sh = ds.dsBm.bmHeight < 0 ? -ds.dsBm.bmHeight : ds.dsBm.bmHeight;
    if (sw <= 0 || sh <= 0) return FALSE;
    ow = (p->rot % 2) ? sh : sw;
    oh = (p->rot % 2) ? sw : sh;
    dst = preview_dib_create(ow, oh, &dstBits);
    if (!dst) return FALSE;
    srcBits = (BYTE *)ds.dsBm.bmBits;
    for (y = 0; y < oh; y++) {
        BYTE *drow = (BYTE *)dstBits + (size_t)y * ow * 4;
        for (x = 0; x < ow; x++) {
            int sx, sy;
            if (p->rot == 1) { sx = y; sy = sh - 1 - x; }
            else if (p->rot == 2) { sx = sw - 1 - x; sy = sh - 1 - y; }
            else { sx = sw - 1 - y; sy = x; }
            memcpy(drow + x * 4, srcBits + (size_t)sy * sw * 4 + sx * 4, 4);
        }
    }
    p->rotBmp = dst;
    p->rotW = ow;
    p->rotH = oh;
    return TRUE;
}

static void preview_rotate(PreviewPane *p, int delta)
{
    if (!p || !p->bmp || p->isVideo) return;
    p->rot = (p->rot + delta + 4) % 4;
    preview_free_rot(p);
    if (p->rot) preview_build_rot(p);
    p->panX = 0;
    p->panY = 0;
}

static HBITMAP preview_display_bitmap(PreviewPane *p, int *w, int *h)
{
    if (!p) return NULL;
    if (p->rot && preview_build_rot(p)) {
        if (w) *w = p->rotW;
        if (h) *h = p->rotH;
        return p->rotBmp;
    }
    if (w) *w = p->w;
    if (h) *h = p->h;
    return p->bmp;
}

static BOOL preview_rotate_rects(RECT ia, RECT *leftRc, RECT *rightRc)
{
    int sz = S(22), m = S(6);
    if (ia.right - ia.left < sz * 3 || ia.bottom - ia.top < sz * 2) return FALSE;
    leftRc->left = ia.left + m;
    leftRc->top = ia.top + m;
    leftRc->right = leftRc->left + sz;
    leftRc->bottom = leftRc->top + sz;
    rightRc->right = ia.right - m;
    rightRc->top = ia.top + m;
    rightRc->left = rightRc->right - sz;
    rightRc->bottom = rightRc->top + sz;
    return TRUE;
}

static RECT preview_image_area(int idx)
{
    RECT rc, panes[4], pane, ia;
    BOOL hasBar = FALSE;
    GetClientRect(g.preview, &rc);
    preview_layout_rects(rc, panes);
    pane = panes[idx];
    ia = pane;
    if (s_pvCount > 1) ia.top += S(28);
    if (s_pvCount == 1 && s_pv[idx].isVideo)
        return preview_pane_image(pane, NULL, &hasBar);
    ia.left += S(4);
    ia.right -= S(4);
    ia.top += S(3);
    ia.bottom -= S(4);
    return ia;
}

static int preview_rotate_hit(int idx, int x, int y)
{
    RECT ia, l, r;
    PreviewPane *p;
    if (idx < 0 || idx >= s_pvCount) return -1;
    p = &s_pv[idx];
    if (!p->bmp || p->isVideo) return -1;
    ia = preview_image_area(idx);
    if (!preview_rotate_rects(ia, &l, &r)) return -1;
    if (x >= l.left && x < l.right && y >= l.top && y < l.bottom) return 0;
    if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) return 1;
    return -1;
}

static void preview_draw_rotate_btn(HDC hdc, RECT rc, BOOL hover, BOOL ccw)
{
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int r = S(6);
    COLORREF fg = hover ? RGB(255, 255, 255) : RGB(226, 226, 228);
    HPEN pen, oldPen;
    HGDIOBJ oldBr;
    int oldDir;
    POINT pts[3];
    draw_round_rect(hdc, rc, S(4), hover ? RGB(46, 78, 110) : RGB(30, 30, 32),
                    hover ? CLR_ACCENT : RGB(88, 88, 92));
    pen = pen_of(fg, S(2));
    oldPen = (HPEN)SelectObject(hdc, pen);
    oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    oldDir = SetArcDirection(hdc, ccw ? AD_COUNTERCLOCKWISE : AD_CLOCKWISE);
    if (ccw) Arc(hdc, cx - r, cy - r, cx + r, cy + r, cx, cy - r, cx + r, cy);
    else Arc(hdc, cx - r, cy - r, cx + r, cy + r, cx + r, cy, cx, cy - r);
    SetArcDirection(hdc, oldDir);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    if (ccw) {
        pts[0].x = cx + r; pts[0].y = cy - S(3);
        pts[1].x = cx + r - S(3); pts[1].y = cy + S(1);
        pts[2].x = cx + r + S(3); pts[2].y = cy + S(1);
    } else {
        pts[0].x = cx + S(3); pts[0].y = cy - r;
        pts[1].x = cx; pts[1].y = cy - r - S(3);
        pts[2].x = cx; pts[2].y = cy - r + S(3);
    }
    {
        HBRUSH br = brush_of(fg);
        HBRUSH ob = (HBRUSH)SelectObject(hdc, br);
        HPEN ap = pen_of(fg, 1);
        HPEN aop = (HPEN)SelectObject(hdc, ap);
        Polygon(hdc, pts, 3);
        SelectObject(hdc, aop);
        SelectObject(hdc, ob);
    }
}

static void draw_play_overlay(HDC hdc, RECT area)
{
    int cx = (area.left + area.right) / 2;
    int cy = (area.top + area.bottom) / 2;
    int r = S(25);
    HBRUSH br, oldBr;
    HPEN pen, oldPen;
    POINT pts[3];
    if (area.right - area.left < S(50) || area.bottom - area.top < S(50)) return;
    br = brush_of(RGB(20, 20, 22));
    pen = pen_of(RGB(230, 230, 232), 1);
    oldBr = (HBRUSH)SelectObject(hdc, br);
    oldPen = (HPEN)SelectObject(hdc, pen);
    Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    pts[0].x = cx - S(6);
    pts[0].y = cy - S(10);
    pts[1].x = cx - S(6);
    pts[1].y = cy + S(10);
    pts[2].x = cx + S(11);
    pts[2].y = cy;
    br = brush_of(RGB(240, 240, 242));
    pen = pen_of(RGB(240, 240, 242), 1);
    oldBr = (HBRUSH)SelectObject(hdc, br);
    oldPen = (HPEN)SelectObject(hdc, pen);
    Polygon(hdc, pts, 3);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
}

static void preview_video_sync_bounds(void)
{
    RECT rc, pane, bar, host;
    BOOL hasBar;
    if (!s_videoLoaded || !s_video || !preview_single_video() || !g.preview) return;
    GetClientRect(g.preview, &rc);
    preview_layout_rects(rc, &pane);
    host = preview_pane_image(pane, &bar, &hasBar);
    video_set_bounds(s_video, host, TRUE);
}

static void preview_video_activate(void)
{
    RECT rc, pane, bar, host;
    BOOL hasBar;
    if (!preview_single_video()) return;
    if (!s_videoLoaded) {
        if (!s_video) s_video = video_create(g.preview);
        if (!s_video) {
            s_videoFailed = TRUE;
        } else if (!video_open(s_video, s_pv[0].path)) {
            s_videoFailed = TRUE;
        } else {
            int vw = 0, vh = 0, i;
            s_videoLoaded = TRUE;
            s_videoFailed = FALSE;
            video_get_native_size(s_video, &vw, &vh);
            if (vw > 0) {
                for (i = 0; i < g.fileCount; i++) {
                    if (_wcsicmp(g.files[i].path, s_pv[0].path) == 0) {
                        g.files[i].pixW = vw;
                        g.files[i].pixH = vh;
                        break;
                    }
                }
                g.previewW = vw;
                g.previewH2 = vh;
                panels_meta_invalidate();
            }
            GetClientRect(g.preview, &rc);
            preview_layout_rects(rc, &pane);
            host = preview_pane_image(pane, &bar, &hasBar);
            video_set_bounds(s_video, host, TRUE);
            SetTimer(g.preview, 1, 200, NULL);
            video_play(s_video);
        }
    } else {
        video_toggle(s_video);
    }
    if (g.preview) InvalidateRect(g.preview, NULL, FALSE);
}

static void preload_start(int start, int maxDim, int want)
{
    int i, added = 0;
    wchar_t ext[32];
    if (!g.preview || !IsWindowVisible(g.preview)) return;
    for (i = start; i < g.viewCount && added < want; i++) {
        FileEntry *fe = g.view[i];
        if (!fe || fe->isDir) continue;
        path_ext_of(fe->path, ext, 32);
        if (!preview_image_ext(ext)) continue;
        added++;
        if (pre_cache_has(fe->path) || pre_pending_has(fe->path)) continue;
        image_preview_request(fe->path, maxDim, PREVIEW_SLOT_PRELOAD, s_preGen);
        pre_pending_add(fe->path);
    }
}

static int first_image_index(void)
{
    int i;
    for (i = 0; i < g.viewCount; i++) {
        FileEntry *fe = g.view[i];
        wchar_t ext[32];
        if (!fe || fe->isDir) continue;
        path_ext_of(fe->path, ext, 32);
        if (preview_image_ext(ext)) return i;
    }
    return -1;
}

static void preload_after(FileEntry *cur, int maxDim)
{
    int i, i0 = -1;
    if (!cur || s_pvCount != 1 || s_pv[0].isVideo) return;
    for (i = 0; i < g.viewCount; i++) {
        if (g.view[i] == cur) { i0 = i; break; }
    }
    if (i0 < 0) return;
    preload_start(i0 + 1, maxDim, PREVIEW_WINDOW);
}

static void preview_load_panes(void)
{
    FileEntry *chosen[4];
    RECT prc;
    int n = 0, total = 0, i;
    int maxDim;
    preview_video_close();
    for (i = 0; i < g.viewCount; i++) {
        if (g.view[i]->selected && !g.view[i]->isDir) {
            total++;
            if (n < 4) chosen[n++] = g.view[i];
        }
    }
    if (n == 0) {
        FileEntry *fe = view_focused_entry();
        if (fe && !fe->isDir) { chosen[n++] = fe; total = 1; }
    }
    s_pvSelectedTotal = total;
    s_pvCount = n;
    GetClientRect(g.preview, &prc);
    maxDim = prc.right;
    if (n == 3) maxDim /= 3;
    else if (n > 1) maxDim /= 2;
    if (prc.bottom - S(38) > maxDim) maxDim = prc.bottom - S(38);
    maxDim = clamp_int(maxDim + S(64), 900, 2400);
    if (n == 0) {
        int fi = first_image_index();
        s_pvFocus = -1;
        /* 进入文件夹即预热前几张，点开时不再出现低清占位 */
        if (fi >= 0) preload_start(fi, maxDim, PREVIEW_WINDOW);
        InvalidateRect(g.preview, NULL, FALSE);
        return;
    }
    for (i = 0; i < n; i++) {
        PreviewPane *p = &s_pv[i];
        wchar_t ext[32];
        memset(p, 0, sizeof(*p));
        str_copy(p->path, PB_MAX_PATH, chosen[i]->path);
        path_ext_of(p->path, ext, 32);
        p->isVideo = is_video_ext(ext);
        p->zoom = 1.0;
        p->loading = TRUE;
        {
            BOOL cachedFull = FALSE;
            if (!p->isVideo) {
                int cw = 0, ch = 0;
                HBITMAP cb = pre_cache_take(p->path, &cw, &ch);
                if (cb) {
                    p->bmp = cb;
                    p->w = cw;
                    p->h = ch;
                    p->loading = FALSE;
                    p->cacheGen = s_preGen;
                    cachedFull = TRUE;
                }
            }
            if (!cachedFull && p->isVideo) {
                p->bmp = image_load_thumb_cache(p->path, S(g.thumbSize), &p->w, &p->h);
            }
            /* 图片不再用缩略图占位：缩略图放大会呈马赛克，等待完整预览直接显示 */
            if (cachedFull) {
                /* 已从预加载缓存直接取用 */
            } else if (pre_pending_has(p->path)) {
                /* 预加载任务已在队列中，结果到达后直接套用到此窗格 */
            } else {
                image_preview_request(p->path, maxDim, i, s_pvGen);
            }
        }
    }
    if (n == 1) preload_after(chosen[0], maxDim);
    s_pvFocus = 0;
    InvalidateRect(g.preview, NULL, FALSE);
    panels_meta_invalidate();
}

void panels_reload_preview(void)
{
    s_pvGen++;
    image_preview_cancel();
    s_prePendingCount = 0;
    preview_free_panes();
    preview_load_panes();
}

void panels_preview_result(LPARAM lp)
{
    PreviewResult *r = (PreviewResult *)lp;
    int i;
    if (!r) return;
    if (r->slot == PREVIEW_SLOT_PRELOAD) {
        int pi = -1;
        BOOL fresh = (r->gen == s_preGen);
        pre_pending_remove(r->path);
        if (fresh) {
            for (i = 0; i < s_pvCount; i++) {
                if (s_pv[i].loading && !s_pv[i].isVideo &&
                    _wcsicmp(s_pv[i].path, r->path) == 0) {
                    pi = i;
                    break;
                }
            }
        }
        if (fresh && r->ok && r->bmp && pi >= 0) {
            if (s_pv[pi].bmp) DeleteObject(s_pv[pi].bmp);
            preview_free_rot(&s_pv[pi]);
            s_pv[pi].bmp = r->bmp;
            s_pv[pi].w = r->w;
            s_pv[pi].h = r->h;
            s_pv[pi].rot = 0;
            s_pv[pi].loading = FALSE;
            s_pv[pi].failed = FALSE;
            s_pv[pi].cacheGen = s_preGen;
            s_pv[pi].zoom = 1.0;
            s_pv[pi].panX = s_pv[pi].panY = 0;
            r->bmp = NULL;
            if (s_pvCount == 1) {
                g.previewW = r->w;
                g.previewH2 = r->h;
            }
            if (g.preview) InvalidateRect(g.preview, NULL, FALSE);
            panels_meta_invalidate();
        } else if (fresh && r->ok && r->bmp) {
            pre_cache_put(r->path, r->bmp, r->w, r->h);
            r->bmp = NULL;
        } else {
            if (r->bmp) DeleteObject(r->bmp);
            if (fresh && pi >= 0) {
                s_pv[pi].loading = FALSE;
                if (!s_pv[pi].bmp) s_pv[pi].failed = TRUE;
                if (g.preview) InvalidateRect(g.preview, NULL, FALSE);
            }
        }
        free(r->path);
        free(r);
        return;
    }
    if (r->gen != s_pvGen || r->slot < 0 || r->slot >= s_pvCount ||
        _wcsicmp(s_pv[r->slot].path, r->path) != 0) {
        if (r->bmp) DeleteObject(r->bmp);
        free(r->path);
        free(r);
        return;
    }
    s_pv[r->slot].loading = FALSE;
    if (r->ok && r->bmp) {
        if (s_pv[r->slot].bmp) DeleteObject(s_pv[r->slot].bmp);
        preview_free_rot(&s_pv[r->slot]);
        s_pv[r->slot].cacheGen = s_preGen;
        s_pv[r->slot].bmp = r->bmp;
        s_pv[r->slot].w = r->w;
        s_pv[r->slot].h = r->h;
        s_pv[r->slot].rot = 0;
        s_pv[r->slot].failed = FALSE;
        s_pv[r->slot].zoom = 1.0;
        s_pv[r->slot].panX = s_pv[r->slot].panY = 0;
    } else {
        if (r->bmp) DeleteObject(r->bmp);
        preview_free_rot(&s_pv[r->slot]);
        s_pv[r->slot].rot = 0;
        s_pv[r->slot].failed = s_pv[r->slot].bmp ? FALSE : TRUE;
    }
    {
        wchar_t ext[32];
        BOOL known = TRUE;
        path_ext_of(r->path, ext, 32);
        if (ext_group(ext) == 2 || ext_group(ext) == 4 || ext_group(ext) == 5 ||
            _wcsicmp(ext, L"ai") == 0 || is_video_ext(ext)) known = FALSE;
        if (known && r->w > 0 && r->ok) {
            for (i = 0; i < g.fileCount; i++) {
                if (_wcsicmp(g.files[i].path, r->path) == 0) {
                    g.files[i].pixW = r->w;
                    g.files[i].pixH = r->h;
                    break;
                }
            }
            if (s_pvCount == 1 && r->slot == 0) {
                g.previewW = r->w;
                g.previewH2 = r->h;
            }
        }
    }
    free(r->path);
    free(r);
    if (g.preview) InvalidateRect(g.preview, NULL, FALSE);
    panels_meta_invalidate();
}

void panels_preview_fit(void)
{
    int i;
    for (i = 0; i < s_pvCount; i++) {
        s_pv[i].zoom = 1.0;
        s_pv[i].panX = s_pv[i].panY = 0;
    }
    InvalidateRect(g.preview, NULL, FALSE);
}

void panels_preview_actual(void)
{
    int i;
    for (i = 0; i < s_pvCount; i++) {
        if (s_pv[i].fit > 0.0001) {
            s_pv[i].zoom = 1.0 / s_pv[i].fit;
            s_pv[i].panX = s_pv[i].panY = 0;
        }
    }
    InvalidateRect(g.preview, NULL, FALSE);
}

static void draw_video_tag(HDC hdc, RECT area)
{
    RECT tag;
    tag.left = area.left + S(6);
    tag.top = area.top + S(6);
    tag.right = tag.left + S(40);
    tag.bottom = tag.top + S(18);
    draw_round_rect(hdc, tag, S(3), RGB(20, 20, 22), RGB(74, 74, 76));
    draw_text(hdc, L"视频", tag, RGB(235, 235, 236), g.fontSmall,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

static void preview_draw_pane(HDC hdc, int idx, RECT pane)
{
    PreviewPane *p = &s_pv[idx];
    RECT ia, hr, bar;
    BOOL hasBar = FALSE;
    int count = s_pvCount;
    ia = pane;
    if (count > 1) {
        ia.top += S(28);
        hr = pane;
        hr.bottom = pane.top + S(28);
    } else {
        hr.left = hr.right = hr.top = hr.bottom = 0;
    }
    if (count == 1 && p->isVideo) {
        ia = preview_pane_image(pane, &bar, &hasBar);
    } else {
        ia.left += S(4);
        ia.right -= S(4);
        ia.top += S(3);
        ia.bottom -= S(4);
    }
    FillRect(hdc, &pane, brush_of(RGB(21, 21, 22)));
    if (count > 1) {
        FillRect(hdc, &hr, brush_of(RGB(30, 30, 32)));
        {
            RECT tr = hr;
            tr.left += S(6);
            tr.right -= S(6);
            tr.top += S(2);
            tr.bottom -= S(2);
            draw_text(hdc, path_basename(p->path), tr, RGB(220, 220, 220), g.fontSmall,
                      DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
        }
    }
    if (p->bmp && p->w > 0 && p->h > 0) {
        int aw = ia.right - ia.left;
        int ah = ia.bottom - ia.top;
        int srcW = p->w, srcH = p->h;
        double fit, scale;
        int dw, dh, dx, dy;
        HDC mem;
        HGDIOBJ old;
        BLENDFUNCTION bf;
        HBITMAP srcBmp = p->bmp;
        if (p->rot) {
            srcBmp = preview_display_bitmap(p, &srcW, &srcH);
            if (!srcBmp || srcW <= 0 || srcH <= 0) {
                srcBmp = p->bmp;
                srcW = p->w;
                srcH = p->h;
            }
        }
        if (aw < 4) aw = 4;
        if (ah < 4) ah = 4;
        fit = (double)aw / srcW;
        if ((double)ah / srcH < fit) fit = (double)ah / srcH;
        p->fit = fit;
        scale = fit * p->zoom;
        dw = (int)(srcW * scale);
        dh = (int)(srcH * scale);
        dx = ia.left + (aw - dw) / 2 + p->panX;
        dy = ia.top + (ah - dh) / 2 + p->panY;
        mem = CreateCompatibleDC(hdc);
        old = SelectObject(mem, srcBmp);
        bf.BlendOp = AC_SRC_OVER;
        bf.BlendFlags = 0;
        bf.SourceConstantAlpha = 255;
        bf.AlphaFormat = AC_SRC_ALPHA;
        SetStretchBltMode(hdc, HALFTONE);
        IntersectClipRect(hdc, ia.left, ia.top, ia.right, ia.bottom);
        AlphaBlend(hdc, dx, dy, dw, dh, mem, 0, 0, srcW, srcH, bf);
        SelectClipRgn(hdc, NULL);
        SelectObject(mem, old);
        DeleteDC(mem);
        if (!p->isVideo && !p->loading) {
            wchar_t pctText[32];
            RECT tr;
            StringCchPrintfW(pctText, 32, L"%d%%", (int)(fit * p->zoom * 100.0 + 0.5));
            tr.left = ia.right - S(56);
            tr.right = ia.right - S(5);
            tr.bottom = ia.bottom - S(2);
            tr.top = tr.bottom - S(15);
            draw_text(hdc, pctText, tr, RGB(120, 120, 122), g.fontSmall,
                      DT_RIGHT | DT_BOTTOM | DT_SINGLELINE);
        }
    } else {
        RECT tr = ia;
        const wchar_t *msg = p->failed ? L"无法预览" : L"加载中…";
        if (p->isVideo) msg = p->failed ? L"无法读取视频封面" : L"读取视频封面…";
        tr.top = (ia.top + ia.bottom) / 2 - S(8);
        draw_text(hdc, msg, tr, CLR_TEXT_FAINT, g.fontUI,
                  DT_CENTER | DT_TOP | DT_SINGLELINE);
    }
    if (p->isVideo) {
        if (count == 1) {
            if (hasBar) video_draw_bar(hdc, bar, s_video);
            if (!s_videoLoaded) {
                if (s_videoFailed) {
                    RECT tr = ia;
                    tr.top = (ia.top + ia.bottom) / 2 + S(32);
                    draw_text(hdc, L"无法内置播放此视频格式", tr, RGB(230, 150, 150), g.fontUI,
                              DT_CENTER | DT_TOP | DT_SINGLELINE);
                    tr.top += S(20);
                    draw_text(hdc, L"双击可用系统默认播放器打开", tr, CLR_TEXT_DIM, g.fontSmall,
                              DT_CENTER | DT_TOP | DT_SINGLELINE);
                } else {
                    draw_play_overlay(hdc, ia);
                }
            }
        } else {
            draw_video_tag(hdc, ia);
        }
    } else if (p->bmp) {
        RECT lbtn, rbtn;
        if (preview_rotate_rects(ia, &lbtn, &rbtn)) {
            preview_draw_rotate_btn(hdc, lbtn, s_pvBtnHover == idx * 2, TRUE);
            preview_draw_rotate_btn(hdc, rbtn, s_pvBtnHover == idx * 2 + 1, FALSE);
        }
    }
    if (count > 1) {
        HPEN pen = pen_of(idx == s_pvFocus ? CLR_ACCENT :
                          (idx == s_pvHover ? RGB(120, 120, 124) : RGB(58, 58, 60)), 1);
        HPEN old = (HPEN)SelectObject(hdc, pen);
        HGDIOBJ ob = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Rectangle(hdc, pane.left, pane.top, pane.right, pane.bottom);
        SelectObject(hdc, ob);
        SelectObject(hdc, old);
    }
}

static void preview_paint(HWND hwnd)
{
    PaintBuf pb;
    RECT rc, panes[4];
    int i;
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &rc);
    FillRect(pb.mem, &rc, brush_of(CLR_PANEL));
    if (s_pvCount == 0) {
        const wchar_t *msg;
        const wchar_t *sub;
        FileEntry *fe = view_focused_entry();
        RECT r = rc;
        if (fe && fe->isDir) {
            msg = L"文件夹";
            sub = L"选择照片或视频即可在此预览，最多同时预览 4 项";
        } else {
            msg = L"未选择项目";
            sub = L"选择 1-4 个项目，可同时预览并独立缩放";
        }
        r.top = rc.bottom / 2 - S(10);
        draw_text(pb.mem, msg, r, CLR_TEXT_DIM, g.fontUI, DT_CENTER | DT_TOP | DT_SINGLELINE);
        r.top += S(20);
        draw_text(pb.mem, sub, r, CLR_TEXT_FAINT, g.fontSmall,
                  DT_CENTER | DT_TOP | DT_SINGLELINE);
    } else {
        preview_layout_rects(rc, panes);
        for (i = 0; i < s_pvCount; i++) preview_draw_pane(pb.mem, i, panes[i]);
    }
    if (s_pvCount > 0) {
        wchar_t info[256];
        RECT r;
        r.left = S(8); r.right = rc.right - S(8);
        r.top = rc.bottom - S(36);
        r.bottom = rc.bottom - S(4);
        if (s_pvCount == 1 && s_pv[0].isVideo) {
            if (s_videoFailed) {
                str_copy(info, 256, L"无法内置播放此格式 · 双击用系统播放器打开");
            } else if (s_videoLoaded) {
                wchar_t cur[32], dur[32];
                video_format_time(video_position(s_video), cur, 32);
                video_format_time(video_duration(s_video), dur, 32);
                StringCchPrintfW(info, 256, L"视频 %s / %s · 点击进度条跳转 · 双击大图", cur, dur);
            } else {
                str_copy(info, 256, L"视频 · 点击播放 · 双击大图");
            }
        } else if (s_pvCount > 1) {
            if (s_pvSelectedTotal > 4)
                StringCchPrintfW(info, 256, L"已选 %d 项，仅预览前 4 项 · 悬停滚轮缩放 · 拖动平移 · 角标旋转 · 双击大图", s_pvSelectedTotal);
            else
                StringCchPrintfW(info, 256, L"%d 项同时预览 · 悬停滚轮缩放 · 拖动平移 · 角标旋转 · 双击大图", s_pvCount);
        } else {
            int pct = 0;
            if (s_pv[0].fit > 0) pct = (int)(s_pv[0].fit * s_pv[0].zoom * 100.0 + 0.5);
            StringCchPrintfW(info, 256, L"%d%% · 滚轮缩放 · 拖动平移 · 角标旋转 · 双击大图", pct);
        }
        draw_text(pb.mem, info, r, CLR_TEXT_DIM, g.fontSmall,
                  DT_CENTER | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    }
    paint_end(&pb);
}

static LRESULT CALLBACK preview_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: preview_paint(hwnd); return 0;
    case WM_SIZE:
        if (s_videoLoaded) preview_video_sync_bounds();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_TIMER:
        if (wp == 1 && s_videoLoaded) {
            RECT rc, panes[4], bar, info;
            BOOL hasBar = FALSE;
            GetClientRect(hwnd, &rc);
            preview_layout_rects(rc, panes);
            preview_pane_image(panes[0], &bar, &hasBar);
            if (hasBar) InvalidateRect(hwnd, &bar, FALSE);
            info.left = 0;
            info.right = rc.right;
            info.top = rc.bottom - S(38);
            info.bottom = rc.bottom;
            InvalidateRect(hwnd, &info, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        POINT pt;
        int pane;
        double factor;
        POINTSTOPOINT(pt, lp);
        ScreenToClient(hwnd, &pt);
        if (preview_single_video()) return 0;
        pane = preview_pane_at(pt.x, pt.y);
        if (pane < 0) pane = s_pvFocus;
        if (pane < 0 || pane >= s_pvCount) return 0;
        factor = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1.2 : 1.0 / 1.2;
        s_pv[pane].zoom *= factor;
        if (s_pv[pane].zoom < 0.1) s_pv[pane].zoom = 0.1;
        if (s_pv[pane].zoom > 8.0) s_pv[pane].zoom = 8.0;
        s_pvFocus = pane;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        int pane;
        notes_activate(NOTE_PREVIEW);
        SetFocus(hwnd);
        pane = preview_pane_at(x, y);
        if (pane >= 0) {
            int rb = preview_rotate_hit(pane, x, y);
            if (rb >= 0) {
                s_pvFocus = pane;
                preview_rotate(&s_pv[pane], rb == 0 ? 3 : 1);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }
        if (preview_single_video() && pane == 0) {
            RECT rc, panes[4], bar;
            BOOL hasBar = FALSE;
            GetClientRect(hwnd, &rc);
            preview_layout_rects(rc, panes);
            preview_pane_image(panes[0], &bar, &hasBar);
            if (hasBar) {
                int hit = video_bar_hit(bar, x, y);
                if (hit == 1) {
                    preview_video_activate();
                } else if (hit == 2 && s_videoLoaded) {
                    double f = 0.0;
                    s_videoDrag = 2;
                    SetCapture(hwnd);
                    if (video_bar_seek_fraction(bar, x, &f)) {
                        video_seek_fraction(s_video, f);
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                } else if (hit == 3 && s_videoLoaded) {
                    video_set_muted(s_video, !video_is_muted(s_video));
                    InvalidateRect(hwnd, &bar, FALSE);
                } else if (hit == 4 && s_videoLoaded) {
                    double f = 0.0;
                    s_videoDrag = 4;
                    SetCapture(hwnd);
                    if (video_bar_volume_fraction(bar, x, &f)) {
                        video_set_volume(s_video, (float)f);
                        if (f > 0.01) video_set_muted(s_video, FALSE);
                        InvalidateRect(hwnd, &bar, FALSE);
                    }
                } else if (y < bar.top) {
                    preview_video_activate();
                }
            } else {
                preview_video_activate();
            }
            return 0;
        }
        if (pane >= 0) {
            s_pvFocus = pane;
            s_pvPanning = 1;
            s_pvPanStart.x = x;
            s_pvPanStart.y = y;
            s_pvPanOriginX = s_pv[pane].panX;
            s_pvPanOriginY = s_pv[pane].panY;
            SetCapture(hwnd);
            SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (s_videoDrag && s_videoLoaded && preview_single_video()) {
            RECT rc, panes[4], bar;
            BOOL hasBar = FALSE;
            double f = 0.0;
            GetClientRect(hwnd, &rc);
            preview_layout_rects(rc, panes);
            preview_pane_image(panes[0], &bar, &hasBar);
            if (hasBar) {
                if (s_videoDrag == 2) {
                    if (video_bar_seek_fraction(bar, x, &f)) video_seek_fraction(s_video, f);
                } else if (s_videoDrag == 4) {
                    if (video_bar_volume_fraction(bar, x, &f)) {
                        video_set_volume(s_video, (float)f);
                        if (f > 0.01) video_set_muted(s_video, FALSE);
                    }
                }
                InvalidateRect(hwnd, &bar, FALSE);
            }
            return 0;
        }
        if (s_pvPanning && s_pvFocus >= 0) {
            s_pv[s_pvFocus].panX = s_pvPanOriginX + x - s_pvPanStart.x;
            s_pv[s_pvFocus].panY = s_pvPanOriginY + y - s_pvPanStart.y;
            InvalidateRect(hwnd, NULL, FALSE);
        } else {
            int pane = preview_pane_at(x, y);
            int bh = -1;
            if (pane >= 0) {
                int rb = preview_rotate_hit(pane, x, y);
                if (rb >= 0) bh = pane * 2 + rb;
            }
            if (pane != s_pvHover) {
                s_pvHover = pane;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            if (bh != s_pvBtnHover) {
                s_pvBtnHover = bh;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            if (!s_pvHoverTracked) {
                TRACKMOUSEEVENT tme;
                memset(&tme, 0, sizeof(tme));
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                s_pvHoverTracked = 1;
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        s_pvHoverTracked = 0;
        if (s_pvHover != -1 || s_pvBtnHover != -1) {
            s_pvHover = -1;
            s_pvBtnHover = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (s_videoDrag) {
            s_videoDrag = 0;
            ReleaseCapture();
            return 0;
        }
        s_pvPanning = 0;
        ReleaseCapture();
        SetCursor(LoadCursorW(NULL, IDC_ARROW));
        return 0;
    case WM_LBUTTONDBLCLK: {
        int pane = preview_pane_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        notes_activate(NOTE_PREVIEW);
        if (pane >= 0 && s_pv[pane].path[0]) {
            wchar_t path[PB_MAX_PATH];
            BOOL video = s_pv[pane].isVideo;
            BOOL failed = s_videoFailed;
            str_copy(path, PB_MAX_PATH, s_pv[pane].path);
            if (video) {
                panels_release_preview();
                if (failed) open_default(path);
                else bigview_open_path(path);
            } else {
                bigview_open_path(path);
            }
        } else {
            app_big_open();
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_SPACE && preview_single_video()) {
            preview_video_activate();
            return 0;
        }
        if (preview_single_video()) return 0;
        if (wp == 'F') {
            panels_preview_fit();
            return 0;
        }
        if (wp == VK_ADD || wp == VK_OEM_PLUS) {
            int pane = s_pvFocus >= 0 ? s_pvFocus : 0;
            if (pane < s_pvCount) {
                s_pv[pane].zoom *= 1.2;
                if (s_pv[pane].zoom > 8.0) s_pv[pane].zoom = 8.0;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        if (wp == VK_SUBTRACT || wp == VK_OEM_MINUS) {
            int pane = s_pvFocus >= 0 ? s_pvFocus : 0;
            if (pane < s_pvCount) {
                s_pv[pane].zoom /= 1.2;
                if (s_pv[pane].zoom < 0.1) s_pv[pane].zoom = 0.1;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        return 0;
    case WM_SETCURSOR: {
        POINT pt;
        int paneAt;
        GetCursorPos(&pt);
        ScreenToClient(hwnd, &pt);
        paneAt = preview_pane_at(pt.x, pt.y);
        if (paneAt >= 0 && preview_rotate_hit(paneAt, pt.x, pt.y) >= 0) {
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return TRUE;
        }
        if (preview_single_video() && paneAt == 0) {
            RECT rc, panes[4], bar;
            BOOL hasBar = FALSE;
            int hit = 0;
            GetClientRect(hwnd, &rc);
            preview_layout_rects(rc, panes);
            preview_pane_image(panes[0], &bar, &hasBar);
            if (hasBar) hit = video_bar_hit(bar, pt.x, pt.y);
            SetCursor(LoadCursorW(NULL, (hit == 1 || hit == 3) ? IDC_HAND :
                                  (hit == 2 || hit == 4) ? IDC_SIZEWE : IDC_ARROW));
        } else if (preview_pane_at(pt.x, pt.y) >= 0) {
            SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
        } else {
            SetCursor(LoadCursorW(NULL, IDC_ARROW));
        }
        return TRUE;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND panel_preview_create(HWND parent)
{
    return CreateWindowExW(0, PREVIEW_CLASS, L"", WS_CHILD | WS_VISIBLE,
                           0, 0, 10, 10, parent, NULL, g.inst, NULL);
}

/* ========================= 元数据面板 ========================= */

static const wchar_t *color_name(int c)
{
    static const wchar_t *names[] = { L"无", L"红色", L"黄色", L"绿色", L"蓝色", L"紫色" };
    if (c < 0 || c > 5) return L"无";
    return names[c];
}

static void draw_stars_row(HDC hdc, int rating, int x, int cy, int r, int gap)
{
    int i;
    for (i = 0; i < 5; i++) {
        draw_star(hdc, x + r, cy, r, i < rating, i < rating ? CLR_STAR : RGB(88, 88, 90));
        x += r * 2 + gap;
    }
}

static const wchar_t *s_mfNames[MF_COUNT] = {
    L"拍摄时间", L"相机", L"镜头", L"光圈", L"快门", L"ISO", L"焦距",
    L"视频时长", L"类型", L"尺寸", L"文件大小", L"修改日期",
    L"关键词", L"作者/版权", L"备注"
};
static const int s_mfDefault[MF_COUNT] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0
};

BOOL panels_meta_field_on(int field)
{
    wchar_t key[32];
    const wchar_t *v;
    if (field < 0 || field >= MF_COUNT) return FALSE;
    StringCchPrintfW(key, 32, L"mfield.%d", field);
    v = cfg_get(key, NULL);
    if (!v) return s_mfDefault[field] != 0;
    return _wtoi(v) != 0;
}

void panels_meta_field_toggle(int field)
{
    wchar_t key[32], buf[8];
    BOOL on;
    if (field < 0 || field >= MF_COUNT) return;
    on = panels_meta_field_on(field);
    StringCchPrintfW(key, 32, L"mfield.%d", field);
    StringCchPrintfW(buf, 8, L"%d", on ? 0 : 1);
    cfg_set(key, buf);
    panels_meta_invalidate();
}

const wchar_t *panels_meta_field_name(int field)
{
    if (field < 0 || field >= MF_COUNT) return L"";
    return s_mfNames[field];
}

static void format_shooting_time(const FILETIME *ft, wchar_t *out, int cap)
{
    FILETIME local;
    SYSTEMTIME st;
    if (!ft || (!ft->dwLowDateTime && !ft->dwHighDateTime)) { out[0] = 0; return; }
    FileTimeToLocalFileTime(ft, &local);
    if (!FileTimeToSystemTime(&local, &st)) { out[0] = 0; return; }
    StringCchPrintfW(out, cap, L"%04d-%02d-%02d %02d:%02d:%02d",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

static void format_exposure_text(double s, wchar_t *out, int cap)
{
    if (s >= 1.0) StringCchPrintfW(out, cap, L"%.1f 秒", s);
    else {
        int den = (int)(1.0 / s + 0.5);
        if (den < 1) den = 1;
        StringCchPrintfW(out, cap, L"1/%d 秒", den);
    }
}

static void meta_line(HDC hdc, const wchar_t *text, RECT *r, int lineH,
                      COLORREF color, HFONT font)
{
    RECT calc;
    int h;
    HFONT oldFont;
    if (!text || !r || r->top >= r->bottom) return;
    calc = *r;
    calc.bottom = r->bottom;
    oldFont = (HFONT)SelectObject(hdc, font);
    DrawTextW(hdc, text, -1, &calc,
              DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
    SelectObject(hdc, oldFont);
    h = calc.bottom - calc.top;
    if (h < lineH) h = lineH;
    if (r->top + h > r->bottom) h = r->bottom - r->top;
    if (h <= 0) return;
    calc = *r;
    calc.bottom = calc.top + h;
    draw_text(hdc, text, calc, color, font,
              DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    r->top = calc.bottom + S(2);
}

static void meta_paint(HWND hwnd)
{
    PaintBuf pb;
    RECT rc, r;
    int n = app_selected_count();
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &rc);
    FillRect(pb.mem, &rc, brush_of(CLR_PANEL));
    {
        RECT line;
        line.left = 0; line.right = rc.right; line.top = 0; line.bottom = S(1);
        FillRect(pb.mem, &line, brush_of(CLR_BORDER));
    }
    r.left = S(10); r.right = rc.right - S(10); r.top = S(8);
    r.bottom = rc.bottom - S(4);
    if (n == 0) {
        draw_text(pb.mem, L"选择照片或视频后显示文件信息、星级、色标和关键词。", r, CLR_TEXT_DIM,
                  g.fontSmall, DT_LEFT | DT_TOP | DT_WORDBREAK);
    } else if (n > 1) {
        int i, total = 0;
        wchar_t buf[200];
        for (i = 0; i < g.viewCount; i++) if (g.view[i]->selected) total += (int)g.view[i]->size;
        StringCchPrintfW(buf, 200, L"已选择 %d 个项目", n);
        meta_line(pb.mem, buf, &r, S(20), CLR_TEXT, g.fontBold);
        format_size(total, buf, 200);
        meta_line(pb.mem, buf, &r, S(20), CLR_TEXT_DIM, g.fontSmall);
        meta_line(pb.mem, L"数字键 0-5 打星 · 6-9 上色", &r, S(20), CLR_TEXT_FAINT, g.fontSmall);
    } else {
        FileEntry *fe = view_focused_entry();
        Meta *m;
        wchar_t buf[512], ext[32], date[64], sizebuf[64], dims[64];
        int lineH = S(17);
        if (!fe) return;
        m = db_get(fe->path);
        str_copy(ext, 32, fe->ext);
        upcase_ext(ext);
        meta_line(pb.mem, fe->name, &r, S(20), CLR_TEXT, g.fontBold);
        {
            wchar_t dir[PB_MAX_PATH];
            if (fe->isTrash) {
                TrashItem *ti = trash_at(fe->trashIndex);
                str_copy(dir, PB_MAX_PATH, ti ? ti->origPath : fe->path);
            } else {
                str_copy(dir, PB_MAX_PATH, fe->path);
            }
            path_parent_of(dir);
            meta_line(pb.mem, dir, &r, S(18), CLR_TEXT_FAINT, g.fontSmall);
        }
        if (fe->isDir) {
            StringCchPrintfW(buf, 512, L"类型：文件夹");
        } else {
            StringCchPrintfW(buf, 512, L"类型：%s", ext[0] ? ext : L"文件");
        }
        {
            const MediaInfo *mi = fe->isDir ? NULL : media_info_get(fe->path);
            wchar_t line[512];
            BOOL video = !fe->isDir && is_video_ext(fe->ext) != 0;
            if (panels_meta_field_on(MF_TAKEN) && mi && mi->hasTaken) {
                wchar_t when[64];
                format_shooting_time(&mi->taken, when, 64);
                if (when[0]) {
                    StringCchPrintfW(line, 512, L"拍摄：%s", when);
                    meta_line(pb.mem, line, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
                }
            }
            if (panels_meta_field_on(MF_CAMERA) && mi && mi->camera[0]) {
                StringCchPrintfW(line, 512, L"相机：%s", mi->camera);
                meta_line(pb.mem, line, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            }
            if (panels_meta_field_on(MF_LENS) && mi && mi->lens[0]) {
                StringCchPrintfW(line, 512, L"镜头：%s", mi->lens);
                meta_line(pb.mem, line, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            }
            if (panels_meta_field_on(MF_APERTURE) && mi && mi->hasFNumber) {
                StringCchPrintfW(line, 512, L"光圈：f/%.1f", mi->fNumber);
                meta_line(pb.mem, line, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            }
            if (panels_meta_field_on(MF_SHUTTER) && mi && mi->hasExposure) {
                wchar_t ex[64];
                format_exposure_text(mi->exposure, ex, 64);
                StringCchPrintfW(line, 512, L"快门：%s", ex);
                meta_line(pb.mem, line, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            }
            if (panels_meta_field_on(MF_ISO) && mi && mi->hasIso) {
                StringCchPrintfW(line, 512, L"ISO：%u", mi->iso);
                meta_line(pb.mem, line, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            }
            if (panels_meta_field_on(MF_FOCAL) && mi && mi->hasFocal) {
                StringCchPrintfW(line, 512, L"焦距：%.0f mm", mi->focal);
                meta_line(pb.mem, line, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            }
            if (panels_meta_field_on(MF_DURATION) && video) {
                LONGLONG dur = 0;
                if (mi && mi->hasDuration) dur = mi->duration;
                if (dur <= 0 && s_pvCount == 1 && _wcsicmp(s_pv[0].path, fe->path) == 0)
                    dur = video_duration(s_video);
                if (dur > 0) {
                    wchar_t ts[32];
                    video_format_time(dur, ts, 32);
                    StringCchPrintfW(line, 512, L"时长：%s", ts);
                    meta_line(pb.mem, line, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
                }
            }
            if (panels_meta_field_on(MF_TYPE))
                meta_line(pb.mem, buf, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            if (panels_meta_field_on(MF_DIMENSIONS)) {
                BOOL exotic = ext_group(fe->ext) == 2 || ext_group(fe->ext) == 4 ||
                              ext_group(fe->ext) == 5 || _wcsicmp(fe->ext, L"ai") == 0;
                if (!exotic && !fe->isDir && s_pvCount == 1 && !s_pv[0].loading &&
                    _wcsicmp(s_pv[0].path, fe->path) == 0 && s_pv[0].w > 0)
                    StringCchPrintfW(dims, 64, L"尺寸：%d × %d", s_pv[0].w, s_pv[0].h);
                else if (mi && mi->hasVideoSize)
                    StringCchPrintfW(dims, 64, L"尺寸：%d × %d", mi->videoW, mi->videoH);
                else if (fe->pixW > 0)
                    StringCchPrintfW(dims, 64, L"尺寸：%d × %d", fe->pixW, fe->pixH);
                else
                    StringCchPrintfW(dims, 64, L"尺寸：—");
                meta_line(pb.mem, dims, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            }
            format_size(fe->size, sizebuf, 64);
            format_datetime(fe->mtime, date, 64);
            if (panels_meta_field_on(MF_SIZE) && panels_meta_field_on(MF_MODIFIED)) {
                StringCchPrintfW(buf, 512, L"大小：%s    修改：%s", sizebuf, date);
                meta_line(pb.mem, buf, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            } else if (panels_meta_field_on(MF_SIZE)) {
                StringCchPrintfW(buf, 512, L"大小：%s", sizebuf);
                meta_line(pb.mem, buf, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            } else if (panels_meta_field_on(MF_MODIFIED)) {
                StringCchPrintfW(buf, 512, L"修改：%s", date);
                meta_line(pb.mem, buf, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
            }
        }
        /* 星级 */
        draw_text(pb.mem, L"星级：", r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_TOP | DT_SINGLELINE);
        draw_stars_row(pb.mem, m ? m->rating : 0, r.left + S(44), r.top + S(8), S(4), S(2));
        r.top += lineH + S(2);
        /* 色标 */
        StringCchPrintfW(buf, 512, L"色标：%s", m ? color_name(m->color) : L"无");
        meta_line(pb.mem, buf, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
        if (m && m->color) draw_badge_dot(pb.mem, rc.right - S(18), r.top - S(13), S(4), m->color, FALSE);
        StringCchPrintfW(buf, 512, L"旗标：%s", m && m->flag == FLAG_KEEP ? L"保留" :
                         (m && m->flag == FLAG_REJECT ? L"排除" : L"无"));
        meta_line(pb.mem, buf, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
        if (panels_meta_field_on(MF_KEYWORDS)) {
            StringCchPrintfW(buf, 512, L"关键词：%s", (m && m->keywords[0]) ? m->keywords : L"—");
            meta_line(pb.mem, buf, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
        }
        if (panels_meta_field_on(MF_AUTHOR) && m && (m->author[0] || m->copyright[0])) {
            StringCchPrintfW(buf, 512, L"作者：%s    版权：%s",
                             m->author[0] ? m->author : L"—", m->copyright[0] ? m->copyright : L"—");
            meta_line(pb.mem, buf, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
        }
        if (panels_meta_field_on(MF_NOTE) && m && m->note[0]) {
            StringCchPrintfW(buf, 512, L"备注：%s", m->note);
            meta_line(pb.mem, buf, &r, lineH, CLR_TEXT_DIM, g.fontSmall);
        }
    }
    paint_end(&pb);
}

static LRESULT CALLBACK meta_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: meta_paint(hwnd); return 0;
    case WM_LBUTTONDOWN: notes_activate(NOTE_META); return 0;
    case WM_LBUTTONDBLCLK: notes_activate(NOTE_META); app_big_open(); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND panel_meta_create(HWND parent)
{
    return CreateWindowExW(0, META_CLASS, L"", WS_CHILD | WS_VISIBLE,
                           0, 0, 10, 10, parent, NULL, g.inst, NULL);
}

void panels_meta_invalidate(void)
{
    if (g.meta) InvalidateRect(g.meta, NULL, FALSE);
}

/* ========================= 快速标记便签 ========================= */

#define QUICK_CLASS L"PBQuick"

static HWND s_quickEdit = NULL;
static WNDPROC s_quickEditOld = NULL;

static Meta *quick_meta(void)
{
    FileEntry *fe = app_first_selected();
    if (!fe) fe = view_focused_entry();
    if (!fe || fe->isDir) return NULL;
    return db_get(fe->path);
}

static void quick_apply_keyword(HWND hwnd)
{
    wchar_t kw[160], *p;
    int i, applied = 0;
    if (!s_quickEdit) return;
    GetWindowTextW(s_quickEdit, kw, 160);
    p = kw;
    while (*p == L' ' || *p == L'\t') p++;
    if (p != kw) memmove(kw, p, (wcslen(p) + 1) * sizeof(wchar_t));
    {
        int n = lstrlenW(kw);
        while (n > 0 && (kw[n - 1] == L' ' || kw[n - 1] == L'\t')) kw[--n] = 0;
    }
    if (!kw[0]) return;
    for (i = 0; i < g.viewCount; i++) {
        FileEntry *fe = g.view[i];
        Meta *m;
        if (!fe->selected || fe->isDir) continue;
        m = db_get_or_create(fe->path);
        if (!m) continue;
        meta_append_keyword(m, kw);
        applied++;
    }
    if (!applied) {
        FileEntry *fe = view_focused_entry();
        if (fe && !fe->isDir) {
            Meta *m = db_get_or_create(fe->path);
            if (m) { meta_append_keyword(m, kw); applied++; }
        }
    }
    if (applied) {
        db_mark_dirty();
        app_notify_meta_changed();
    }
    SetWindowTextW(s_quickEdit, L"");
    InvalidateRect(hwnd, NULL, FALSE);
}

static LRESULT CALLBACK quick_edit_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_KEYDOWN && wp == VK_RETURN) {
        quick_apply_keyword(GetParent(hwnd));
        return 0;
    }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
        SetWindowTextW(hwnd, L"");
        return 0;
    }
    if (msg == WM_CHAR && wp == VK_RETURN) return 0;
    if (s_quickEditOld) return CallWindowProcW(s_quickEditOld, hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void quick_star_rects(RECT client, RECT *out)
{
    int i, r = S(7), gap = S(6), x = S(48);
    int cy = S(20);
    (void)client;
    for (i = 0; i < 5; i++) {
        out[i].left = x - S(10);
        out[i].top = cy - S(10);
        out[i].right = x + S(10);
        out[i].bottom = cy + S(10);
        x += r * 2 + gap;
    }
}

static void quick_color_rects(RECT client, RECT *out)
{
    int i, x = S(52), gap = S(26);
    int cy = S(48);
    (void)client;
    for (i = 0; i < 6; i++) {
        out[i].left = x - S(9);
        out[i].top = cy - S(9);
        out[i].right = x + S(9);
        out[i].bottom = cy + S(9);
        x += gap;
    }
}

static void quick_paint(HWND hwnd)
{
    PaintBuf pb;
    RECT rc, r;
    Meta *m = quick_meta();
    static const COLORREF colors[6] = {
        RGB(120, 120, 122), CLR_RED, CLR_YELLOW, CLR_GREEN, CLR_BLUE, CLR_PURPLE
    };
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &rc);
    FillRect(pb.mem, &rc, brush_of(CLR_PANEL));
    r.left = S(10); r.right = S(44); r.top = S(12); r.bottom = S(30);
    draw_text(pb.mem, L"星级", r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    {
        int i, rating = m ? m->rating : 0;
        int cx = S(48), cy = S(20);
        for (i = 0; i < 5; i++) {
            draw_star(pb.mem, cx, cy, S(6), i < rating, i < rating ? CLR_STAR : RGB(88, 88, 90));
            cx += S(20);
        }
    }
    r.left = S(10); r.right = S(44); r.top = S(40); r.bottom = S(58);
    draw_text(pb.mem, L"色标", r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    {
        int i, cur = m ? m->color : 0;
        for (i = 0; i < 6; i++) {
            int cx = S(52) + i * S(26), cy = S(48);
            HBRUSH br, ob;
            HPEN pen, op;
            br = brush_of(colors[i]);
            ob = (HBRUSH)SelectObject(pb.mem, br);
            pen = pen_of(i == cur ? RGB(255, 255, 255) : RGB(40, 40, 42), i == cur ? S(2) : 1);
            op = (HPEN)SelectObject(pb.mem, pen);
            if (i == 0) {
                SelectObject(pb.mem, GetStockObject(NULL_BRUSH));
                Ellipse(pb.mem, cx - S(6), cy - S(6), cx + S(6), cy + S(6));
            } else {
                Ellipse(pb.mem, cx - S(7), cy - S(7), cx + S(7), cy + S(7));
            }
            SelectObject(pb.mem, ob);
            SelectObject(pb.mem, op);
        }
    }
    r.left = S(10); r.right = rc.right - S(10); r.top = S(64); r.bottom = S(80);
    draw_text(pb.mem, L"关键词", r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    {
        RECT kr;
        kr.left = S(10);
        kr.right = rc.right - S(10);
        kr.top = S(82);
        kr.bottom = rc.bottom - S(48);
        if (kr.bottom > kr.top + S(10)) {
            const wchar_t *kw = (m && m->keywords[0]) ? m->keywords : L"—";
            draw_text(pb.mem, kw, kr, (m && m->keywords[0]) ? CLR_TEXT_DIM : CLR_TEXT_FAINT,
                      g.fontSmall, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
        }
    }
    {
        RECT hr;
        hr.left = S(10);
        hr.right = rc.right - S(10);
        hr.bottom = rc.bottom - S(30);
        hr.top = hr.bottom - S(14);
        draw_text(pb.mem, L"回车添加到选中项", hr, CLR_TEXT_FAINT, g.fontSmall,
                  DT_LEFT | DT_TOP | DT_SINGLELINE);
    }
    paint_end(&pb);
}

static LRESULT CALLBACK quick_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        s_quickEdit = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            0, 0, 10, 10, hwnd, (HMENU)1, g.inst, NULL);
        if (s_quickEdit) {
            SendMessageW(s_quickEdit, WM_SETFONT, (WPARAM)g.fontUI, TRUE);
            SendMessageW(s_quickEdit, EM_SETLIMITTEXT, 150, 0);
            SendMessageW(s_quickEdit, 0x1501, TRUE, (LPARAM)L"输入关键词，回车添加");
            s_quickEditOld = (WNDPROC)SetWindowLongPtrW(s_quickEdit, GWLP_WNDPROC,
                                                       (LONG_PTR)quick_edit_proc);
        }
        return 0;
    }
    case WM_SIZE:
        if (s_quickEdit) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            SetWindowPos(s_quickEdit, NULL, S(8), rc.bottom - S(28),
                         rc.right - S(16), S(24), SWP_NOZORDER);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: quick_paint(hwnd); return 0;
    case WM_CTLCOLOREDIT: {
        HDC hdc = (HDC)wp;
        SetBkColor(hdc, RGB(24, 24, 24));
        SetTextColor(hdc, RGB(235, 235, 235));
        return (LRESULT)brush_of(RGB(24, 24, 24));
    }
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp), i;
        RECT stars[5], colors[6];
        RECT rc;
        Meta *m;
        notes_activate(NOTE_QUICK);
        GetClientRect(hwnd, &rc);
        quick_star_rects(rc, stars);
        for (i = 0; i < 5; i++) {
            if (x >= stars[i].left && x < stars[i].right && y >= stars[i].top && y < stars[i].bottom) {
                int rating = (m = quick_meta()) ? m->rating : 0;
                app_mark_selection(0, rating == i + 1 ? 0 : i + 1);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }
        quick_color_rects(rc, colors);
        for (i = 0; i < 6; i++) {
            if (x >= colors[i].left && x < colors[i].right && y >= colors[i].top && y < colors[i].bottom) {
                int cur = (m = quick_meta()) ? m->color : 0;
                app_mark_selection(1, cur == i ? COLOR_NONE : i);
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK:
        notes_activate(NOTE_QUICK);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND panel_quick_create(HWND parent)
{
    return CreateWindowExW(0, QUICK_CLASS, L"", WS_CHILD | WS_VISIBLE,
                           0, 0, 10, 10, parent, NULL, g.inst, NULL);
}

/* ========================= 筛选面板 ========================= */

typedef struct { RECT rc; int kind; int value; } FilterHit;
enum { FH_STAR = 1, FH_COLOR, FH_FLAG, FH_TYPE, FH_DATE, FH_KEYWORD, FH_CLEAR, FH_SAVE };
static FilterHit s_hits[96];
static int s_hitCount = 0;

typedef struct { wchar_t name[80]; int count; } KwItem;
static KwItem s_keywords[8];
static int s_keywordCount = 0;

static void add_keyword_count(KwItem *arr, int *count, int cap, const wchar_t *kw, int weight)
{
    int i;
    for (i = 0; i < *count; i++) {
        if (_wcsicmp(arr[i].name, kw) == 0) { arr[i].count += weight; return; }
    }
    if (*count < cap) {
        str_copy(arr[*count].name, 80, kw);
        arr[*count].count = weight;
        (*count)++;
    }
}

void panels_filter_set_keywords(void)
{
    KwItem all[64];
    KwItem selected;
    int allCount = 0, i, j;
    memset(all, 0, sizeof(all));
    for (i = 0; i < g.fileCount; i++) {
        Meta *m = db_get(g.files[i].path);
        wchar_t *p, *q;
        if (!m || !m->keywords[0]) continue;
        p = m->keywords;
        while (*p) {
            wchar_t tok[80];
            int n;
            while (*p == L';' || *p == L' ' || *p == L',') p++;
            q = p;
            while (*q && *q != L';' && *q != L',') q++;
            n = (int)(q - p);
            while (n > 0 && p[n - 1] == L' ') n--;
            if (n > 0 && n < 80) {
                memcpy(tok, p, (size_t)n * sizeof(wchar_t));
                tok[n] = 0;
                add_keyword_count(all, &allCount, 64, tok, 1);
            }
            p = q;
        }
    }
    for (i = 1; i < allCount; i++) {
        KwItem tmp = all[i];
        j = i - 1;
        while (j >= 0 && all[j].count < tmp.count) { all[j + 1] = all[j]; j--; }
        all[j + 1] = tmp;
    }
    s_keywordCount = 0;
    if (g.filter.keyword[0]) {
        str_copy(selected.name, 80, g.filter.keyword);
        selected.count = 0;
        for (i = 0; i < allCount; i++) if (_wcsicmp(all[i].name, selected.name) == 0) selected.count = all[i].count;
        s_keywords[s_keywordCount++] = selected;
    }
    for (i = 0; i < allCount && s_keywordCount < 5; i++) {
        if (g.filter.keyword[0] && _wcsicmp(all[i].name, g.filter.keyword) == 0) continue;
        s_keywords[s_keywordCount++] = all[i];
    }
}

static void add_hit(RECT rc, int kind, int value)
{
    if (s_hitCount < 96) {
        s_hits[s_hitCount].rc = rc;
        s_hits[s_hitCount].kind = kind;
        s_hits[s_hitCount].value = value;
        s_hitCount++;
    }
}

static void draw_chip(HDC hdc, RECT rc, const wchar_t *text, BOOL active, int dotColor)
{
    RECT r = rc;
    draw_round_rect(hdc, r, S(4), active ? CLR_ACCENT_DARK : CLR_PANEL3,
                    active ? CLR_ACCENT : RGB(72, 72, 74));
    if (dotColor >= 0) {
        draw_badge_dot(hdc, rc.left + S(11), rc.top + S(11), S(4), dotColor, active);
        r.left += S(20);
    }
    r.right -= S(3);
    draw_text(hdc, text, r, active ? RGB(255, 255, 255) : CLR_TEXT_DIM, g.fontSmall,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

static void filter_paint(HWND hwnd)
{
    PaintBuf pb;
    RECT rc, r;
    int y;
    static const wchar_t *typeNames[] = { L"全部", L"JPEG", L"RAW", L"PNG", L"PSD", L"PDF", L"其他", L"视频" };
    static const wchar_t *dateNames[] = { L"不限", L"今天", L"近 7 天", L"近 30 天", L"今年" };
    static const wchar_t *colorNames[] = { L"无", L"红", L"黄", L"绿", L"蓝", L"紫" };
    static const wchar_t *flagNames[] = { L"无", L"保留", L"排除" };
    int starVals[6] = { 0, 1, 2, 3, 4, 5 };
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &rc);
    FillRect(pb.mem, &rc, brush_of(CLR_PANEL));
    {
        RECT line;
        line.left = 0; line.right = rc.right; line.top = 0; line.bottom = S(1);
        FillRect(pb.mem, &line, brush_of(CLR_BORDER));
    }
    s_hitCount = 0;
    r.left = S(10); r.right = rc.right - S(10); r.top = S(8); r.bottom = S(28);
    draw_text(pb.mem, L"快速筛选", r, CLR_TEXT, g.fontBold, DT_LEFT | DT_TOP | DT_SINGLELINE);
    {
        RECT cr;
        SIZE sz;
        HFONT old = (HFONT)SelectObject(pb.mem, g.fontSmall);
        GetTextExtentPoint32W(pb.mem, L"清除", 2, &sz);
        SelectObject(pb.mem, old);
        cr.right = rc.right - S(10);
        cr.left = cr.right - sz.cx - S(12);
        cr.top = S(6);
        cr.bottom = S(26);
        draw_text(pb.mem, L"清除", cr, filter_any(&g.filter) ? CLR_ACCENT : CLR_TEXT_FAINT,
                  g.fontSmall, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        add_hit(cr, FH_CLEAR, 0);
    }
    y = S(34);
    r.left = S(10); r.right = S(44); r.top = y; r.bottom = y + S(22);
    draw_text(pb.mem, L"星级", r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    {
        int i;
        int x = S(48), rowY = y;
        int w = S(43), h = S(22), gap = S(3);
        for (i = 0; i < 6; i++) {
            RECT cr;
            wchar_t label[16];
            BOOL active = (g.filter.starMask & (1u << i)) != 0;
            if (i == 0) StringCchPrintfW(label, 16, L"未评");
            else StringCchPrintfW(label, 16, L"%d★", i);
            if (x + w > rc.right - S(8)) { x = S(48); rowY += h + gap; }
            cr.left = x; cr.top = rowY; cr.right = x + w; cr.bottom = rowY + h;
            draw_chip(pb.mem, cr, label, active, -1);
            add_hit(cr, FH_STAR, starVals[i]);
            x += w + gap;
        }
        y = rowY + h + S(6);
    }
    r.left = S(10); r.right = S(44); r.top = y; r.bottom = y + S(22);
    draw_text(pb.mem, L"色标", r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    {
        int i;
        int x = S(48), rowY = y;
        int w = S(43), h = S(22), gap = S(3);
        for (i = 0; i < 6; i++) {
            RECT cr;
            BOOL active = (g.filter.colorMask & (1u << i)) != 0;
            if (x + w > rc.right - S(8)) { x = S(48); rowY += h + gap; }
            cr.left = x; cr.top = rowY; cr.right = x + w; cr.bottom = rowY + h;
            draw_chip(pb.mem, cr, colorNames[i], active, i);
            add_hit(cr, FH_COLOR, i);
            x += w + gap;
        }
        y = rowY + h + S(6);
    }
    r.left = S(10); r.right = S(44); r.top = y; r.bottom = y + S(22);
    draw_text(pb.mem, L"旗标", r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    {
        int i;
        int x = S(48), rowY = y;
        int w = S(64), h = S(22), gap = S(3);
        for (i = 0; i < 3; i++) {
            RECT cr;
            BOOL active = (g.filter.flagMask & (1u << i)) != 0;
            if (x + w > rc.right - S(8)) { x = S(48); rowY += h + gap; }
            cr.left = x; cr.top = rowY; cr.right = x + w; cr.bottom = rowY + h;
            draw_chip(pb.mem, cr, flagNames[i], active, -1);
            add_hit(cr, FH_FLAG, i);
            x += w + gap;
        }
        y = rowY + h + S(6);
    }
    {
        RECT cr;
        wchar_t text[64];
        StringCchPrintfW(text, 64, L"类型：%s", typeNames[clamp_int(g.filter.type, 0, 7)]);
        cr.left = S(10); cr.right = rc.right - S(10); cr.top = y; cr.bottom = y + S(22);
        draw_text(pb.mem, text, cr, g.filter.type ? CLR_ACCENT : CLR_TEXT_DIM, g.fontSmall,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        draw_text(pb.mem, L"▾", cr, CLR_TEXT_FAINT, g.fontSmall, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        add_hit(cr, FH_TYPE, 0);
        y += S(24);
    }
    {
        RECT cr;
        wchar_t text[64];
        StringCchPrintfW(text, 64, L"日期：%s", dateNames[clamp_int(g.filter.date, 0, 4)]);
        cr.left = S(10); cr.right = rc.right - S(10); cr.top = y; cr.bottom = y + S(22);
        draw_text(pb.mem, text, cr, g.filter.date ? CLR_ACCENT : CLR_TEXT_DIM, g.fontSmall,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        draw_text(pb.mem, L"▾", cr, CLR_TEXT_FAINT, g.fontSmall, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        add_hit(cr, FH_DATE, 0);
        y += S(24);
    }
    y += S(2);
    r.left = S(10); r.right = rc.right - S(10); r.top = y; r.bottom = y + S(15);
    draw_text(pb.mem, L"关键词", r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_TOP | DT_SINGLELINE);
    y += S(17);
    if (s_keywordCount == 0) {
        r.left = S(12); r.right = rc.right - S(12); r.top = y; r.bottom = y + S(18);
        draw_text(pb.mem, L"暂无关键词", r, CLR_TEXT_FAINT, g.fontSmall, DT_LEFT | DT_TOP | DT_SINGLELINE);
        y += S(20);
    } else {
        int i;
        for (i = 0; i < s_keywordCount; i++) {
            RECT cr, calc, nr, cnt;
            BOOL active = g.filter.keyword[0] && _wcsicmp(g.filter.keyword, s_keywords[i].name) == 0;
            wchar_t count[16];
            int rowH;
            StringCchPrintfW(count, 16, L"%d", s_keywords[i].count);
            cr.left = S(6);
            cr.right = rc.right - S(6);
            cr.top = y;
            calc.left = cr.left + S(8);
            calc.right = cr.right - S(34);
            calc.top = 0;
            calc.bottom = 0;
            if (calc.right < calc.left) calc.right = calc.left;
            {
                HFONT oldFont = (HFONT)SelectObject(pb.mem, g.fontSmall);
                DrawTextW(pb.mem, s_keywords[i].name, -1, &calc,
                          DT_LEFT | DT_TOP | DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
                SelectObject(pb.mem, oldFont);
            }
            rowH = calc.bottom - calc.top + S(4);
            if (rowH < S(19)) rowH = S(19);
            cr.bottom = cr.top + rowH;
            if (active) draw_round_rect(pb.mem, cr, S(3), CLR_SEL, CLR_SEL);
            nr = cr;
            nr.left += S(8);
            nr.right -= S(34);
            nr.top += S(1);
            nr.bottom -= S(1);
            draw_text(pb.mem, s_keywords[i].name, nr, active ? RGB(255, 255, 255) : CLR_TEXT_DIM,
                      g.fontSmall, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
            cnt = cr;
            cnt.left = cr.right - S(30);
            cnt.right -= S(6);
            cnt.top += S(2);
            cnt.bottom = cnt.top + S(15);
            draw_text(pb.mem, count, cnt, CLR_TEXT_FAINT, g.fontSmall,
                      DT_RIGHT | DT_TOP | DT_SINGLELINE);
            add_hit(cr, FH_KEYWORD, i);
            y = cr.bottom + S(1);
        }
    }
    paint_end(&pb);
}

static void filter_type_menu(void)
{
    static const wchar_t *names[] = { L"全部", L"JPEG", L"RAW", L"PNG", L"PSD", L"PDF", L"其他", L"视频" };
    HMENU menu = CreatePopupMenu();
    POINT pt;
    int i, cmd;
    if (!menu) return;
    for (i = 0; i < 8; i++) {
        UINT flags = MF_STRING | (g.filter.type == i ? MF_CHECKED : 0);
        AppendMenuW(menu, flags, (UINT_PTR)(i + 1), names[i]);
    }
    GetCursorPos(&pt);
    SetForegroundWindow(g.hwnd);
    cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.hwnd, NULL);
    DestroyMenu(menu);
    if (cmd > 0) {
        g.filter.type = cmd - 1;
        app_apply_filter();
        if (g.filterWnd) InvalidateRect(g.filterWnd, NULL, FALSE);
    }
}

static void filter_date_menu(void)
{
    static const wchar_t *names[] = { L"不限", L"今天", L"近 7 天", L"近 30 天", L"今年" };
    HMENU menu = CreatePopupMenu();
    POINT pt;
    int i, cmd;
    if (!menu) return;
    for (i = 0; i < 5; i++) {
        UINT flags = MF_STRING | (g.filter.date == i ? MF_CHECKED : 0);
        AppendMenuW(menu, flags, (UINT_PTR)(i + 1), names[i]);
    }
    GetCursorPos(&pt);
    SetForegroundWindow(g.hwnd);
    cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.hwnd, NULL);
    DestroyMenu(menu);
    if (cmd > 0) {
        g.filter.date = cmd - 1;
        app_apply_filter();
        if (g.filterWnd) InvalidateRect(g.filterWnd, NULL, FALSE);
    }
}

static void filter_click(int x, int y)
{
    int i;
    for (i = 0; i < s_hitCount; i++) {
        RECT rc = s_hits[i].rc;
        if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom) {
            FilterHit *h = &s_hits[i];
            if (h->kind == FH_CLEAR) {
                app_command(ID_CLEAR_FILTER);
            } else if (h->kind == FH_SAVE) {
                app_command(ID_SAVE_SMART);
            } else if (h->kind == FH_TYPE) {
                filter_type_menu();
            } else if (h->kind == FH_DATE) {
                filter_date_menu();
            } else if (h->kind == FH_STAR) {
                g.filter.starMask ^= (1u << h->value);
                app_apply_filter();
                InvalidateRect(g.filterWnd, NULL, FALSE);
            } else if (h->kind == FH_COLOR) {
                g.filter.colorMask ^= (1u << h->value);
                app_apply_filter();
                InvalidateRect(g.filterWnd, NULL, FALSE);
            } else if (h->kind == FH_FLAG) {
                g.filter.flagMask ^= (1u << h->value);
                app_apply_filter();
                InvalidateRect(g.filterWnd, NULL, FALSE);
            } else if (h->kind == FH_KEYWORD) {
                if (h->value < s_keywordCount) {
                    if (_wcsicmp(g.filter.keyword, s_keywords[h->value].name) == 0) g.filter.keyword[0] = 0;
                    else str_copy(g.filter.keyword, 160, s_keywords[h->value].name);
                    app_apply_filter();
                    panels_filter_set_keywords();
                    InvalidateRect(g.filterWnd, NULL, FALSE);
                }
            }
            return;
        }
    }
}

static LRESULT CALLBACK filter_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: filter_paint(hwnd); return 0;
    case WM_LBUTTONDOWN:
        notes_activate(NOTE_FILTER);
        SetFocus(hwnd);
        filter_click(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(NULL, IDC_HAND));
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND panel_filter_create(HWND parent)
{
    return CreateWindowExW(0, FILTER_CLASS, L"", WS_CHILD | WS_VISIBLE,
                           0, 0, 10, 10, parent, NULL, g.inst, NULL);
}

void panels_filter_invalidate(BOOL rebuildKeywords)
{
    if (!g.filterWnd) return;
    if (rebuildKeywords) panels_filter_set_keywords();
    InvalidateRect(g.filterWnd, NULL, FALSE);
}

void panels_invalidate_all(void)
{
    if (g.preview) InvalidateRect(g.preview, NULL, FALSE);
    if (g.meta) InvalidateRect(g.meta, NULL, FALSE);
    if (g.filterWnd) InvalidateRect(g.filterWnd, NULL, FALSE);
    if (g.content) InvalidateRect(g.content, NULL, FALSE);
}

/* ========================= 注册 ========================= */

static BOOL register_one(const wchar_t *cls, WNDPROC proc)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = g.inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = cls;
    wc.style = CS_DBLCLKS;
    return RegisterClassExW(&wc) != 0;
}

BOOL panels_register(HINSTANCE inst)
{
    (void)inst;
    return register_one(PREVIEW_CLASS, preview_proc) &&
           register_one(META_CLASS, meta_proc) &&
           register_one(QUICK_CLASS, quick_proc) &&
           register_one(FILTER_CLASS, filter_proc);
}
