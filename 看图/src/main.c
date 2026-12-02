#include "app.h"

App g;

#define S(v) MulDiv((v), g.dpi, 96)

static HANDLE s_instanceMutex = NULL;
static BOOL s_notesReady = FALSE;
static BOOL s_startMaximized = FALSE;

/* ========================= 选择集合 ========================= */

typedef struct {
    wchar_t **paths;
    int count;
} SelSet;

static SelSet sel_capture(void)
{
    SelSet s;
    int i, cap = 8;
    s.count = 0;
    s.paths = (wchar_t **)xmalloc((size_t)cap * sizeof(wchar_t *));
    for (i = 0; i < g.viewCount; i++) {
        if (g.view[i]->selected) {
            if (s.count >= cap) {
                cap *= 2;
                s.paths = (wchar_t **)xrealloc(s.paths, (size_t)cap * sizeof(wchar_t *));
            }
            s.paths[s.count++] = xwcsdup(g.view[i]->path);
        }
    }
    return s;
}

static void sel_free(SelSet *s)
{
    int i;
    for (i = 0; i < s->count; i++) free(s->paths[i]);
    free(s->paths);
    s->paths = NULL;
    s->count = 0;
}

/* ========================= 路径与字体 ========================= */

static void apply_saved_workspace(void)
{
    const wchar_t *saved = cfg_get(L"workspacePath", NULL);
    if (saved && saved[0]) {
        if (!dir_exists_w(saved)) ensure_dir_w(saved);
        if (dir_exists_w(saved)) {
            str_copy(g.workspace, PB_MAX_PATH, saved);
        } else {
            app_log(L"自定义我的空间不可用，回退到默认: %s", g.workspace);
        }
    }
}

void app_init_paths(void)
{
    wchar_t base[PB_MAX_PATH], pics[PB_MAX_PATH];
    if (!SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, base)) {
        path_join(g.appData, PB_MAX_PATH, base, L"PhotoBridge");
    } else {
        GetTempPathW(PB_MAX_PATH, g.appData);
        str_append(g.appData, PB_MAX_PATH, L"PhotoBridge");
    }
    ensure_dir_w(g.appData);
    path_join(g.cacheDir, PB_MAX_PATH, g.appData, L"cache");
    path_join(g.trashDir, PB_MAX_PATH, g.appData, L"trash");
    path_join(g.dbPath, PB_MAX_PATH, g.appData, L"library.db");
    path_join(g.settingsPath, PB_MAX_PATH, g.appData, L"settings.ini");
    path_join(g.logPath, PB_MAX_PATH, g.appData, L"PhotoBridge.log");
    ensure_dir_w(g.cacheDir);
    ensure_dir_w(g.trashDir);

    if (!SHGetFolderPathW(NULL, CSIDL_MYPICTURES | CSIDL_FLAG_CREATE, NULL, 0, pics)) {
        path_join(g.workspace, PB_MAX_PATH, pics, L"PhotoBridge");
    } else {
        path_join(g.workspace, PB_MAX_PATH, g.appData, L"我的空间");
    }
    ensure_dir_w(g.workspace);

    if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY | CSIDL_FLAG_CREATE, NULL, 0, g.desktop)) {
        wchar_t prof[PB_MAX_PATH];
        g.desktop[0] = 0;
        if (GetEnvironmentVariableW(L"USERPROFILE", prof, PB_MAX_PATH) > 0) {
            path_join(g.desktop, PB_MAX_PATH, prof, L"Desktop");
        }
    }
}

static HFONT make_font(int pt, int weight)
{
    return CreateFontW(-MulDiv(pt, g.dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                       L"Microsoft YaHei UI");
}

void app_init_fonts(void)
{
    g.fontUI = make_font(9, FW_NORMAL);
    g.fontBold = make_font(9, FW_SEMIBOLD);
    g.fontSmall = make_font(8, FW_NORMAL);
    g.fontTitle = make_font(12, FW_SEMIBOLD);
    g.fontLarge = make_font(15, FW_SEMIBOLD);
    g.brushBg = CreateSolidBrush(CLR_BG);
    g.brushPanel = CreateSolidBrush(CLR_PANEL);
    g.brushPanel2 = CreateSolidBrush(CLR_PANEL2);
    g.brushBorder = CreateSolidBrush(CLR_BORDER);
}

/* ========================= 数据加载 ========================= */

static void entries_push(FileEntry **arr, int *count, int *cap,
                         const wchar_t *path, const wchar_t *displayName,
                         int isTrash, int trashIndex, const FILETIME *timeOverride)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    FileEntry *e;
    wchar_t ext[64];
    int isDir;
    if (!path || !path[0]) return;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad)) return;
    isDir = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
    path_ext_of(displayName ? displayName : path, ext, 64);
    if (!isDir && !isTrash && !is_image_ext(ext) && !is_video_ext(ext)) return;
    if (isDir && !isTrash && isTrash == 0 && g.src.kind != SRC_FOLDER) return;
    if (*count >= *cap) {
        *cap = *cap ? *cap * 2 : 64;
        *arr = (FileEntry *)xrealloc(*arr, (size_t)*cap * sizeof(FileEntry));
    }
    e = &(*arr)[(*count)++];
    memset(e, 0, sizeof(*e));
    e->path = xwcsdup(path);
    e->name = xwcsdup(displayName ? displayName : path_basename(path));
    e->ext = xwcsdup(ext);
    e->isDir = isDir;
    e->isVideo = isDir ? 0 : is_video_ext(ext);
    e->isTrash = isTrash;
    e->trashIndex = trashIndex;
    e->size = ((LONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    e->mtime = timeOverride ? *timeOverride : fad.ftLastWriteTime;
}

static void build_source_entries(void)
{
    Source *s = &g.src;
    int cap = 0, count = 0;
    FileEntry *arr = NULL;
    if (s->kind == SRC_FOLDER) {
        scan_folder(s->folder, &arr, &count);
        g.files = arr;
        g.fileCount = count;
        g.fileCap = count;
        return;
    }
    if (s->kind == SRC_COLL) {
        Collection *c = coll_at(s->index);
        int i;
        if (c) {
            for (i = 0; i < c->count; i++) {
                entries_push(&arr, &count, &cap, c->paths[i], NULL, 0, 0, NULL);
            }
        }
    } else if (s->kind == SRC_SMART || s->kind == SRC_LIB) {
        int i;
        for (i = 0; i < db_meta_count(); i++) {
            Meta *m = db_meta_at(i);
            if (!m) continue;
            entries_push(&arr, &count, &cap, m->path, NULL, 0, 0, NULL);
        }
    } else if (s->kind == SRC_TRASH) {
        int i;
        for (i = 0; i < trash_count(); i++) {
            TrashItem *t = trash_at(i);
            if (!t) continue;
            entries_push(&arr, &count, &cap, t->trashPath, path_basename(t->origPath), 1, i, &t->time);
        }
    }
    g.files = arr;
    g.fileCount = count;
    g.fileCap = cap ? cap : count;
}

static int sort_compare(const void *pa, const void *pb)
{
    FileEntry *a = *(FileEntry **)pa;
    FileEntry *b = *(FileEntry **)pb;
    int r = 0;
    if (a->isDir != b->isDir) return a->isDir ? -1 : 1;
    switch (g.sortMode) {
    case 1:
        r = CompareFileTime(&a->mtime, &b->mtime);
        break;
    case 2: {
        Meta *ma = db_get(a->path), *mb = db_get(b->path);
        int ra = ma ? ma->rating : 0, rb = mb ? mb->rating : 0;
        r = ra - rb;
        break;
    }
    case 3:
        if (a->size < b->size) r = -1;
        else if (a->size > b->size) r = 1;
        break;
    case 4: {
        wchar_t ea[32], eb[32];
        path_ext_of(a->path, ea, 32);
        path_ext_of(b->path, eb, 32);
        r = _wcsicmp(ea, eb);
        break;
    }
    default:
        break;
    }
    if (r == 0) r = StrCmpLogicalW(a->name, b->name);
    if (!a->isDir) {
        if (!g.sortAsc) r = -r;
    }
    return r;
}

static void sort_view(void)
{
    if (g.viewCount > 1) qsort(g.view, (size_t)g.viewCount, sizeof(FileEntry *), sort_compare);
}

static BOOL entry_passes_filter(FileEntry *fe)
{
    Meta *m;
    if (g.src.kind == SRC_TRASH) return TRUE;
    if (fe->isDir) return TRUE;
    m = db_get(fe->path);
    return filter_match(fe->path, m, &g.filter, &fe->mtime);
}

static void build_view_list(void)
{
    int i, cap = 0;
    if (g.view) { free(g.view); g.view = NULL; }
    g.viewCount = 0;
    g.viewCap = 0;
    for (i = 0; i < g.fileCount; i++) {
        if (!entry_passes_filter(&g.files[i])) continue;
        if (g.viewCount >= cap) {
            cap = cap ? cap * 2 : 128;
            g.view = (FileEntry **)xrealloc(g.view, (size_t)cap * sizeof(FileEntry *));
            g.viewCap = cap;
        }
        g.view[g.viewCount++] = &g.files[i];
    }
    sort_view();
}

static void sync_search_box(void)
{
    wchar_t cur[256];
    if (!g.search) return;
    GetWindowTextW(g.search, cur, 256);
    if (_wcsicmp(cur, g.filter.search) != 0) {
        SetWindowTextW(g.search, g.filter.search);
    }
}

void app_load_source(Source src, BOOL keepSelection)
{
    BOOL sourceChanged;
    SelSet keep;
    BOOL hasKeep = keepSelection && g.viewCount > 0;
    sourceChanged = (g.src.kind != src.kind) ||
                    (src.kind == SRC_COLL && g.src.index != src.index) ||
                    (src.kind == SRC_SMART && g.src.index != src.index) ||
                    (src.kind == SRC_FOLDER && _wcsicmp(g.src.folder, src.folder) != 0);
    if (sourceChanged) {
        /* 只有真正切换来源时才清预览缓存；删除/刷新同一文件夹时保留，
           删除后返回上一张可以直接命中缓存，不再重新加载一遍。 */
        panels_preview_invalidate_cache();
        image_clear_memory();
    }
    image_thumb_cancel();
    memset(&keep, 0, sizeof(keep));
    if (hasKeep) keep = sel_capture();
    free_entries(g.files, g.fileCount);
    g.files = NULL;
    g.fileCount = g.fileCap = 0;
    if (g.view) { free(g.view); g.view = NULL; }
    g.viewCount = g.viewCap = 0;
    g.anchorView = -1;
    g.gen++;
    g.src = src;
    if (src.kind == SRC_FOLDER) {
        str_copy(g.curDir, PB_MAX_PATH, src.folder);
    }
    build_source_entries();
    build_view_list();
    if (!keepSelection) g.scrollY = 0;
    view_data_changed();
    if (hasKeep && keep.count > 0) {
        view_select_paths((const wchar_t **)keep.paths, keep.count);
        g.anchorView = -1;
        {
            int i;
            for (i = 0; i < g.viewCount; i++) if (g.view[i]->selected) { g.anchorView = i; break; }
        }
    } else {
        app_selection_changed();
    }
    sel_free(&keep);
    panels_filter_set_keywords();
    panels_filter_invalidate(FALSE);
    panels_meta_invalidate();
    if (src.kind == SRC_FOLDER) watch_start(src.folder);
    else watch_stop();
    sync_search_box();
    app_update_title();
    app_update_status();
    SetTimer(g.hwnd, TIMER_PREVIEW, 30, NULL);
}

void app_reload(void)
{
    app_load_source(g.src, TRUE);
}

void app_apply_filter(void)
{
    SelSet keep = sel_capture();
    build_view_list();
    view_data_changed();
    if (keep.count > 0) {
        view_select_paths((const wchar_t **)keep.paths, keep.count);
        g.anchorView = -1;
        {
            int i;
            for (i = 0; i < g.viewCount; i++) if (g.view[i]->selected) { g.anchorView = i; break; }
        }
    } else {
        app_selection_changed();
    }
    sel_free(&keep);
    panels_filter_set_keywords();
    panels_filter_invalidate(FALSE);
    if (g.meta) InvalidateRect(g.meta, NULL, FALSE);
    app_update_status();
}

void app_apply_search(void)
{
    if (g.hwnd) SetTimer(g.hwnd, TIMER_SEARCH, 260, NULL);
}

/* ========================= 选择与标记 ========================= */

int app_selected_count(void)
{
    int i, n = 0;
    for (i = 0; i < g.viewCount; i++) if (g.view[i]->selected) n++;
    return n;
}

int app_get_selected_view_indices(int *out, int max)
{
    int i, n = 0;
    for (i = 0; i < g.viewCount && n < max; i++) {
        if (g.view[i]->selected) out[n++] = i;
    }
    return n;
}

FileEntry *app_first_selected(void)
{
    int i;
    for (i = 0; i < g.viewCount; i++) if (g.view[i]->selected) return g.view[i];
    return NULL;
}

void app_selection_changed(void)
{
    notes_activate(NOTE_CONTENT);
    if (g.meta) InvalidateRect(g.meta, NULL, FALSE);
    if (g.quick) InvalidateRect(g.quick, NULL, FALSE);
    if (g.hwnd) SetTimer(g.hwnd, TIMER_PREVIEW, 30, NULL);
    app_update_status();
}

void app_notify_meta_changed(void)
{
    panels_filter_set_keywords();
    if (g.content) InvalidateRect(g.content, NULL, FALSE);
    if (g.meta) InvalidateRect(g.meta, NULL, FALSE);
    if (g.quick) InvalidateRect(g.quick, NULL, FALSE);
    if (g.filterWnd) InvalidateRect(g.filterWnd, NULL, FALSE);
    if (g.bigHwnd) InvalidateRect(g.bigHwnd, NULL, FALSE);
    if (g.compareHwnd) InvalidateRect(g.compareHwnd, NULL, FALSE);
    app_update_status();
}

void app_mark_selection(int kind, int value)
{
    int i, changed = 0;
    for (i = 0; i < g.viewCount; i++) {
        FileEntry *fe = g.view[i];
        Meta *m;
        if (!fe->selected || fe->isDir) continue;
        m = db_get_or_create(fe->path);
        if (!m) continue;
        if (kind == 0) m->rating = clamp_int(value, 0, 5);
        else if (kind == 1) m->color = clamp_int(value, 0, 5);
        else m->flag = clamp_int(value, 0, 2);
        changed++;
    }
    if (changed) {
        db_mark_dirty();
        app_notify_meta_changed();
    }
}

void app_mark_path(const wchar_t *path, int kind, int value)
{
    Meta *m;
    if (!path) return;
    m = db_get_or_create(path);
    if (!m) return;
    if (kind == 0) m->rating = clamp_int(value, 0, 5);
    else if (kind == 1) m->color = clamp_int(value, 0, 5);
    else m->flag = clamp_int(value, 0, 2);
    db_mark_dirty();
    app_notify_meta_changed();
}

/* ========================= 标题与状态 ========================= */

void app_update_title(void)
{
    wchar_t title[400];
    const wchar_t *label = g.src.label[0] ? g.src.label : L"照片资产管理";
    StringCchPrintfW(title, 400, L"%s — %s", PB_APPNAME, label);
    if (g.hwnd) SetWindowTextW(g.hwnd, title);
}

void app_update_status(void)
{
    if (g.status) InvalidateRect(g.status, NULL, FALSE);
}

static void status_paint(HWND hwnd)
{
    PaintBuf pb;
    RECT rc, r;
    wchar_t left[200], mid[900], right[200];
    int images = 0, videos = 0, dirs = 0, selected = 0, i;
    for (i = 0; i < g.viewCount; i++) {
        if (g.view[i]->isDir) dirs++;
        else if (g.view[i]->isVideo) videos++;
        else images++;
        if (g.view[i]->selected) selected++;
    }
    if (videos && dirs) StringCchPrintfW(left, 200, L"共 %d 张照片 · %d 个视频 · %d 个文件夹 · 选中 %d 项", images, videos, dirs, selected);
    else if (videos) StringCchPrintfW(left, 200, L"共 %d 张照片 · %d 个视频 · 选中 %d 项", images, videos, selected);
    else if (dirs) StringCchPrintfW(left, 200, L"共 %d 张照片 · %d 个文件夹 · 选中 %d 项", images, dirs, selected);
    else StringCchPrintfW(left, 200, L"共 %d 张照片 · 选中 %d 项", images, selected);
    if (filter_any(&g.filter)) filter_describe(&g.filter, mid, 900);
    else {
        StringCchPrintfW(mid, 900, L"%s", g.src.label[0] ? g.src.label : L"");
    }
    if (g.src.kind == SRC_FOLDER && g.curDir[0]) {
        StringCchPrintfW(right, 200, L"%s · 缓存 %d",
                         is_workspace_path(g.curDir) ? L"本地空间（可写）" : L"外部目录",
                         image_cache_count());
    } else {
        StringCchPrintfW(right, 200, L"%s · 缓存 %d",
                         g.src.kind == SRC_TRASH ? L"回收站" : L"索引库", image_cache_count());
    }
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &rc);
    FillRect(pb.mem, &rc, brush_of(CLR_PANEL));
    {
        RECT line = rc;
        line.bottom = line.top + 1;
        FillRect(pb.mem, &line, brush_of(CLR_BORDER));
    }
    r.left = S(12); r.right = rc.right * 42 / 100; r.top = 0; r.bottom = rc.bottom;
    draw_text(pb.mem, left, r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    r.left = rc.right * 42 / 100 + S(8); r.right = rc.right * 78 / 100;
    draw_text(pb.mem, mid, r, CLR_TEXT_FAINT, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    r.left = rc.right * 78 / 100 + S(8); r.right = rc.right - S(10);
    draw_text(pb.mem, right, r, CLR_TEXT_FAINT, g.fontSmall, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    paint_end(&pb);
}

static LRESULT CALLBACK status_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: status_paint(hwnd); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ========================= 工具栏 ========================= */

#define TOOLBAR_CLASS L"PBToolbar"
#define TB_COUNT 5

typedef struct { int id; const wchar_t *text; RECT rc; } TbButton;
static TbButton s_tbButtons[TB_COUNT] = {
    { ID_VIEW_GRID, L"缩略图", {0} },
    { ID_VIEW_DETAILS, L"详细", {0} },
    { ID_REFRESH, L"刷新", {0} },
    { ID_NEW_FOLDER, L"新建文件夹", {0} },
    { ID_TB_OPTIONS, L"便签选项 ▾", {0} }
};
static RECT s_sliderRect;
static RECT s_searchRect;
static int s_tbHover = -1;
static int s_tbTracking = 0;
static int s_sliderDrag = 0;
static int s_pendingThumb = 0;   /* 缩略图尺寸滑块拖动中，防抖后再应用 */
static HWND s_toolbar = NULL;

static int slider_width(void) { return S(170); }
static int search_width(void) { return S(250); }

static void toolbar_layout(HWND hwnd)
{
    RECT rc;
    int x = S(8), i;
    int h = S(46);
    HDC hdc = GetDC(hwnd);
    HFONT old = (HFONT)SelectObject(hdc, g.fontSmall);
    GetClientRect(hwnd, &rc);
    for (i = 0; i < TB_COUNT; i++) {
        SIZE sz;
        int w;
        GetTextExtentPoint32W(hdc, s_tbButtons[i].text, lstrlenW(s_tbButtons[i].text), &sz);
        w = sz.cx + S(24);
        if (w < S(64)) w = S(64);
        s_tbButtons[i].rc.left = x;
        s_tbButtons[i].rc.top = S(8);
        s_tbButtons[i].rc.right = x + w;
        s_tbButtons[i].rc.bottom = S(8) + S(30);
        x += w + S(4);
    }
    SelectObject(hdc, old);
    ReleaseDC(hwnd, hdc);
    s_searchRect.left = rc.right - search_width() - S(8);
    s_searchRect.right = rc.right - S(8);
    s_searchRect.top = S(8);
    s_searchRect.bottom = S(8) + S(30);
    if (g.search) {
        SetWindowPos(g.search, NULL, s_searchRect.left + S(2), s_searchRect.top + S(2),
                     s_searchRect.right - s_searchRect.left - S(4),
                     s_searchRect.bottom - s_searchRect.top - S(4),
                     SWP_NOZORDER | SWP_SHOWWINDOW);
    }
    s_sliderRect.left = s_searchRect.left - S(16) - slider_width();
    s_sliderRect.right = s_searchRect.left - S(16);
    s_sliderRect.top = S(4);
    s_sliderRect.bottom = S(42);
    (void)h;
}

static void toolbar_set_thumb(int x)
{
    int trackL = s_sliderRect.left + S(4);
    int trackR = s_sliderRect.right - S(4);
    int t;
    if (x < trackL) x = trackL;
    if (x > trackR) x = trackR;
    t = (x - trackL) * 100 / (trackR - trackL);
    s_pendingThumb = 64 + t * 256 / 100;
    /* 拖动过程中只在停顿后应用，避免每一像素都重新解码整屏缩略图 */
    if (g.hwnd) SetTimer(g.hwnd, TIMER_THUMB_SIZE, 120, NULL);
}

static void toolbar_paint(HWND hwnd)
{
    PaintBuf pb;
    RECT rc;
    int i;
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &rc);
    FillRect(pb.mem, &rc, brush_of(CLR_PANEL2));
    {
        RECT line = rc;
        line.top = rc.bottom - 1;
        FillRect(pb.mem, &line, brush_of(CLR_BORDER));
    }
    for (i = 0; i < TB_COUNT; i++) {
        RECT r = s_tbButtons[i].rc;
        BOOL active = (s_tbButtons[i].id == ID_VIEW_GRID && g.viewMode == 0) ||
                      (s_tbButtons[i].id == ID_VIEW_DETAILS && g.viewMode == 1);
        COLORREF fill = active ? CLR_ACCENT_DARK : (s_tbHover == i ? RGB(58, 58, 60) : CLR_PANEL2);
        COLORREF border = active ? CLR_ACCENT : (s_tbHover == i ? RGB(78, 78, 80) : CLR_PANEL2);
        draw_round_rect(pb.mem, r, S(4), fill, border);
        draw_text(pb.mem, s_tbButtons[i].text, r,
                  active ? RGB(255, 255, 255) : CLR_TEXT, g.fontUI,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    /* 滑块 */
    {
        RECT r = s_sliderRect;
        wchar_t label[64];
        int trackL = r.left + S(4), trackR = r.right - S(4);
        int trackY = r.top + S(28);
        int t = (g.thumbSize - 64) * 100 / 256;
        int kx = trackL + (trackR - trackL) * t / 100;
        HPEN pen, oldPen;
        RECT tr;
        StringCchPrintfW(label, 64, L"缩略图  %d", g.thumbSize);
        tr.left = r.left; tr.right = r.right; tr.top = r.top + S(2); tr.bottom = r.top + S(18);
        draw_text(pb.mem, label, tr, CLR_TEXT_FAINT, g.fontSmall, DT_LEFT | DT_TOP | DT_SINGLELINE);
        pen = CreatePen(PS_SOLID, 2, RGB(74, 74, 76));
        oldPen = (HPEN)SelectObject(pb.mem, pen);
        MoveToEx(pb.mem, trackL, trackY, NULL);
        LineTo(pb.mem, trackR, trackY);
        SelectObject(pb.mem, oldPen);
        DeleteObject(pen);
        pen = CreatePen(PS_SOLID, 2, CLR_ACCENT);
        oldPen = (HPEN)SelectObject(pb.mem, pen);
        MoveToEx(pb.mem, trackL, trackY, NULL);
        LineTo(pb.mem, kx, trackY);
        SelectObject(pb.mem, oldPen);
        DeleteObject(pen);
        {
            HBRUSH br = CreateSolidBrush(RGB(220, 220, 220));
            HBRUSH oldBr = (HBRUSH)SelectObject(pb.mem, br);
            HPEN p2 = CreatePen(PS_SOLID, 1, RGB(40, 40, 40));
            HPEN op2 = (HPEN)SelectObject(pb.mem, p2);
            Ellipse(pb.mem, kx - S(5), trackY - S(5), kx + S(5), trackY + S(5));
            SelectObject(pb.mem, op2);
            SelectObject(pb.mem, oldBr);
            DeleteObject(p2);
            DeleteObject(br);
        }
    }
    /* 搜索框边框 */
    {
        RECT r = s_searchRect;
        HBRUSH br = CreateSolidBrush(RGB(24, 24, 24));
        FillRect(pb.mem, &r, br);
        DeleteObject(br);
        FrameRect(pb.mem, &r, brush_of(RGB(70, 70, 72)));
    }
    paint_end(&pb);
}

static LRESULT CALLBACK toolbar_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: toolbar_layout(hwnd); InvalidateRect(hwnd, NULL, FALSE); return 0;
    case WM_PAINT: toolbar_paint(hwnd); return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_TB_SEARCH && HIWORD(wp) == EN_CHANGE) {
            wchar_t buf[256];
            GetWindowTextW(g.search, buf, 256);
            str_copy(g.filter.search, 256, buf);
            app_apply_search();
            return 0;
        }
        break;
    case WM_CTLCOLOREDIT: {
        HDC hdc = (HDC)wp;
        SetBkColor(hdc, RGB(24, 24, 24));
        SetTextColor(hdc, RGB(235, 235, 235));
        return (LRESULT)brush_of(RGB(24, 24, 24));
    }
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp), i, hover = -1;
        TRACKMOUSEEVENT tme;
        for (i = 0; i < TB_COUNT; i++) {
            RECT r = s_tbButtons[i].rc;
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) { hover = i; break; }
        }
        if (hover != s_tbHover) { s_tbHover = hover; InvalidateRect(hwnd, NULL, FALSE); }
        if (s_sliderDrag) { toolbar_set_thumb(x); InvalidateRect(hwnd, NULL, FALSE); return 0; }
        if (!s_tbTracking) {
            memset(&tme, 0, sizeof(tme));
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            s_tbTracking = 1;
        }
        {
            RECT r = s_sliderRect;
            if (x >= r.left && x < r.right) SetCursor(LoadCursorW(NULL, IDC_HAND));
            else SetCursor(LoadCursorW(NULL, IDC_ARROW));
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        s_tbTracking = 0;
        if (s_tbHover != -1) { s_tbHover = -1; InvalidateRect(hwnd, NULL, FALSE); }
        return 0;
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp), i;
        for (i = 0; i < TB_COUNT; i++) {
            RECT r = s_tbButtons[i].rc;
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) {
                SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(s_tbButtons[i].id, 0), (LPARAM)hwnd);
                return 0;
            }
        }
        {
            RECT r = s_sliderRect;
            if (x >= r.left && x < r.right) {
                s_sliderDrag = 1;
                SetCapture(hwnd);
                toolbar_set_thumb(x);
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (s_sliderDrag) {
            s_sliderDrag = 0;
            ReleaseCapture();
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ========================= 分隔条 ========================= */

#define SPLIT_CLASS L"PBSplitter"
static int s_splitDrag = 0;
static int s_splitWhich = 0;
static int s_splitStartX = 0;
static int s_splitStartW = 0;
static HWND s_splitHover = NULL;

static LRESULT CALLBACK split_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PaintBuf pb;
        RECT rc;
        paint_begin(hwnd, &pb);
        GetClientRect(hwnd, &rc);
        FillRect(pb.mem, &rc, brush_of(CLR_BG));
        {
            RECT line = rc;
            line.left = rc.right / 2 - 1;
            line.right = line.left + 2;
            FillRect(pb.mem, &line, brush_of(s_splitHover == hwnd ? CLR_ACCENT : CLR_BORDER));
        }
        paint_end(&pb);
        return 0;
    }
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(NULL, IDC_SIZEWE));
        return TRUE;
    case WM_MOUSEMOVE:
        if (!s_splitHover) { s_splitHover = hwnd; InvalidateRect(hwnd, NULL, FALSE); }
        if (s_splitDrag && s_splitWhich == GetWindowLongPtrW(hwnd, GWLP_ID)) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(g.hwnd, &pt);
            {
                RECT rc;
                GetClientRect(g.hwnd, &rc);
                if (s_splitWhich == 1) {
                    g.leftW = clamp_int(s_splitStartW + pt.x - s_splitStartX, S(170), rc.right - g.rightW - S(420));
                } else {
                    g.rightW = clamp_int(s_splitStartW - (pt.x - s_splitStartX), S(260), rc.right - g.leftW - S(420));
                }
                SendMessageW(g.hwnd, WM_SIZE, 0, 0);
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        s_splitHover = NULL;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        s_splitDrag = 1;
        s_splitWhich = (int)GetWindowLongPtrW(hwnd, GWLP_ID);
        s_splitStartX = GET_X_LPARAM(lp);
        {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(g.hwnd, &pt);
            s_splitStartX = pt.x;
        }
        s_splitStartW = (s_splitWhich == 1) ? g.leftW : g.rightW;
        SetCapture(hwnd);
        return 0;
    case WM_LBUTTONUP:
        if (s_splitDrag) {
            s_splitDrag = 0;
            ReleaseCapture();
            {
                wchar_t buf[32];
                StringCchPrintfW(buf, 32, L"%d", g.leftW);
                cfg_set(L"leftW", buf);
                StringCchPrintfW(buf, 32, L"%d", g.rightW);
                cfg_set(L"rightW", buf);
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ========================= 菜单 ========================= */

#define OPTIONS_CLASS L"PBOptions"

static const wchar_t *s_noteMenuNames[NOTE_COUNT] = {
    L"文件夹便签", L"内容便签", L"预览便签", L"照片信息便签", L"筛选条件便签", L"快速标记便签"
};

typedef struct { RECT rc; int kind; int value; } OptHit;
enum { OH_NOTE = 1, OH_FIELD, OH_RESET };

static HWND s_optWnd = NULL;
static OptHit s_optHits[48];
static int s_optHitCount = 0;
static int s_optHover = -1;
static int s_optTracked = 0;
static DWORD s_optHideTick = 0;

static int opt_row_h(void) { return S(24); }
static int opt_head_h(void) { return S(28); }
static int opt_pad(void) { return S(10); }
static int opt_width(void) { return S(430); }
static int opt_height(void)
{
    return opt_pad() * 2 + opt_head_h() * 2 + 6 * opt_row_h() + 8 * opt_row_h() +
           S(10) * 2 + S(28);
}

static void add_opt_hit(RECT rc, int kind, int value)
{
    if (s_optHitCount < 48) {
        s_optHits[s_optHitCount].rc = rc;
        s_optHits[s_optHitCount].kind = kind;
        s_optHits[s_optHitCount].value = value;
        s_optHitCount++;
    }
}

static void draw_opt_row(HDC hdc, RECT rc, const wchar_t *text, BOOL on, BOOL hover)
{
    RECT box, tr;
    int bs = S(14);
    if (hover) FillRect(hdc, &rc, brush_of(RGB(46, 46, 49)));
    box.left = rc.left + S(6);
    box.right = box.left + bs;
    box.top = rc.top + (rc.bottom - rc.top - bs) / 2;
    box.bottom = box.top + bs;
    draw_round_rect(hdc, box, S(3), on ? CLR_ACCENT_DARK : RGB(32, 32, 34),
                    on ? CLR_ACCENT : RGB(92, 92, 96));
    if (on) {
        HPEN pen = pen_of(RGB(255, 255, 255), S(2));
        HPEN old = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, box.left + S(3), box.top + bs / 2, NULL);
        LineTo(hdc, box.left + bs / 2 - S(1), box.bottom - S(3));
        LineTo(hdc, box.right - S(3), box.top + S(3));
        SelectObject(hdc, old);
    }
    tr = rc;
    tr.left = box.right + S(8);
    tr.right -= S(4);
    draw_text(hdc, text, tr, on ? RGB(235, 235, 237) : CLR_TEXT_DIM, g.fontSmall,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
}

static void options_paint(HWND hwnd)
{
    PaintBuf pb;
    RECT rc, r;
    int x, y, w, i, pad, rowH, headH, colW, gap;
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &rc);
    FillRect(pb.mem, &rc, brush_of(CLR_PANEL2));
    {
        HPEN pen = pen_of(CLR_BORDER, 1);
        HPEN old = (HPEN)SelectObject(pb.mem, pen);
        HGDIOBJ ob = SelectObject(pb.mem, GetStockObject(NULL_BRUSH));
        Rectangle(pb.mem, 0, 0, rc.right, rc.bottom);
        SelectObject(pb.mem, ob);
        SelectObject(pb.mem, old);
    }
    pad = opt_pad();
    rowH = opt_row_h();
    headH = opt_head_h();
    x = pad;
    y = pad;
    w = rc.right - pad * 2;
    s_optHitCount = 0;
    r.left = x; r.right = x + w; r.top = y; r.bottom = y + headH;
    draw_text(pb.mem, L"便签显示", r, CLR_TEXT, g.fontBold,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    y += headH;
    for (i = 0; i < NOTE_COUNT; i++) {
        RECT cr;
        cr.left = x; cr.right = x + w;
        cr.top = y; cr.bottom = y + rowH;
        draw_opt_row(pb.mem, cr, s_noteMenuNames[i], notes_is_visible(i),
                     s_optHover == s_optHitCount);
        add_opt_hit(cr, OH_NOTE, i);
        y += rowH;
    }
    y += S(10);
    r.left = x; r.right = x + w; r.top = y; r.bottom = y + headH;
    draw_text(pb.mem, L"照片信息字段", r, CLR_TEXT, g.fontBold,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    y += headH;
    gap = S(8);
    colW = (w - gap) / 2;
    for (i = 0; i < MF_COUNT; i++) {
        int col = i % 2, row = i / 2;
        RECT cr;
        cr.left = x + col * (colW + gap);
        cr.right = cr.left + colW;
        cr.top = y + row * rowH;
        cr.bottom = cr.top + rowH;
        draw_opt_row(pb.mem, cr, panels_meta_field_name(i), panels_meta_field_on(i),
                     s_optHover == s_optHitCount);
        add_opt_hit(cr, OH_FIELD, i);
    }
    y += 8 * rowH + S(10);
    {
        RECT cr;
        cr.left = x; cr.right = x + w;
        cr.top = y; cr.bottom = y + S(26);
        if (s_optHover == s_optHitCount) FillRect(pb.mem, &cr, brush_of(RGB(46, 46, 49)));
        draw_text(pb.mem, L"重置便签布局", cr, CLR_ACCENT, g.fontSmall,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        add_opt_hit(cr, OH_RESET, 0);
    }
    paint_end(&pb);
}

static int options_hit(int x, int y)
{
    int i;
    for (i = 0; i < s_optHitCount; i++) {
        RECT rc = s_optHits[i].rc;
        if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom) return i;
    }
    return -1;
}

static void options_apply(HWND hwnd, int hit)
{
    OptHit *h;
    if (hit < 0 || hit >= s_optHitCount) return;
    h = &s_optHits[hit];
    if (h->kind == OH_NOTE) {
        BOOL vis = notes_is_visible(h->value);
        notes_set_visible(h->value, !vis);
        if (h->value == NOTE_PREVIEW && vis) panels_stop_video();
    } else if (h->kind == OH_FIELD) {
        panels_meta_field_toggle(h->value);
    } else if (h->kind == OH_RESET) {
        notes_reset_layout();
    }
    if (g.hwnd) InvalidateRect(g.hwnd, NULL, FALSE);
    InvalidateRect(hwnd, NULL, FALSE);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
}

static LRESULT CALLBACK options_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        options_paint(hwnd);
        return 0;
    case WM_MOUSEMOVE: {
        int hit = options_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (hit != s_optHover) {
            s_optHover = hit;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        if (!s_optTracked) {
            TRACKMOUSEEVENT tme;
            memset(&tme, 0, sizeof(tme));
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);
            s_optTracked = 1;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        s_optTracked = 0;
        if (s_optHover != -1) {
            s_optHover = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        int hit = options_hit(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (hit >= 0) options_apply(hwnd, hit);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            ShowWindow(hwnd, SW_HIDE);
            s_optHover = -1;
            s_optHideTick = GetTickCount();
        }
        return 0;
    case WM_SETCURSOR: {
        POINT pt;
        GetCursorPos(&pt);
        ScreenToClient(hwnd, &pt);
        SetCursor(LoadCursorW(NULL, options_hit(pt.x, pt.y) >= 0 ? IDC_HAND : IDC_ARROW));
        return TRUE;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void show_options_popup(void)
{
    int w = opt_width(), h = opt_height();
    RECT tr, work;
    int x, y;
    POINT pt;
    if (s_optHideTick && GetTickCount() - s_optHideTick < 250) {
        s_optHideTick = 0;
        return;
    }
    s_optHideTick = 0;
    if (!s_optWnd) {
        s_optWnd = CreateWindowExW(WS_EX_TOOLWINDOW, OPTIONS_CLASS, L"",
                                   WS_POPUP, 0, 0, w, h, g.hwnd, NULL, g.inst, NULL);
        if (!s_optWnd) return;
    }
    if (s_tbButtons[TB_COUNT - 1].rc.right > 0) {
        GetWindowRect(g.toolbar, &tr);
        x = tr.left + s_tbButtons[TB_COUNT - 1].rc.left;
        y = tr.top + s_tbButtons[TB_COUNT - 1].rc.bottom + S(4);
    } else {
        GetCursorPos(&pt);
        x = pt.x;
        y = pt.y + S(4);
    }
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        work.left = 0;
        work.top = 0;
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    if (x + w > work.right) x = work.right - w;
    if (x < work.left) x = work.left;
    if (y + h > work.bottom) y = work.bottom - h;
    if (y < work.top) y = work.top;
    SetWindowPos(s_optWnd, HWND_TOP, x, y, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(s_optWnd);
    SetFocus(s_optWnd);
    InvalidateRect(s_optWnd, NULL, FALSE);
}

static void build_menu(HWND hwnd)
{
    HMENU mb = CreateMenu();
    HMENU file = CreatePopupMenu();
    HMENU edit = CreatePopupMenu();
    HMENU view = CreatePopupMenu();
    HMENU label = CreatePopupMenu();
    HMENU rate = CreatePopupMenu();
    HMENU color = CreatePopupMenu();
    HMENU tools = CreatePopupMenu();
    HMENU sort = CreatePopupMenu();
    int i;
    AppendMenuW(file, MF_STRING, ID_OPEN_FOLDER, L"打开文件夹…\tCtrl+O");
    AppendMenuW(file, MF_STRING, ID_IMPORT_FILES, L"导入照片…\tCtrl+I");
    AppendMenuW(file, MF_STRING, ID_IMPORT_FOLDER, L"导入文件夹…");
    AppendMenuW(file, MF_STRING, ID_NEW_FOLDER, L"新建文件夹…\tCtrl+Shift+N");
    AppendMenuW(file, MF_STRING, ID_TOOLS_NEW_SPACE, L"新建本地空间…");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, ID_BATCH_RENAME, L"批量重命名…");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, ID_EXPLORER, L"在资源管理器中显示");
    AppendMenuW(file, MF_STRING, ID_OPEN_APP, L"用默认程序打开");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, ID_DELETE, L"删除到系统回收站\tDel");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, ID_EXIT, L"退出");

    AppendMenuW(edit, MF_STRING, ID_SELECT_ALL, L"全选\tCtrl+A");
    AppendMenuW(edit, MF_STRING, ID_RENAME, L"重命名\tF2");
    AppendMenuW(edit, MF_STRING, ID_METADATA, L"编辑关键词 / 元数据…");
    AppendMenuW(edit, MF_SEPARATOR, 0, NULL);
    AppendMenuW(edit, MF_STRING, ID_MOVE_TO, L"移动到文件夹…");
    AppendMenuW(edit, MF_STRING, ID_COPY_TO, L"复制到文件夹…");

    AppendMenuW(view, MF_STRING, ID_VIEW_GRID, L"缩略图视图\tCtrl+1");
    AppendMenuW(view, MF_STRING, ID_VIEW_DETAILS, L"详细列表\tCtrl+2");
    AppendMenuW(view, MF_SEPARATOR, 0, NULL);
    AppendMenuW(view, MF_STRING, ID_VIEW_BIG, L"大图预览\t空格");
    AppendMenuW(view, MF_STRING, ID_VIEW_COMPARE, L"比较选中照片…\tC");
    AppendMenuW(view, MF_SEPARATOR, 0, NULL);
    AppendMenuW(view, MF_STRING, ID_VIEW_ZOOM_IN, L"放大缩略图\tCtrl+=");
    AppendMenuW(view, MF_STRING, ID_VIEW_ZOOM_OUT, L"缩小缩略图\tCtrl+-");
    AppendMenuW(view, MF_SEPARATOR, 0, NULL);
    AppendMenuW(view, MF_STRING, ID_VIEW_FIT, L"预览适应窗口");
    AppendMenuW(view, MF_STRING, ID_VIEW_100, L"预览实际像素");
    AppendMenuW(view, MF_SEPARATOR, 0, NULL);
    AppendMenuW(view, MF_STRING, ID_VIEW_RESET_NOTES, L"重置便签布局");
    for (i = 0; i <= 5; i++) {
        wchar_t t[16];
        if (i == 0) StringCchPrintfW(t, 16, L"无");
        else StringCchPrintfW(t, 16, L"%d 星", i);
        AppendMenuW(rate, MF_STRING, ID_LABEL_RATE_BASE + i, t);
    }
    AppendMenuW(label, MF_POPUP, (UINT_PTR)rate, L"星级");
    {
        static const wchar_t *names[] = { L"无", L"红色", L"黄色", L"绿色", L"蓝色", L"紫色" };
        for (i = 0; i <= 5; i++) AppendMenuW(color, MF_STRING, ID_LABEL_COLOR_BASE + i, names[i]);
    }
    AppendMenuW(label, MF_POPUP, (UINT_PTR)color, L"色标");
    AppendMenuW(label, MF_SEPARATOR, 0, NULL);
    AppendMenuW(label, MF_STRING, ID_LABEL_KEEP, L"保留\tK");
    AppendMenuW(label, MF_STRING, ID_LABEL_REJECT, L"排除\tX");
    AppendMenuW(label, MF_STRING, ID_LABEL_CLEARFLAG, L"清除旗标\tU");

    AppendMenuW(sort, MF_STRING, ID_SORT_NAME, L"按文件名");
    AppendMenuW(sort, MF_STRING, ID_SORT_DATE, L"按修改日期");
    AppendMenuW(sort, MF_STRING, ID_SORT_RATING, L"按星级");
    AppendMenuW(sort, MF_STRING, ID_SORT_SIZE, L"按文件大小");
    AppendMenuW(sort, MF_STRING, ID_SORT_TYPE, L"按文件类型");
    AppendMenuW(sort, MF_SEPARATOR, 0, NULL);
    AppendMenuW(sort, MF_STRING, ID_SORT_ASC, L"升序");
    AppendMenuW(sort, MF_STRING, ID_SORT_DESC, L"降序");
    AppendMenuW(view, MF_POPUP, (UINT_PTR)sort, L"排序");

    AppendMenuW(tools, MF_STRING, ID_TOOLS_NEW_SPACE, L"新建本地空间…");
    AppendMenuW(tools, MF_STRING, ID_TOOLS_RENAME_SPACE, L"重命名当前空间…");
    AppendMenuW(tools, MF_STRING, ID_TOOLS_REMOVE_SPACE, L"移除当前空间");
    AppendMenuW(tools, MF_SEPARATOR, 0, NULL);
    AppendMenuW(tools, MF_STRING, ID_TOOLS_WORKSPACE, L"打开我的空间");
    AppendMenuW(tools, MF_STRING, ID_TOOLS_SET_WORKSPACE, L"设置我的空间位置…");
    AppendMenuW(tools, MF_SEPARATOR, 0, NULL);
    AppendMenuW(tools, MF_STRING, ID_TOOLS_CLEAR_CACHE, L"清理缩略图缓存");
    AppendMenuW(tools, MF_STRING, ID_TOOLS_REBUILD_CACHE, L"重建缩略图缓存");
    AppendMenuW(tools, MF_SEPARATOR, 0, NULL);
    AppendMenuW(tools, MF_STRING, ID_HELP_SHORTCUTS, L"快捷键…");
    AppendMenuW(tools, MF_STRING, ID_ABOUT, L"关于 图管理");

    AppendMenuW(mb, MF_POPUP, (UINT_PTR)file, L"文件");
    AppendMenuW(mb, MF_POPUP, (UINT_PTR)edit, L"编辑");
    AppendMenuW(mb, MF_POPUP, (UINT_PTR)view, L"视图");
    AppendMenuW(mb, MF_POPUP, (UINT_PTR)label, L"标签");
    AppendMenuW(mb, MF_POPUP, (UINT_PTR)tools, L"工具");
    AppendMenuW(mb, MF_STRING, ID_TB_OPTIONS, L"便签选项");
    SetMenu(hwnd, mb);
}

/* ========================= 命令 ========================= */

/* 删除前记录当前选中项里最靠前的位置；删除后选中顺位补上来的下一张 */
static int delete_anchor_index(void)
{
    int i;
    for (i = 0; i < g.viewCount; i++) {
        if (g.view[i]->selected) return i;
    }
    return -1;
}

static void focus_after_delete(int anchor)
{
    int idx;
    if (anchor < 0 || g.viewCount <= 0) return;
    idx = anchor;
    if (idx >= g.viewCount) idx = g.viewCount - 1;
    view_focus_item(idx, TRUE);
}

static void delete_selection_trash(void)
{
    int i, n = 0, fail = 0;
    int anchor;
    SelSet s;
    if (g.src.kind == SRC_TRASH) {
        int ids[256], count = 0;
        for (i = 0; i < g.viewCount && count < 256; i++) {
            if (g.view[i]->selected) ids[count++] = g.view[i]->trashIndex;
        }
        if (count == 0) return;
        anchor = delete_anchor_index();
        if (!dlg_confirm(L"永久删除选中的回收站项目？此操作不可恢复。", L"永久删除")) return;
        for (i = count - 1; i >= 0; i--) {
            if (!trash_delete_permanent(ids[i])) fail++;
        }
        db_mark_dirty();
        app_load_source(g.src, TRUE);
        focus_after_delete(anchor);
        app_update_status();
        return;
    }
    s = sel_capture();
    if (s.count == 0) { sel_free(&s); return; }
    for (i = 0; i < s.count; i++) {
        if (is_protected_path(s.paths[i])) {
            MessageBoxW(g.hwnd, L"选择中包含系统保护目录，不能删除。", PB_APPNAME, MB_ICONWARNING);
            sel_free(&s);
            return;
        }
    }
    anchor = delete_anchor_index();
    {
        wchar_t msg[600];
        BOOL outside = FALSE;
        for (i = 0; i < s.count; i++) if (!is_workspace_path(s.paths[i])) outside = TRUE;
        StringCchPrintfW(msg, 600,
            L"将选中的 %d 个项目移入 Windows 回收站？\n\n%s删除后可从系统回收站恢复。",
            s.count, outside ? L"这些项目位于“我的空间”之外。\n" : L"");
        if (!dlg_confirm_delete(msg)) { sel_free(&s); return; }
    }
    for (i = 0; i < s.count; i++) {
        if (!delete_entry(s.paths[i])) fail++;
    }
    db_mark_dirty();
    sel_free(&s);
    app_reload();
    focus_after_delete(anchor);
    if (fail) {
        wchar_t msg[200];
        StringCchPrintfW(msg, 200, L"%d 个项目删除失败，可能被其他程序占用。", fail);
        MessageBoxW(g.hwnd, msg, PB_APPNAME, MB_ICONWARNING);
    }
}

void app_delete_selection(BOOL permanent)
{
    (void)permanent;
    delete_selection_trash();
}

void app_restore_trash(void)
{
    int i, count = 0, fail = 0;
    int ids[256];
    for (i = 0; i < g.viewCount && count < 256; i++) {
        if (g.view[i]->selected && g.view[i]->isTrash) ids[count++] = g.view[i]->trashIndex;
    }
    if (count == 0) return;
    for (i = count - 1; i >= 0; i--) {
        wchar_t out[PB_MAX_PATH];
        if (!trash_restore(ids[i], out, PB_MAX_PATH)) fail++;
    }
    db_mark_dirty();
    app_load_source(g.src, TRUE);
    if (fail) MessageBoxW(g.hwnd, L"部分项目恢复失败。", PB_APPNAME, MB_ICONWARNING);
}

void app_empty_trash(void)
{
    int n = trash_count();
    wchar_t msg[300];
    if (n == 0) { MessageBoxW(g.hwnd, L"回收站已为空。", PB_APPNAME, MB_ICONINFORMATION); return; }
    StringCchPrintfW(msg, 300, L"永久删除回收站中的 %d 个项目？此操作不可恢复。", n);
    if (!dlg_confirm(msg, L"清空回收站")) return;
    trash_empty_all();
    db_mark_dirty();
    if (g.src.kind == SRC_TRASH) app_load_source(g.src, FALSE);
    app_update_status();
}

void app_move_or_copy_selection(BOOL copy)
{
    wchar_t target[PB_MAX_PATH];
    SelSet s;
    int i, fail = 0, done = 0;
    if (g.src.kind == SRC_TRASH) return;
    s = sel_capture();
    if (s.count == 0) { sel_free(&s); return; }
    dlg_choose_folder(target, PB_MAX_PATH, copy ? L"复制到文件夹" : L"移动到文件夹");
    if (!target[0]) { sel_free(&s); return; }
    if (is_protected_path(target)) {
        MessageBoxW(g.hwnd, L"目标位置受系统保护。", PB_APPNAME, MB_ICONWARNING);
        sel_free(&s);
        return;
    }
    if (!is_workspace_path(target) && !dlg_confirm(L"目标位于“我的空间”之外，是否继续？", copy ? L"复制" : L"移动")) {
        sel_free(&s);
        return;
    }
    for (i = 0; i < s.count; i++) {
        wchar_t dest[PB_MAX_PATH];
        BOOL ok;
        if (copy) ok = copy_entry_to_dir(s.paths[i], target, dest, PB_MAX_PATH);
        else ok = move_entry_to_dir(s.paths[i], target, dest, PB_MAX_PATH);
        if (ok) {
            if (!copy) db_rename_path(s.paths[i], dest);
            done++;
        } else fail++;
    }
    sel_free(&s);
    if (!copy) db_mark_dirty();
    app_reload();
    if (fail) {
        wchar_t msg[200];
        StringCchPrintfW(msg, 200, L"完成 %d 个，失败 %d 个（可能目标中已有同名项目）。", done, fail);
        MessageBoxW(g.hwnd, msg, PB_APPNAME, MB_ICONINFORMATION);
    }
}

void app_add_selection_to_collection(int collIndex)
{
    int i, added = 0;
    if (!coll_at(collIndex)) return;
    for (i = 0; i < g.viewCount; i++) {
        if (g.view[i]->selected && !g.view[i]->isDir) {
            coll_add_path(collIndex, g.view[i]->path);
            added++;
        }
    }
    if (added) {
        db_mark_dirty();
        app_update_status();
    }
}

void app_toggle_filter_type(void)
{
    g.filter.type = (g.filter.type + 1) % 8;
    app_apply_filter();
}

void app_toggle_filter_date(void)
{
    g.filter.date = (g.filter.date + 1) % 5;
    app_apply_filter();
}

static int thumb_bucket(int size)
{
    if (size < 64) size = 64;
    if (size > 512) size = 512;
    return ((size + 31) / 32) * 32;
}

void app_set_thumb_size(int size)
{
    int old = g.thumbSize;
    g.thumbSize = clamp_int(size, 64, 320);
    {
        wchar_t buf[16];
        StringCchPrintfW(buf, 16, L"%d", g.thumbSize);
        cfg_set(L"thumbSize", buf);
    }
    /* 缩略图按 32px 分桶缓存，桶未变化时只需重排布局，不用重新解码 */
    if (thumb_bucket(old) != thumb_bucket(g.thumbSize)) {
        view_set_thumb_size();
    } else {
        view_update_scroll();
        view_invalidate();
    }
    if (g.toolbar) InvalidateRect(g.toolbar, NULL, FALSE);
}

void app_refresh_tree(void)
{
    tree_refresh();
}

void app_open_folder(const wchar_t *path)
{
    Source s;
    if (!path || !dir_exists_w(path)) {
        MessageBoxW(g.hwnd, L"文件夹不存在或无法访问。", PB_APPNAME, MB_ICONWARNING);
        return;
    }
    memset(&s, 0, sizeof(s));
    s.kind = SRC_FOLDER;
    str_copy(s.folder, PB_MAX_PATH, path);
    str_copy(s.label, 160, path_basename(path));
    {
        int si = space_index_of_path(path);
        if (si >= 0) {
            const wchar_t *nm = space_name(si);
            str_copy(s.label, 160, nm[0] ? nm : L"本地空间");
        } else if (g.desktop[0] && _wcsicmp(path, g.desktop) == 0) {
            str_copy(s.label, 160, L"桌面");
        }
    }
    app_load_source(s, FALSE);
    tree_reveal(path);
}

void app_navigate_folder(const wchar_t *path)
{
    app_open_folder(path);
}

void app_open_workspace(void)
{
    app_open_folder(g.workspace);
}

static void app_change_workspace(void)
{
    wchar_t path[PB_MAX_PATH], oldPath[PB_MAX_PATH], msg[1600];
    int fileCount = 0, remainFiles = 0;
    int moved = 0, moveFailed = 0, deleted = 0, deleteFailed = 0;
    BOOL oldExists, newInsideOld, doMove = FALSE, doDelete = FALSE;

    dlg_choose_folder(path, PB_MAX_PATH, L"选择新的“我的空间”文件夹");
    if (!path[0]) return;
    if (_wcsicmp(path, g.workspace) == 0) return;
    if (is_protected_path(path)) {
        MessageBoxW(g.hwnd, L"不能将系统保护目录设为“我的空间”。", PB_APPNAME, MB_ICONWARNING);
        return;
    }
    if (path_is_sub(path, g.appData)) {
        MessageBoxW(g.hwnd, L"不能将图管理的应用数据目录设为“我的空间”。", PB_APPNAME, MB_ICONWARNING);
        return;
    }
    if (!ensure_dir_w(path)) {
        MessageBoxW(g.hwnd, L"无法创建或访问所选目录。", PB_APPNAME, MB_ICONWARNING);
        return;
    }
    {
        int dup = space_index_of_path(path);
        if (dup > 0) {
            const wchar_t *dn = space_name(dup);
            wchar_t msg2[300];
            StringCchPrintfW(msg2, 300, L"该文件夹已经是本地空间“%s”，请换一个文件夹。", dn);
            MessageBoxW(g.hwnd, msg2, PB_APPNAME, MB_ICONWARNING);
            return;
        }
    }

    str_copy(oldPath, PB_MAX_PATH, g.workspace);
    oldExists = dir_exists_w(oldPath);
    newInsideOld = oldExists && path_is_sub(path, oldPath);
    if (oldExists && !newInsideOld) fileCount = count_files_recursive(oldPath);

    StringCchPrintfW(msg, 1600,
        L"将“我的空间”切换到：\n%s\n\n当前空间：\n%s\n其中包含 %d 个文件。\n是否继续？",
        path, oldPath, fileCount);
    if (!dlg_confirm(msg, L"设置我的空间位置")) return;

    if (oldExists && newInsideOld) {
        MessageBoxW(g.hwnd,
            L"新目录位于旧目录内部。\n为避免重复移动或误删，本次不会移动或删除旧目录内容。",
            L"设置我的空间位置", MB_ICONINFORMATION);
    } else if (oldExists) {
        if (fileCount > 0) {
            StringCchPrintfW(msg, 1600,
                L"是否将旧目录中的文件移动到新目录？\n\n旧目录：\n%s\n新目录：\n%s\n\n"
                L"选择“是”：文件与子文件夹移动到新目录，同名文件自动重命名。\n"
                L"选择“否”：文件保留在原位置，只切换“我的空间”。",
                oldPath, path);
            doMove = dlg_confirm(msg, L"移动旧目录文件");
            if (doMove) {
                watch_stop();
                KillTimer(g.hwnd, TIMER_DIR_REFRESH);
                move_workspace_contents(oldPath, path, &moved, &moveFailed);
            }
        }
        remainFiles = count_files_recursive(oldPath);
        if (remainFiles > 0) {
            StringCchPrintfW(msg, 1600,
                L"是否删除旧目录底下的文件？\n\n旧目录：\n%s\n剩余 %d 个文件。\n\n"
                L"这些内容会移入 Windows 回收站，可随时恢复。",
                oldPath, remainFiles);
            doDelete = dlg_confirm(msg, L"删除旧目录文件");
            if (doDelete) {
                watch_stop();
                KillTimer(g.hwnd, TIMER_DIR_REFRESH);
                delete_workspace_contents(oldPath, &deleted, &deleteFailed);
            }
        }
    }

    str_copy(g.workspace, PB_MAX_PATH, path);
    space_set_path(0, g.workspace);
    cfg_set(L"workspacePath", g.workspace);
    cfg_save();
    app_refresh_tree();
    app_open_folder(g.workspace);

    StringCchPrintfW(msg, 1600, L"“我的空间”已切换为：\n%s", g.workspace);
    if (doMove || doDelete) {
        wchar_t extra[400];
        StringCchPrintfW(extra, 400,
            L"\n\n移动 %d 个文件（失败 %d）\n删除 %d 项（失败 %d）",
            moved, moveFailed, deleted, deleteFailed);
        str_append(msg, 1600, extra);
    }
    MessageBoxW(g.hwnd, msg, PB_APPNAME, MB_ICONINFORMATION);
}

static int current_space_index(void)
{
    if (g.src.kind == SRC_FOLDER && g.src.folder[0]) return space_parent_index(g.src.folder);
    return -1;
}

void app_space_new(void)
{
    wchar_t path[PB_MAX_PATH], base[160], msg[300];
    wchar_t *name;
    int idx;
    dlg_choose_folder(path, PB_MAX_PATH, L"选择本地空间文件夹");
    if (!path[0]) return;
    if (is_protected_path(path) || path_is_sub(path, g.appData)) {
        MessageBoxW(g.hwnd, L"不能将系统保护目录或应用数据目录设为本地空间。",
                    PB_APPNAME, MB_ICONWARNING);
        return;
    }
    if (!ensure_dir_w(path)) {
        MessageBoxW(g.hwnd, L"无法创建或访问所选目录。", PB_APPNAME, MB_ICONWARNING);
        return;
    }
    if (space_index_of_path(path) >= 0) {
        MessageBoxW(g.hwnd, L"该文件夹已经是一个本地空间。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    str_copy(base, 160, path_basename(path));
    name = dlg_prompt(L"新建本地空间", L"空间名称：", base);
    if (!name) return;
    if (!name[0]) { free(name); return; }
    idx = space_add(name, path);
    free(name);
    if (idx < 0) {
        StringCchPrintfW(msg, 300, L"无法添加本地空间（最多 32 个，且文件夹不能重复）。");
        MessageBoxW(g.hwnd, msg, PB_APPNAME, MB_ICONWARNING);
        return;
    }
    app_refresh_tree();
    app_open_folder(path);
}

void app_space_rename(int index)
{
    const wchar_t *old;
    wchar_t *name;
    if (index < 0 || index >= space_count()) return;
    old = space_name(index);
    name = dlg_prompt(L"重命名本地空间", L"空间名称：", old);
    if (!name) return;
    if (!name[0]) { free(name); return; }
    space_rename(index, name);
    free(name);
    app_refresh_tree();
    if (g.src.kind == SRC_FOLDER && space_parent_index(g.src.folder) == index)
        app_open_folder(g.src.folder);
}

void app_space_remove(int index)
{
    const wchar_t *nm;
    wchar_t msg[600];
    int cur;
    BOOL wasCurrent;
    if (index < 0 || index >= space_count()) return;
    if (space_count() <= 1) {
        MessageBoxW(g.hwnd, L"至少需要保留一个本地空间。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    nm = space_name(index);
    cur = current_space_index();
    wasCurrent = (cur == index);
    StringCchPrintfW(msg, 600,
        L"从左侧移除本地空间“%s”？\n\n不会删除该文件夹及其中的照片，只是不再显示在这个空间列表中。",
        (nm && nm[0]) ? nm : L"本地空间");
    if (!dlg_confirm(msg, L"移除本地空间")) return;
    if (!space_remove(index)) return;
    if (index == 0) {
        const wchar_t *p = space_path(0);
        if (p[0]) {
            str_copy(g.workspace, PB_MAX_PATH, p);
            cfg_set(L"workspacePath", g.workspace);
        }
    }
    cfg_save();
    app_refresh_tree();
    if (wasCurrent) app_open_folder(g.workspace);
}

void app_big_open(void) { bigview_open(); }
void app_compare_open(void) { compare_open(); }

void app_command(int id)
{
    if (id >= ID_LABEL_RATE_BASE && id <= ID_LABEL_RATE_BASE + 5) {
        app_mark_selection(0, id - ID_LABEL_RATE_BASE);
        return;
    }
    if (id >= ID_LABEL_COLOR_BASE && id <= ID_LABEL_COLOR_BASE + 5) {
        app_mark_selection(1, id - ID_LABEL_COLOR_BASE);
        return;
    }
    if (id >= ID_ADD_TO_COLL_BASE && id < ID_DEL_COLL_BASE) {
        app_add_selection_to_collection(id - ID_ADD_TO_COLL_BASE);
        return;
    }
    switch (id) {
    case ID_TB_OPTIONS: show_options_popup(); break;
    case ID_OPEN_FOLDER: {
        wchar_t path[PB_MAX_PATH];
        dlg_choose_folder(path, PB_MAX_PATH, L"打开照片文件夹");
        if (path[0]) app_open_folder(path);
        break;
    }
    case ID_IMPORT_FILES: dlg_import_files(); break;
    case ID_IMPORT_FOLDER: dlg_import_folder(); break;
    case ID_NEW_FOLDER: dlg_new_folder(); break;
    case ID_NEW_COLLECTION: dlg_new_collection(); break;
    case ID_SAVE_SMART: dlg_save_smart(); break;
    case ID_BATCH_RENAME: dlg_batch_rename(); break;
    case ID_EXPLORER: {
        FileEntry *fe = view_focused_entry();
        if (fe) open_in_explorer(fe->path);
        break;
    }
    case ID_OPEN_APP: {
        FileEntry *fe = view_focused_entry();
        if (fe) {
            if (fe->isDir) app_navigate_folder(fe->path);
            else open_default(fe->path);
        }
        break;
    }
    case ID_DELETE: app_delete_selection(FALSE); break;
    case ID_DELETE_PERM: app_delete_selection(TRUE); break;
    case ID_RESTORE: app_restore_trash(); break;
    case ID_EMPTY_TRASH: app_empty_trash(); break;
    case ID_REFRESH: app_reload(); break;
    case ID_SELECT_ALL: view_select_all(TRUE); break;
    case ID_RENAME: dlg_rename(); break;
    case ID_METADATA: dlg_metadata(); break;
    case ID_MOVE_TO: app_move_or_copy_selection(FALSE); break;
    case ID_COPY_TO: app_move_or_copy_selection(TRUE); break;
    case ID_VIEW_GRID:
        g.viewMode = 0;
        cfg_set(L"viewMode", L"0");
        view_data_changed();
        if (g.toolbar) InvalidateRect(g.toolbar, NULL, FALSE);
        break;
    case ID_VIEW_DETAILS:
        g.viewMode = 1;
        cfg_set(L"viewMode", L"1");
        view_data_changed();
        if (g.toolbar) InvalidateRect(g.toolbar, NULL, FALSE);
        break;
    case ID_VIEW_BIG: app_big_open(); break;
    case ID_VIEW_COMPARE: app_compare_open(); break;
    case ID_VIEW_ZOOM_IN: app_set_thumb_size(g.thumbSize + 16); break;
    case ID_VIEW_ZOOM_OUT: app_set_thumb_size(g.thumbSize - 16); break;
    case ID_VIEW_FIT: panels_preview_fit(); break;
    case ID_VIEW_100: panels_preview_actual(); break;
    case ID_VIEW_RESET_NOTES: notes_reset_layout(); break;
    case ID_SORT_NAME: g.sortMode = 0; app_apply_filter(); break;
    case ID_SORT_DATE: g.sortMode = 1; app_apply_filter(); break;
    case ID_SORT_RATING: g.sortMode = 2; app_apply_filter(); break;
    case ID_SORT_SIZE: g.sortMode = 3; app_apply_filter(); break;
    case ID_SORT_TYPE: g.sortMode = 4; app_apply_filter(); break;
    case ID_SORT_ASC: g.sortAsc = 1; app_apply_filter(); break;
    case ID_SORT_DESC: g.sortAsc = 0; app_apply_filter(); break;
    case ID_LABEL_KEEP: app_mark_selection(2, FLAG_KEEP); break;
    case ID_LABEL_REJECT: app_mark_selection(2, FLAG_REJECT); break;
    case ID_LABEL_CLEARFLAG: app_mark_selection(2, FLAG_NONE); break;
    case ID_CLEAR_FILTER:
        filter_clear(&g.filter);
        if (g.search) SetWindowTextW(g.search, L"");
        app_apply_filter();
        panels_filter_invalidate(FALSE);
        break;
    case ID_TOOLS_CLEAR_CACHE:
    case ID_TOOLS_REBUILD_CACHE:
        image_purge_disk_cache();
        view_clear_thumbs();
        MessageBoxW(g.hwnd, L"缩略图缓存已清理，将按需重新生成。", PB_APPNAME, MB_ICONINFORMATION);
        break;
    case ID_TOOLS_NEW_SPACE: app_space_new(); break;
    case ID_TOOLS_RENAME_SPACE: {
        int si = current_space_index();
        if (si < 0) MessageBoxW(g.hwnd, L"请先在左侧选择一个本地空间。", PB_APPNAME, MB_ICONINFORMATION);
        else app_space_rename(si);
        break;
    }
    case ID_TOOLS_REMOVE_SPACE: {
        int si = current_space_index();
        if (si < 0) MessageBoxW(g.hwnd, L"请先在左侧选择一个本地空间。", PB_APPNAME, MB_ICONINFORMATION);
        else app_space_remove(si);
        break;
    }
    case ID_TOOLS_WORKSPACE: app_open_workspace(); break;
    case ID_TOOLS_SET_WORKSPACE: app_change_workspace(); break;
    case ID_HELP_SHORTCUTS: dlg_shortcuts(); break;
    case ID_ABOUT: dlg_about(); break;
    case ID_EXIT: PostMessageW(g.hwnd, WM_CLOSE, 0, 0); break;
    case ID_ADD_TO_COLLECTION: {
        HMENU menu = CreatePopupMenu();
        int i, cmd;
        POINT pt;
        for (i = 0; i < coll_count(); i++) {
            AppendMenuW(menu, MF_STRING, ID_ADD_TO_COLL_BASE + i, coll_at(i)->name);
        }
        if (coll_count()) AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, ID_NEW_COLLECTION, L"新建收藏集…");
        GetCursorPos(&pt);
        cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.hwnd, NULL);
        DestroyMenu(menu);
        if (cmd) app_command(cmd);
        break;
    }
    default: break;
    }
}

/* ========================= 拖放 ========================= */

BOOL app_drop_at_screen(POINT pt, BOOL copy)
{
    return tree_handle_drop(pt, copy);
}

static void import_dropped_files(HDROP drop)
{
    UINT n = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
    UINT i;
    const wchar_t *target = (g.src.kind == SRC_FOLDER && g.curDir[0]) ? g.curDir : g.workspace;
    int ok = 0;
    for (i = 0; i < n; i++) {
        wchar_t path[PB_MAX_PATH], dest[PB_MAX_PATH];
        if (DragQueryFileW(drop, i, path, PB_MAX_PATH)) {
            if (copy_entry_to_dir(path, target, dest, PB_MAX_PATH)) ok++;
        }
    }
    DragFinish(drop);
    if (ok) app_reload();
}

/* ========================= 布局与主窗口 ========================= */

static void layout_main(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    g.winW = rc.right;
    g.winH = rc.bottom;
    SetWindowPos(g.toolbar, NULL, 0, 0, rc.right, g.toolbarH, SWP_NOZORDER);
    SetWindowPos(g.status, NULL, 0, rc.bottom - g.statusH, rc.right, g.statusH, SWP_NOZORDER);
    if (s_notesReady) notes_layout(rc.right, rc.bottom, g.toolbarH, rc.bottom - g.statusH);
}

static LRESULT CALLBACK main_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g.hwnd = hwnd;
        g.toolbar = CreateWindowExW(0, TOOLBAR_CLASS, L"", WS_CHILD | WS_VISIBLE,
                                    0, 0, 10, 10, hwnd, NULL, g.inst, NULL);
        g.search = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                   0, 0, 10, 10, g.toolbar, (HMENU)ID_TB_SEARCH, g.inst, NULL);
        SendMessageW(g.search, WM_SETFONT, (WPARAM)g.fontUI, TRUE);
        SendMessageW(g.search, EM_SETLIMITTEXT, 250, 0);
        SendMessageW(g.search, 0x1501, TRUE, (LPARAM)L"搜索文件名、关键词、作者、备注");
        g.status = CreateWindowExW(0, L"PBStatus", L"", WS_CHILD | WS_VISIBLE,
                                   0, 0, 10, 10, hwnd, NULL, g.inst, NULL);
        {
            HWND note;
            note = notes_create(hwnd, NOTE_TREE, L"tree", L"文件夹", RGB(222, 176, 82));
            g.tree = tree_create(note);
            notes_attach(NOTE_TREE, g.tree);

            note = notes_create(hwnd, NOTE_CONTENT, L"content", L"内容", RGB(86, 158, 230));
            g.content = view_create(note);
            notes_attach(NOTE_CONTENT, g.content);

            note = notes_create(hwnd, NOTE_PREVIEW, L"preview", L"预览", RGB(92, 190, 140));
            g.preview = panel_preview_create(note);
            notes_attach(NOTE_PREVIEW, g.preview);

            note = notes_create(hwnd, NOTE_META, L"meta", L"照片信息", RGB(178, 130, 226));
            g.meta = panel_meta_create(note);
            notes_attach(NOTE_META, g.meta);

            note = notes_create(hwnd, NOTE_FILTER, L"filter", L"筛选条件", RGB(232, 148, 92));
            g.filterWnd = panel_filter_create(note);
            notes_attach(NOTE_FILTER, g.filterWnd);

            note = notes_create(hwnd, NOTE_QUICK, L"quick", L"快速标记", RGB(232, 120, 180));
            g.quick = panel_quick_create(note);
            notes_attach(NOTE_QUICK, g.quick);
        }
        DragAcceptFiles(hwnd, TRUE);
        SendMessageW(g.toolbar, WM_SIZE, 0, 0);
        return 0;
    case WM_SIZE:
        layout_main(hwnd);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)lp)->ptMinTrackSize.x = S(960);
        ((MINMAXINFO *)lp)->ptMinTrackSize.y = S(640);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &ps.rcPaint, g.brushBg);
        if (!IsRectEmpty(&ps.rcPaint)) {
            int x, y;
            HBRUSH dot = brush_of(RGB(38, 38, 40));
            int step = S(30);
            for (y = g.toolbarH + S(16); y < rc.bottom - g.statusH; y += step) {
                for (x = S(14); x < rc.right; x += step) {
                    RECT d = { x, y, x + S(2), y + S(2) };
                    RECT tmp;
                    if (IntersectRect(&tmp, &d, &ps.rcPaint)) FillRect(hdc, &d, dot);
                }
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        app_command(LOWORD(wp));
        return 0;
    case WM_NOTIFY:
        tree_on_notify(lp);
        return 0;
    case WM_APP_THUMB:
        image_handle_result(wp, lp);
        return 0;
    case WM_APP_PREVIEW:
        panels_preview_result(lp);
        return 0;
    case WM_APP_DIRCHANGED:
        SetTimer(hwnd, TIMER_DIR_REFRESH, 600, NULL);
        return 0;
    case WM_TIMER:
        if (wp == TIMER_DB_SAVE) {
            KillTimer(hwnd, TIMER_DB_SAVE);
            db_save_now();
        } else if (wp == TIMER_SEARCH) {
            KillTimer(hwnd, TIMER_SEARCH);
            app_apply_filter();
        } else if (wp == TIMER_DIR_REFRESH) {
            KillTimer(hwnd, TIMER_DIR_REFRESH);
            app_reload();
        } else if (wp == TIMER_THUMB_SIZE) {
            KillTimer(hwnd, TIMER_THUMB_SIZE);
            if (s_pendingThumb > 0) {
                app_set_thumb_size(s_pendingThumb);
                s_pendingThumb = 0;
            }
        } else if (wp == TIMER_PREVIEW) {
            KillTimer(hwnd, TIMER_PREVIEW);
            if (!g.bigHwnd) panels_reload_preview();
        }
        return 0;
    case WM_DROPFILES:
        import_dropped_files((HDROP)wp);
        return 0;
    case WM_CLOSE: {
        wchar_t buf[32];
        WINDOWPLACEMENT wp;
        memset(&wp, 0, sizeof(wp));
        wp.length = sizeof(wp);
        GetWindowPlacement(hwnd, &wp);
        cfg_set(L"win.max", wp.showCmd == SW_SHOWMAXIMIZED ? L"1" : L"0");
        StringCchPrintfW(buf, 32, L"%d", MulDiv(wp.rcNormalPosition.left, 96, g.dpi));
        cfg_set(L"win.x", buf);
        StringCchPrintfW(buf, 32, L"%d", MulDiv(wp.rcNormalPosition.top, 96, g.dpi));
        cfg_set(L"win.y", buf);
        StringCchPrintfW(buf, 32, L"%d", MulDiv(wp.rcNormalPosition.right - wp.rcNormalPosition.left, 96, g.dpi));
        cfg_set(L"win.w", buf);
        StringCchPrintfW(buf, 32, L"%d", MulDiv(wp.rcNormalPosition.bottom - wp.rcNormalPosition.top, 96, g.dpi));
        cfg_set(L"win.h", buf);
        notes_save_all();
        StringCchPrintfW(buf, 32, L"%d", g.thumbSize);
        cfg_set(L"thumbSize", buf);
        StringCchPrintfW(buf, 32, L"%d", g.viewMode);
        cfg_set(L"viewMode", buf);
        StringCchPrintfW(buf, 32, L"%d", g.sortMode);
        cfg_set(L"sortMode", buf);
        StringCchPrintfW(buf, 32, L"%d", g.sortAsc);
        cfg_set(L"sortAsc", buf);
        cfg_save();
        watch_stop();
        if (g.bigHwnd) bigview_close();
        if (g.compareHwnd) compare_close();
        panels_release_preview();
        video_shutdown();
        db_save_now();
        image_shutdown();
        /* 关闭软件时清空磁盘缩略图缓存，下次启动重新生成 */
        image_purge_disk_cache();
        db_shutdown();
        paint_release_all();
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void register_main_classes(HINSTANCE inst)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = main_proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP_ICON),
                               IMAGE_ICON, S(16), S(16), LR_DEFAULTCOLOR);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"PBMain";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = toolbar_proc;
    wc.lpszClassName = TOOLBAR_CLASS;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = status_proc;
    wc.lpszClassName = L"PBStatus";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = split_proc;
    wc.lpszClassName = SPLIT_CLASS;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = options_proc;
    wc.lpszClassName = OPTIONS_CLASS;
    RegisterClassExW(&wc);
}

/* ========================= 快捷键 ========================= */

static BOOL focus_is_edit(void)
{
    HWND f = GetFocus();
    wchar_t cls[32];
    if (!f) return FALSE;
    GetClassNameW(f, cls, 32);
    return _wcsicmp(cls, L"Edit") == 0;
}

static BOOL handle_shortcut(MSG *m)
{
    BOOL ctrl, shift, alt;
    if (m->message != WM_KEYDOWN) return FALSE;
    if (g.bigHwnd || g.compareHwnd) return FALSE;
    ctrl = (GetKeyState(VK_CONTROL) & 0x8000) ? TRUE : FALSE;
    shift = (GetKeyState(VK_SHIFT) & 0x8000) ? TRUE : FALSE;
    alt = (GetKeyState(VK_MENU) & 0x8000) ? TRUE : FALSE;
    if (focus_is_edit()) {
        if (ctrl && m->wParam == 'F') {
            SetFocus(g.search);
            SendMessageW(g.search, EM_SETSEL, 0, -1);
            return TRUE;
        }
        if (m->wParam == VK_ESCAPE) {
            SetWindowTextW(g.search, L"");
            return TRUE;
        }
        return FALSE;
    }
    if (ctrl && m->wParam == 'O') { app_command(ID_OPEN_FOLDER); return TRUE; }
    if (ctrl && shift && m->wParam == 'N') { app_command(ID_NEW_FOLDER); return TRUE; }
    if (ctrl && m->wParam == 'I') { app_command(ID_IMPORT_FILES); return TRUE; }
    if (ctrl && m->wParam == 'F') {
        SetFocus(g.search);
        SendMessageW(g.search, EM_SETSEL, 0, -1);
        return TRUE;
    }
    if (ctrl && m->wParam == 'A') { app_command(ID_SELECT_ALL); return TRUE; }
    if (ctrl && m->wParam == '1') { app_command(ID_VIEW_GRID); return TRUE; }
    if (ctrl && m->wParam == '2') { app_command(ID_VIEW_DETAILS); return TRUE; }
    if (ctrl && (m->wParam == VK_OEM_PLUS || m->wParam == VK_ADD || m->wParam == '=')) {
        app_command(ID_VIEW_ZOOM_IN);
        return TRUE;
    }
    if (ctrl && (m->wParam == VK_OEM_MINUS || m->wParam == VK_SUBTRACT || m->wParam == '-')) {
        app_command(ID_VIEW_ZOOM_OUT);
        return TRUE;
    }
    if (m->wParam == VK_F5) { app_command(ID_REFRESH); return TRUE; }
    if (m->wParam == VK_F2) { app_command(ID_RENAME); return TRUE; }
    if (m->wParam == VK_DELETE) { app_command(ID_DELETE); return TRUE; }
    if (m->wParam == VK_ESCAPE) {
        if (filter_any(&g.filter)) {
            app_command(ID_CLEAR_FILTER);
            return TRUE;
        }
        return FALSE;
    }
    if (ctrl || alt) return FALSE;
    if (m->wParam == VK_SPACE) {
        if (panels_toggle_video()) return TRUE;
        app_command(ID_VIEW_BIG);
        return TRUE;
    }
    if (m->wParam == 'C') { app_command(ID_VIEW_COMPARE); return TRUE; }
    if (m->wParam == 'K') { app_mark_selection(2, FLAG_KEEP); return TRUE; }
    if (m->wParam == 'X') { app_mark_selection(2, FLAG_REJECT); return TRUE; }
    if (m->wParam == 'U') { app_mark_selection(2, FLAG_NONE); return TRUE; }
    if (m->wParam >= '0' && m->wParam <= '5') {
        app_mark_selection(0, (int)(m->wParam - '0'));
        return TRUE;
    }
    if (m->wParam >= '6' && m->wParam <= '9') {
        int color = (int)(m->wParam - '6') + 1;
        if (shift) color = COLOR_PURPLE;
        app_mark_selection(1, color);
        return TRUE;
    }
    return FALSE;
}

/* ========================= 自检 ========================= */

static int run_selftest(const wchar_t *imagePath)
{
    wchar_t log[PB_MAX_PATH], temp[PB_MAX_PATH], png[PB_MAX_PATH];
    FILE *f;
    int pass = 1;
    int w = 0, h = 0;
    int count = 0;
    FileEntry *entries = NULL;
    Meta *m;
    GetTempPathW(PB_MAX_PATH, temp);
    path_join(g.appData, PB_MAX_PATH, temp, L"PhotoBridgeSelfTest");
    ensure_dir_w(g.appData);
    path_join(g.cacheDir, PB_MAX_PATH, g.appData, L"cache");
    path_join(g.trashDir, PB_MAX_PATH, g.appData, L"trash");
    path_join(g.dbPath, PB_MAX_PATH, g.appData, L"library.db");
    path_join(g.settingsPath, PB_MAX_PATH, g.appData, L"settings.ini");
    path_join(g.logPath, PB_MAX_PATH, g.appData, L"selftest.log");
    ensure_dir_w(g.cacheDir);
    ensure_dir_w(g.trashDir);
    path_join(log, PB_MAX_PATH, g.appData, L"result.txt");
    path_join(png, PB_MAX_PATH, g.appData, L"generated.png");
    _wremove(g.dbPath);

    image_init();
    db_init();
    /* 图像编码 / 解码 */
    if (!image_encode_test(png)) pass = 0;
    if (!image_decode_test(png, &w, &h) || w != 128 || h != 96) pass = 0;
    if (imagePath && imagePath[0]) {
        int w2 = 0, h2 = 0;
        if (!image_decode_test(imagePath, &w2, &h2)) pass = 0;
    }
    /* 扫描 */
    if (!scan_folder(g.appData, &entries, &count)) pass = 0;
    if (count < 1) pass = 0;
    free_entries(entries, count);
    /* 回收站往返 */
    {
        wchar_t f1[PB_MAX_PATH], restored[PB_MAX_PATH];
        FILE *tf;
        int ti = -1;
        path_join(f1, PB_MAX_PATH, g.appData, L"trash_test.txt");
        tf = _wfopen(f1, L"wb");
        if (tf) { fwrite("x", 1, 1, tf); fclose(tf); }
        if (!trash_move_to(f1, &ti) || ti < 0 || file_exists_w(f1) || trash_count() < 1) pass = 0;
        if (!trash_restore(ti, restored, PB_MAX_PATH) || !file_exists_w(restored)) pass = 0;
        _wremove(restored);
    }
    /* 数据库往返 */
    m = db_get_or_create(L"C:\\PhotoBridgeTest\\sample.jpg");
    if (m) {
        m->rating = 5;
        m->color = COLOR_RED;
        m->flag = FLAG_KEEP;
        meta_set_keywords(m, L"客户A/项目1, 旅行");
    }
    db_save_now();
    db_shutdown();
    db_init();
    m = db_get(L"C:\\PhotoBridgeTest\\sample.jpg");
    if (!m || m->rating != 5 || m->color != COLOR_RED || m->flag != FLAG_KEEP ||
        !meta_has_keyword(m, L"客户A")) pass = 0;

    f = _wfopen(log, L"w, ccs=UTF-8");
    if (f) {
        fwprintf(f, L"PhotoBridge selftest: %s\n", pass ? L"PASS" : L"FAIL");
        fwprintf(f, L"generated png: %dx%d\n", w, h);
        fwprintf(f, L"scan count: %d\n", count);
        fwprintf(f, L"db rating/color/flag: %d/%d/%d\n", m ? m->rating : -1, m ? m->color : -1, m ? m->flag : -1);
        fclose(f);
    }
    db_shutdown();
    image_shutdown();
    return pass ? 0 : 1;
}

/* ========================= 入口 ========================= */

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show)
{
    MSG msg;
    INITCOMMONCONTROLSEX icc;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    BOOL selftest = FALSE;
    const wchar_t *testImage = NULL;
    (void)prev; (void)cmd;

    if (argv) {
        int i;
        for (i = 1; i < argc; i++) {
            if (_wcsicmp(argv[i], L"--selftest") == 0) selftest = TRUE;
            else if (selftest && !testImage) testImage = argv[i];
        }
    }
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    SetProcessDPIAware();
    g.dpi = 96;
    {
        HDC hdc = GetDC(NULL);
        if (hdc) { g.dpi = GetDeviceCaps(hdc, LOGPIXELSX); ReleaseDC(NULL, hdc); }
    }
    app_init_paths();
    if (selftest) {
        int rc = run_selftest(testImage);
        if (argv) LocalFree(argv);
        CoUninitialize();
        ExitProcess((UINT)rc);
    }
    {
        HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\PhotoBridge.SingleInstance");
        if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND existing = FindWindowW(L"PBMain", NULL);
            if (existing) {
                ShowWindow(existing, SW_RESTORE);
                SetForegroundWindow(existing);
            }
            CloseHandle(mutex);
            if (argv) LocalFree(argv);
            CoUninitialize();
            return 0;
        }
        s_instanceMutex = mutex;
    }
    cfg_load();
    apply_saved_workspace();
    space_init_defaults();
    db_init();
    if (trash_migrate_to_windows() > 0) db_save_now();
    image_init();
    video_init();
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TREEVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);
    app_init_fonts();
    {
        const wchar_t *v;
        v = cfg_get(L"leftW", NULL);
        g.leftW = clamp_int(v ? _wtoi(v) : S(250), S(170), S(400));
        v = cfg_get(L"rightW", NULL);
        g.rightW = clamp_int(v ? _wtoi(v) : S(330), S(270), S(520));
        v = cfg_get(L"previewH", NULL);
        g.previewH = clamp_int(v ? _wtoi(v) : S(230), S(140), S(400));
    }
    g.thumbSize = clamp_int(_wtoi(cfg_get(L"thumbSize", L"128")), 64, 320);
    g.viewMode = clamp_int(_wtoi(cfg_get(L"viewMode", L"0")), 0, 1);
    g.sortMode = clamp_int(_wtoi(cfg_get(L"sortMode", L"0")), 0, 4);
    g.sortAsc = _wtoi(cfg_get(L"sortAsc", L"1"));
    g.toolbarH = S(46);
    g.statusH = S(26);
    g.inst = inst;

    register_main_classes(inst);
    notes_register(inst);
    view_register(inst);
    panels_register(inst);
    bigview_register(inst);
    compare_register(inst);
    dialogs_register(inst);

    {
        RECT work;
        MONITORINFO mi;
        POINT origin;
        int w, h, x, y;
        const wchar_t *sx, *sy, *sw, *sh;
        origin.x = 0;
        origin.y = 0;
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &mi);
        work = mi.rcWork;
        w = S(1400);
        h = S(880);
        x = work.left + (work.right - work.left - w) / 2;
        y = work.top + (work.bottom - work.top - h) / 2;
        sx = cfg_get(L"win.x", NULL);
        sy = cfg_get(L"win.y", NULL);
        sw = cfg_get(L"win.w", NULL);
        sh = cfg_get(L"win.h", NULL);
        if (sx && sy && sw && sh) {
            w = S(_wtoi(sw));
            h = S(_wtoi(sh));
            x = S(_wtoi(sx));
            y = S(_wtoi(sy));
        }
        if (w > work.right - work.left) w = work.right - work.left;
        if (h > work.bottom - work.top) h = work.bottom - work.top;
        if (w < S(960)) w = S(960);
        if (h < S(640)) h = S(640);
        x = clamp_int(x, work.left, work.right - w);
        y = clamp_int(y, work.top, work.bottom - h);
        s_startMaximized = _wtoi(cfg_get(L"win.max", L"0")) != 0;
        g.hwnd = CreateWindowExW(0, L"PBMain", PB_APP_TITLE,
                                 WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                 x, y, w, h, NULL, NULL, inst, NULL);
    }
    if (!g.hwnd) {
        MessageBoxW(NULL, L"无法创建主窗口。", PB_APPNAME, MB_ICONERROR);
        return 1;
    }
    build_menu(g.hwnd);
    ShowWindow(g.hwnd, s_startMaximized ? SW_MAXIMIZE : show);
    s_notesReady = TRUE;
    layout_main(g.hwnd);
    tree_build();
    UpdateWindow(g.hwnd);
    {
        /* 启动固定回到第一个本地空间的根目录，不再恢复上次子文件夹 */
        const wchar_t *start = space_path(0);
        if (!start[0] || !dir_exists_w(start)) start = g.workspace;
        app_open_folder(start);
    }
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (handle_shortcut(&msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (s_instanceMutex) { CloseHandle(s_instanceMutex); s_instanceMutex = NULL; }
    if (argv) LocalFree(argv);
    CoUninitialize();
    return (int)msg.wParam;
}
