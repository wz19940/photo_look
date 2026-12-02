#include "app.h"

#define CONTENT_CLASS L"PBContent"

static int s_hover = -1;
static int s_barHover = 0;
static int s_imageCount = 0;
static int s_mouseTracking = 0;
static int s_dragCandidate = 0;
static POINT s_dragOrigin;

static RECT item_rect(int idx);

static int S(int v) { return MulDiv(v, g.dpi, 96); }

static int content_bar_h(void) { return S(34); }

static BOOL content_parent_path(wchar_t *out, int cap)
{
    wchar_t parent[PB_MAX_PATH];
    if (g.src.kind != SRC_FOLDER || !g.curDir[0]) return FALSE;
    str_copy(parent, PB_MAX_PATH, g.curDir);
    path_parent_of(parent);
    if (!parent[0] || _wcsicmp(parent, g.curDir) == 0) return FALSE;
    if (out) str_copy(out, cap, parent);
    return TRUE;
}

static void content_go_back(void)
{
    wchar_t parent[PB_MAX_PATH];
    if (content_parent_path(parent, PB_MAX_PATH)) app_navigate_folder(parent);
}

static void content_bar_rects(RECT *back, RECT *rename)
{
    int x = S(8), y = S(4), h = S(26);
    memset(back, 0, sizeof(*back));
    memset(rename, 0, sizeof(*rename));
    if (content_parent_path(NULL, 0)) {
        back->left = x;
        back->top = y;
        back->right = x + S(100);
        back->bottom = y + h;
        x = back->right + S(6);
    }
    rename->left = x;
    rename->top = y;
    rename->right = x + S(72);
    rename->bottom = y + h;
}

static int content_bar_hit(int x, int y)
{
    RECT back, rename;
    POINT pt;
    if (y < 0 || y >= content_bar_h()) return 0;
    pt.x = x;
    pt.y = y;
    content_bar_rects(&back, &rename);
    if (PtInRect(&back, pt)) return 1;
    if (!PtInRect(&rename, pt)) return 0;
    return app_selected_count() > 0 ? 2 : 0;
}

static int grid_thumb(void) { return S(g.thumbSize); }
static int grid_cell_w(void) { return grid_thumb() + S(22); }
static int grid_cell_h(void) { return grid_thumb() + S(52); }
static int grid_pad(void) { return S(12); }

static int grid_cols(void)
{
    RECT rc;
    int avail;
    GetClientRect(g.content, &rc);
    avail = rc.right - grid_pad() * 2;
    if (avail < grid_cell_w()) return 1;
    return avail / grid_cell_w();
}

static int grid_rows(void)
{
    int cols = grid_cols();
    return (g.viewCount + cols - 1) / cols;
}

static int content_height(void)
{
    RECT rc;
    int bar = content_bar_h();
    GetClientRect(g.content, &rc);
    if (g.viewMode == 0) {
        return bar + grid_pad() * 2 + grid_rows() * grid_cell_h();
    }
    return bar + S(28) + g.viewCount * S(28) + S(8);
}

static int visible_page_height(void)
{
    RECT rc;
    int bar = content_bar_h();
    GetClientRect(g.content, &rc);
    if (g.viewMode == 0) return rc.bottom - bar;
    return rc.bottom - bar - S(28);
}

static void update_scrollbar(void)
{
    SCROLLINFO si;
    int maxPos;
    int ch = content_height();
    int page = visible_page_height();
    if (page < 20) page = 20;
    maxPos = ch - page;
    if (maxPos < 0) maxPos = 0;
    if (g.scrollY > maxPos) g.scrollY = maxPos;
    if (g.scrollY < 0) g.scrollY = 0;
    memset(&si, 0, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = ch;
    si.nPage = page;
    si.nPos = g.scrollY;
    SetScrollInfo(g.content, SB_VERT, &si, TRUE);
    ShowScrollBar(g.content, SB_VERT, maxPos > 0);
}

void view_update_scroll(void) { update_scrollbar(); }

void view_reset_scroll(void)
{
    g.scrollY = 0;
    update_scrollbar();
}

void view_data_changed(void)
{
    int i;
    s_hover = -1;
    s_imageCount = 0;
    for (i = 0; i < g.viewCount; i++) if (!g.view[i]->isDir) s_imageCount++;
    update_scrollbar();
    InvalidateRect(g.content, NULL, FALSE);
}

void view_invalidate(void) { InvalidateRect(g.content, NULL, FALSE); }

void view_invalidate_path(const wchar_t *path)
{
    int i;
    if (!g.content || !path) return;
    for (i = 0; i < g.viewCount; i++) {
        if (_wcsicmp(g.view[i]->path, path) == 0) {
            RECT r = item_rect(i);
            InflateRect(&r, S(2), S(2));
            InvalidateRect(g.content, &r, FALSE);
            return;
        }
    }
}

void view_clear_thumbs(void)
{
    int i;
    image_clear_memory();
    for (i = 0; i < g.fileCount; i++) g.files[i].thumbState = 0;
    InvalidateRect(g.content, NULL, FALSE);
}

static RECT grid_item_rect(int idx)
{
    RECT rc = {0, 0, 0, 0};
    int cols = grid_cols();
    int row, col;
    if (idx < 0) return rc;
    row = idx / cols;
    col = idx % cols;
    rc.left = grid_pad() + col * grid_cell_w();
    rc.top = content_bar_h() + grid_pad() + row * grid_cell_h() - g.scrollY;
    rc.right = rc.left + grid_cell_w();
    rc.bottom = rc.top + grid_cell_h();
    return rc;
}

static RECT detail_item_rect(int idx)
{
    RECT rc = {0, 0, 0, 0};
    RECT cr;
    GetClientRect(g.content, &cr);
    rc.left = 0;
    rc.right = cr.right;
    rc.top = content_bar_h() + S(28) + idx * S(28) - g.scrollY;
    rc.bottom = rc.top + S(28);
    return rc;
}

static RECT item_rect(int idx)
{
    return g.viewMode == 0 ? grid_item_rect(idx) : detail_item_rect(idx);
}

static void ensure_visible(int idx)
{
    RECT rc, cr;
    int page, top, bottom, head;
    if (idx < 0 || idx >= g.viewCount) return;
    rc = item_rect(idx);
    GetClientRect(g.content, &cr);
    page = visible_page_height();
    head = (g.viewMode == 1) ? S(28) : 0;
    top = rc.top - content_bar_h() - head;
    bottom = rc.bottom - content_bar_h() - head;
    if (top < 0) g.scrollY += top - S(4);
    else if (bottom > page) g.scrollY += bottom - page + S(4);
    update_scrollbar();
    InvalidateRect(g.content, NULL, FALSE);
}

void view_ensure_index_visible(int idx)
{
    ensure_visible(idx);
}

void view_focus_item(int idx, BOOL ensure)
{
    int i;
    if (idx < 0 || idx >= g.viewCount) return;
    for (i = 0; i < g.viewCount; i++) g.view[i]->selected = 0;
    g.view[idx]->selected = 1;
    g.anchorView = idx;
    if (ensure) ensure_visible(idx);
    else InvalidateRect(g.content, NULL, FALSE);
    app_selection_changed();
}

void view_select_all(BOOL sel)
{
    int i;
    for (i = 0; i < g.viewCount; i++) g.view[i]->selected = sel ? 1 : 0;
    InvalidateRect(g.content, NULL, FALSE);
    app_selection_changed();
}

void view_select_paths(const wchar_t **paths, int count)
{
    int i, j;
    for (i = 0; i < g.viewCount; i++) g.view[i]->selected = 0;
    for (i = 0; i < g.viewCount; i++) {
        for (j = 0; j < count; j++) {
            if (paths[j] && _wcsicmp(g.view[i]->path, paths[j]) == 0) {
                g.view[i]->selected = 1;
                break;
            }
        }
    }
    InvalidateRect(g.content, NULL, FALSE);
    app_selection_changed();
}

int view_get_selected_paths(const wchar_t ***outPaths)
{
    int i, n = 0, cap = 16;
    const wchar_t **arr = (const wchar_t **)xmalloc((size_t)cap * sizeof(wchar_t *));
    for (i = 0; i < g.viewCount; i++) {
        if (g.view[i]->selected) {
            if (n >= cap) { cap *= 2; arr = (const wchar_t **)xrealloc((void *)arr, (size_t)cap * sizeof(wchar_t *)); }
            arr[n++] = g.view[i]->path;
        }
    }
    *outPaths = arr;
    return n;
}

int view_item_at(int x, int y)
{
    int cols, row, col, idx;
    RECT rc, cr;
    if (g.viewMode == 1) {
        GetClientRect(g.content, &cr);
        if (y < content_bar_h() + S(28)) return -1;
        idx = (y - content_bar_h() - S(28) + g.scrollY) / S(28);
        return (idx >= 0 && idx < g.viewCount) ? idx : -1;
    }
    GetClientRect(g.content, &rc);
    if (x < grid_pad() || y < content_bar_h() + grid_pad()) return -1;
    cols = grid_cols();
    row = (y - content_bar_h() - grid_pad() + g.scrollY) / grid_cell_h();
    col = (x - grid_pad()) / grid_cell_w();
    idx = row * cols + col;
    if (col < 0 || col >= cols || idx < 0 || idx >= g.viewCount) return -1;
    return idx;
}

static void set_hover(int idx)
{
    if (idx != s_hover) {
        int old = s_hover;
        s_hover = idx;
        if (old >= 0 && old < g.viewCount) {
            RECT r = item_rect(old);
            InflateRect(&r, S(2), S(2));
            InvalidateRect(g.content, &r, FALSE);
        }
        if (idx >= 0 && idx < g.viewCount) {
            RECT r = item_rect(idx);
            InflateRect(&r, S(2), S(2));
            InvalidateRect(g.content, &r, FALSE);
        }
    }
}

static void track_mouse(void)
{
    TRACKMOUSEEVENT tme;
    if (s_mouseTracking) return;
    memset(&tme, 0, sizeof(tme));
    tme.cbSize = sizeof(tme);
    tme.dwFlags = TME_LEAVE;
    tme.hwndTrack = g.content;
    TrackMouseEvent(&tme);
    s_mouseTracking = 1;
}

static void notify_selection(void)
{
    InvalidateRect(g.content, NULL, FALSE);
    app_selection_changed();
}

static void select_click(int idx, WPARAM keys)
{
    int i;
    BOOL ctrl = (keys & MK_CONTROL) ? TRUE : FALSE;
    BOOL shift = (keys & MK_SHIFT) ? TRUE : FALSE;
    if (idx < 0) {
        if (!ctrl) {
            for (i = 0; i < g.viewCount; i++) g.view[i]->selected = 0;
            g.anchorView = -1;
            notify_selection();
        }
        return;
    }
    if (shift && g.anchorView >= 0) {
        int a = g.anchorView, b = idx, j;
        if (a > b) { int t = a; a = b; b = t; }
        if (!ctrl) for (i = 0; i < g.viewCount; i++) g.view[i]->selected = 0;
        for (j = a; j <= b; j++) g.view[j]->selected = 1;
    } else if (ctrl) {
        g.view[idx]->selected = !g.view[idx]->selected;
        g.anchorView = idx;
    } else {
        for (i = 0; i < g.viewCount; i++) g.view[i]->selected = 0;
        g.view[idx]->selected = 1;
        g.anchorView = idx;
    }
    notify_selection();
}

static void draw_folder_icon(HDC hdc, RECT rc)
{
    RECT tab, body;
    int h = rc.bottom - rc.top;
    int w = rc.right - rc.left;
    tab.left = rc.left + w / 8;
    tab.top = rc.top + h / 6;
    tab.right = tab.left + w / 3;
    tab.bottom = tab.top + h / 7;
    body.left = rc.left + w / 12;
    body.top = tab.bottom - 1;
    body.right = rc.right - w / 12;
    body.bottom = rc.bottom - h / 6;
    FillRect(hdc, &tab, brush_of(RGB(196, 160, 74)));
    FillRect(hdc, &body, brush_of(RGB(214, 178, 88)));
    {
        RECT inner;
        inner.left = body.left + 2;
        inner.top = body.top + 2;
        inner.right = body.right - 2;
        inner.bottom = body.bottom - 2;
        FillRect(hdc, &inner, brush_of(RGB(232, 198, 110)));
    }
}

static void draw_video_badge(HDC hdc, RECT area)
{
    int cx = area.left + S(14);
    int cy = area.top + S(14);
    int r = S(10);
    HBRUSH br, oldBr;
    HPEN pen, oldPen;
    POINT pts[3];
    br = brush_of(RGB(18, 18, 20));
    pen = pen_of(RGB(220, 220, 222), 1);
    oldBr = (HBRUSH)SelectObject(hdc, br);
    oldPen = (HPEN)SelectObject(hdc, pen);
    Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    pts[0].x = cx - S(3);
    pts[0].y = cy - S(5);
    pts[1].x = cx - S(3);
    pts[1].y = cy + S(5);
    pts[2].x = cx + S(5);
    pts[2].y = cy;
    br = brush_of(RGB(240, 240, 242));
    oldBr = (HBRUSH)SelectObject(hdc, br);
    oldPen = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
    Polygon(hdc, pts, 3);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
}

static void draw_thumb(HDC hdc, FileEntry *fe, RECT area, int size)
{
    HBITMAP bmp;
    int tw = 0, th = 0;
    RECT bg = area;
    HBRUSH bgBrush;
    if (fe->isDir) {
        draw_folder_icon(hdc, area);
        return;
    }
    bgBrush = brush_of(RGB(22, 22, 22));
    FillRect(hdc, &bg, bgBrush);
    bmp = image_get_thumb(fe, size, &tw, &th);
    if (bmp && tw > 0 && th > 0) {
        int aw = area.right - area.left - S(8);
        int ah = area.bottom - area.top - S(8);
        int dw, dh;
        double sc = (double)aw / tw;
        double sh = (double)ah / th;
        static HDC s_blitDC = NULL;
        HGDIOBJ old;
        BLENDFUNCTION bf;
        if (sh < sc) sc = sh;
        dw = (int)(tw * sc);
        dh = (int)(th * sc);
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        if (!s_blitDC) s_blitDC = CreateCompatibleDC(hdc);
        old = SelectObject(s_blitDC, bmp);
        bf.BlendOp = AC_SRC_OVER;
        bf.BlendFlags = 0;
        bf.SourceConstantAlpha = 255;
        bf.AlphaFormat = AC_SRC_ALPHA;
        SetStretchBltMode(hdc, HALFTONE);
        AlphaBlend(hdc, area.left + (area.right - area.left - dw) / 2,
                   area.top + (area.bottom - area.top - dh) / 2, dw, dh,
                   s_blitDC, 0, 0, tw, th, bf);
        SelectObject(s_blitDC, old);
    } else {
        RECT ph = area;
        wchar_t ext[32], label[32];
        if (fe->thumbState == 3) str_copy(label, 32, L"无法预览");
        else str_copy(label, 32, L"读取中…");
        ph.left += S(6);
        ph.top += S(6);
        ph.right -= S(6);
        ph.bottom -= S(6);
        draw_round_rect(hdc, ph, S(4), RGB(38, 38, 40), RGB(52, 52, 54));
        path_ext_of(fe->path, ext, 32);
        upcase_ext(ext);
        {
            RECT er = ph;
            er.top += S(10);
            draw_text(hdc, ext[0] ? ext : L"IMG", er, CLR_TEXT_DIM, g.fontBold,
                      DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
            er.top += S(22);
            draw_text(hdc, label, er, CLR_TEXT_FAINT, g.fontSmall,
                      DT_CENTER | DT_TOP | DT_SINGLELINE);
        }
    }
    if (fe->isVideo) draw_video_badge(hdc, area);
}

static void draw_flag_badge(HDC hdc, int x, int y, int flag)
{
    HPEN pen, oldPen;
    HBRUSH br, oldBr;
    COLORREF c = flag == FLAG_KEEP ? CLR_GREEN : CLR_RED;
    pen = pen_of(RGB(20, 20, 20), 1);
    br = brush_of(c);
    oldPen = (HPEN)SelectObject(hdc, pen);
    oldBr = (HBRUSH)SelectObject(hdc, br);
    Ellipse(hdc, x - S(7), y - S(7), x + S(7), y + S(7));
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBr);
    pen = pen_of(RGB(255, 255, 255), 2);
    oldPen = (HPEN)SelectObject(hdc, pen);
    if (flag == FLAG_KEEP) {
        POINT pts[3];
        pts[0].x = x - S(3); pts[0].y = y;
        pts[1].x = x - S(1); pts[1].y = y + S(3);
        pts[2].x = x + S(4); pts[2].y = y - S(3);
        Polyline(hdc, pts, 3);
    } else {
        MoveToEx(hdc, x - S(3), y - S(3), NULL);
        LineTo(hdc, x + S(3), y + S(3));
        MoveToEx(hdc, x + S(3), y - S(3), NULL);
        LineTo(hdc, x - S(3), y + S(3));
    }
    SelectObject(hdc, oldPen);
}

static void draw_rating(HDC hdc, int rating, int cx, int cy, int r, int gap)
{
    int i;
    int total = (r * 2) * 5 + gap * 4;
    int x = cx - total / 2;
    for (i = 0; i < 5; i++) {
        draw_star(hdc, x + r, cy, r, i < rating, i < rating ? CLR_STAR : RGB(88, 88, 90));
        x += r * 2 + gap;
    }
}

static void draw_grid(HDC hdc)
{
    int cols = grid_cols();
    int cellW = grid_cell_w();
    int cellH = grid_cell_h();
    int thumbSize = grid_thumb();
    int pad = grid_pad();
    int layoutTop = content_bar_h() + pad;
    int rows = (g.viewCount + cols - 1) / cols;
    int firstRow, lastRow, row, col;
    RECT cr;
    GetClientRect(g.content, &cr);
    if (g.viewCount <= 0 || cols <= 0 || rows <= 0) return;
    /* 只遍历可见行：大文件夹下避免每帧为全部条目计算布局 */
    firstRow = (g.scrollY - cellH) / cellH;
    if (firstRow < 0) firstRow = 0;
    lastRow = (g.scrollY + cr.bottom - layoutTop) / cellH + 1;
    if (lastRow >= rows) lastRow = rows - 1;
    for (row = firstRow; row <= lastRow; row++) {
        for (col = 0; col < cols; col++) {
            int i = row * cols + col;
            RECT cell, thumb, nameRect, starRect;
            FileEntry *fe;
            Meta *m;
            int rating, color, flag;
            if (i >= g.viewCount) break;
            cell.left = pad + col * cellW;
            cell.top = layoutTop + row * cellH - g.scrollY;
            cell.right = cell.left + cellW;
            cell.bottom = cell.top + cellH;
            if (cell.bottom < content_bar_h() || cell.top > cr.bottom) continue;
            fe = g.view[i];
            if (fe->selected) {
                RECT bg = cell;
                bg.left += S(3);
                bg.top += S(3);
                bg.right -= S(3);
                bg.bottom -= S(3);
                draw_round_rect(hdc, bg, S(6), CLR_SEL, CLR_ACCENT);
            } else if (i == s_hover) {
                RECT bg = cell;
                bg.left += S(3);
                bg.top += S(3);
                bg.right -= S(3);
                bg.bottom -= S(3);
                draw_round_rect(hdc, bg, S(6), RGB(45, 45, 47), RGB(60, 60, 62));
            }
            thumb.left = cell.left + (cellW - thumbSize) / 2;
            thumb.top = cell.top + S(8);
            thumb.right = thumb.left + thumbSize;
            thumb.bottom = thumb.top + thumbSize;
            draw_thumb(hdc, fe, thumb, thumbSize);
            m = db_get(fe->path);
            rating = m ? m->rating : 0;
            color = m ? m->color : COLOR_NONE;
            flag = m ? m->flag : FLAG_NONE;
            if (color != COLOR_NONE) {
                RECT strip = thumb;
                strip.top = strip.bottom - S(3);
                strip.bottom += S(0);
                FillRect(hdc, &strip, brush_of(color == COLOR_RED ? CLR_RED :
                    color == COLOR_YELLOW ? CLR_YELLOW : color == COLOR_GREEN ? CLR_GREEN :
                    color == COLOR_BLUE ? CLR_BLUE : CLR_PURPLE));
            }
            if (flag != FLAG_NONE) draw_flag_badge(hdc, thumb.right - S(9), thumb.top + S(9), flag);
            if (color != COLOR_NONE) draw_badge_dot(hdc, thumb.right - S(9), thumb.bottom - S(8), S(4), color, FALSE);
            nameRect.left = cell.left + S(6);
            nameRect.right = cell.right - S(6);
            nameRect.top = thumb.bottom + S(7);
            nameRect.bottom = nameRect.top + S(17);
            draw_text(hdc, fe->name, nameRect, fe->selected ? RGB(255, 255, 255) : CLR_TEXT,
                      g.fontSmall, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
            starRect.left = cell.left;
            starRect.right = cell.right;
            starRect.top = nameRect.bottom + S(1);
            starRect.bottom = starRect.top + S(12);
            if (!fe->isDir) draw_rating(hdc, rating, (cell.left + cell.right) / 2, starRect.top + S(5), S(4), S(2));
        }
    }
}

static void col_widths(int clientW, int *w, int n)
{
    int fixed;
    w[1] = S(64); w[2] = S(50); w[3] = S(56); w[4] = S(96);
    w[5] = S(84); w[6] = S(122); w[7] = S(138); w[8] = S(80);
    fixed = w[1] + w[2] + w[3] + w[4] + w[5] + w[6] + w[7] + w[8];
    w[0] = clientW - fixed - S(14);
    if (w[0] < S(110)) w[0] = S(110);
}

static void draw_details_header(HDC hdc, int width)
{
    wchar_t *titles[] = { L"名称", L"星级", L"色标", L"类型", L"尺寸", L"大小", L"修改日期", L"关键词", L"作者" };
    int widths[9], i, x = 0;
    int bar = content_bar_h();
    RECT hr;
    col_widths(width, widths, 9);
    hr.left = 0; hr.top = bar; hr.right = width; hr.bottom = bar + S(28);
    FillRect(hdc, &hr, brush_of(CLR_PANEL));
    for (i = 0; i < 9; i++) {
        RECT r;
        int sortCol = -1;
        if (i == 0) sortCol = 0;
        else if (i == 1) sortCol = 2;
        else if (i == 3) sortCol = 4;
        else if (i == 5) sortCol = 3;
        else if (i == 6) sortCol = 1;
        r.left = x + S(6);
        r.right = x + widths[i] - S(4);
        r.top = bar;
        r.bottom = bar + S(28);
        draw_text(hdc, titles[i], r, (sortCol >= 0 && sortCol == g.sortMode) ? CLR_ACCENT : CLR_TEXT_DIM,
                  g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        x += widths[i];
    }
    {
        HPEN pen = pen_of(CLR_BORDER, 1);
        HGDIOBJ old = (HGDIOBJ)SelectObject(hdc, pen);
        MoveToEx(hdc, 0, bar + S(27), NULL);
        LineTo(hdc, width, bar + S(27));
        SelectObject(hdc, old);
    }
}

static void draw_details(HDC hdc)
{
    int widths[9];
    int rowH = S(28);
    int bar = content_bar_h();
    int first, last, i;
    int savedDC;
    RECT cr;
    GetClientRect(g.content, &cr);
    draw_details_header(hdc, cr.right);
    col_widths(cr.right, widths, 9);
    if (g.viewCount <= 0) return;
    /* 行区域裁剪到列头以下，部分滚出的行不会盖住列头 */
    savedDC = SaveDC(hdc);
    IntersectClipRect(hdc, 0, bar + rowH, cr.right, cr.bottom);
    /* 只遍历可见行，避免大文件夹下逐行计算布局 */
    first = (g.scrollY - rowH) / rowH;
    if (first < 0) first = 0;
    last = (g.scrollY + cr.bottom) / rowH + 1;
    if (last >= g.viewCount) last = g.viewCount - 1;
    for (i = first; i <= last; i++) {
        RECT row;
        FileEntry *fe;
        Meta *m;
        int x = 0, rating, color;
        wchar_t dims[64], sizetext[64], date[64];
        RECT r;
        row.left = 0;
        row.right = cr.right;
        row.top = bar + rowH + i * rowH - g.scrollY;
        row.bottom = row.top + rowH;
        if (row.bottom <= bar + rowH || row.top >= cr.bottom) continue;
        fe = g.view[i];
        m = db_get(fe->path);
        rating = m ? m->rating : 0;
        color = m ? m->color : COLOR_NONE;
        if (fe->selected) FillRect(hdc, &row, brush_of(CLR_SEL));
        else if (i == s_hover) FillRect(hdc, &row, brush_of(RGB(42, 42, 44)));
        if (color != COLOR_NONE) {
            RECT strip = row;
            strip.right = strip.left + S(3);
            FillRect(hdc, &strip, brush_of(color == COLOR_RED ? CLR_RED :
                color == COLOR_YELLOW ? CLR_YELLOW : color == COLOR_GREEN ? CLR_GREEN :
                color == COLOR_BLUE ? CLR_BLUE : CLR_PURPLE));
        }
        if (!fe->isDir) {
            if (fe->pixW > 0) StringCchPrintfW(dims, 64, L"%d × %d", fe->pixW, fe->pixH);
            else StringCchPrintfW(dims, 64, L"—");
            format_size(fe->size, sizetext, 64);
        } else {
            StringCchPrintfW(dims, 64, L"—");
            StringCchPrintfW(sizetext, 64, L"文件夹");
        }
        format_date(fe->mtime, date, 64);
        /* 名称 */
        r.left = x + S(8); r.right = x + widths[0] - S(4); r.top = row.top; r.bottom = row.bottom;
        draw_text(hdc, fe->name, r, fe->selected ? RGB(255, 255, 255) :
                  (m && m->flag == FLAG_REJECT ? CLR_TEXT_FAINT : CLR_TEXT), g.fontUI,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (m && m->flag != FLAG_NONE) {
            COLORREF fc = m->flag == FLAG_KEEP ? CLR_GREEN : CLR_RED;
            HPEN pen = pen_of(fc, 1);
            HGDIOBJ old = SelectObject(hdc, pen);
            HBRUSH br = brush_of(fc);
            HGDIOBJ oldBr = SelectObject(hdc, br);
            Ellipse(hdc, x + S(2), row.top + S(9), x + S(10), row.top + S(17));
            SelectObject(hdc, old);
            SelectObject(hdc, oldBr);
        }
        x += widths[0];
        /* 星级 */
        if (!fe->isDir) draw_rating(hdc, rating, x + widths[1] / 2, row.top + S(14), S(4), S(1));
        x += widths[1];
        /* 色标 */
        if (!fe->isDir && color != COLOR_NONE) {
            draw_badge_dot(hdc, x + widths[2] / 2, row.top + S(14), S(5), color, FALSE);
        }
        x += widths[2];
        r.left = x + S(6); r.right = x + widths[3] - S(4); r.top = row.top; r.bottom = row.bottom;
        {
            wchar_t ext[32];
            path_ext_of(fe->path, ext, 32);
            upcase_ext(ext);
            draw_text(hdc, fe->isDir ? L"文件夹" : (ext[0] ? ext : L"文件"), r, CLR_TEXT_DIM,
                      g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        x += widths[3];
        r.left = x + S(6); r.right = x + widths[4] - S(4); r.top = row.top; r.bottom = row.bottom;
        draw_text(hdc, dims, r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        x += widths[4];
        r.left = x + S(6); r.right = x + widths[5] - S(4); r.top = row.top; r.bottom = row.bottom;
        draw_text(hdc, sizetext, r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        x += widths[5];
        r.left = x + S(6); r.right = x + widths[6] - S(4); r.top = row.top; r.bottom = row.bottom;
        draw_text(hdc, date, r, CLR_TEXT_DIM, g.fontSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        x += widths[6];
        r.left = x + S(6); r.right = x + widths[7] - S(4); r.top = row.top; r.bottom = row.bottom;
        draw_text(hdc, m ? m->keywords : L"", r, CLR_TEXT_DIM, g.fontSmall,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        x += widths[7];
        r.left = x + S(6); r.right = x + widths[8] - S(4); r.top = row.top; r.bottom = row.bottom;
        draw_text(hdc, m ? m->author : L"", r, CLR_TEXT_DIM, g.fontSmall,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        {
            HPEN pen = pen_of(RGB(48, 48, 50), 1);
            HGDIOBJ old = (HGDIOBJ)SelectObject(hdc, pen);
            MoveToEx(hdc, 0, row.bottom - 1, NULL);
            LineTo(hdc, cr.right, row.bottom - 1);
            SelectObject(hdc, old);
        }
    }
    RestoreDC(hdc, savedDC);
}

static void draw_empty(HDC hdc, RECT cr)
{
    const wchar_t *title, *sub;
    RECT r;
    int cy;
    if (s_imageCount > 0) return;
    if (filter_any(&g.filter)) {
        title = L"没有符合筛选条件的照片";
        sub = L"调整右侧筛选器，或点击“清除”恢复全部照片";
    } else if (g.src.kind == SRC_TRASH) {
        title = L"回收站为空";
        sub = L"删除的照片会先放到这里，可随时恢复";
    } else if (g.src.kind == SRC_COLL || g.src.kind == SRC_SMART || g.src.kind == SRC_LIB) {
        title = L"这里还没有照片";
        sub = L"在照片上右键，添加到收藏集；或先创建智能集合";
    } else {
        title = L"此文件夹没有照片";
        sub = L"将照片拖入窗口，或使用 文件 → 导入照片 / 导入文件夹";
    }
    cy = cr.bottom / 2 - S(80);
    {
        RECT box;
        box.left = cr.right / 2 - S(42);
        box.top = cy;
        box.right = box.left + S(84);
        box.bottom = box.top + S(62);
        draw_round_rect(hdc, box, S(8), RGB(42, 42, 44), RGB(60, 60, 62));
        {
            RECT lens;
            lens.left = box.left + S(28);
            lens.top = box.top + S(16);
            lens.right = lens.left + S(28);
            lens.bottom = lens.top + S(28);
            draw_round_rect(hdc, lens, S(14), RGB(32, 32, 34), RGB(110, 110, 112));
        }
    }
    r.left = 0; r.right = cr.right; r.top = cy + S(82); r.bottom = r.top + S(32);
    draw_text(hdc, title, r, CLR_TEXT, g.fontTitle, DT_CENTER | DT_SINGLELINE | DT_TOP);
    r.top = r.bottom + S(6); r.bottom = r.top + S(26);
    draw_text(hdc, sub, r, CLR_TEXT_DIM, g.fontUI, DT_CENTER | DT_SINGLELINE | DT_TOP);
}

static void draw_content_button(HDC hdc, RECT rc, const wchar_t *text, BOOL hover, BOOL enabled)
{
    draw_round_rect(hdc, rc, S(5),
                    hover ? CLR_PANEL3 : CLR_PANEL2,
                    hover ? CLR_ACCENT : RGB(72, 72, 74));
    draw_text(hdc, text, rc, enabled ? CLR_TEXT : CLR_TEXT_FAINT, g.fontSmall,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

static void draw_content_bar(HDC hdc, RECT cr)
{
    RECT bar, line, back, rename, info;
    int h = content_bar_h();
    int selected = app_selected_count();
    wchar_t text[400];
    const wchar_t *name;
    bar.left = 0; bar.top = 0; bar.right = cr.right; bar.bottom = h;
    FillRect(hdc, &bar, brush_of(CLR_PANEL));
    line.left = 0; line.right = cr.right; line.top = h - 1; line.bottom = h;
    FillRect(hdc, &line, brush_of(CLR_BORDER));
    content_bar_rects(&back, &rename);
    if (back.right > back.left)
        draw_content_button(hdc, back, L"← 返回上一页", s_barHover == 1, TRUE);
    draw_content_button(hdc, rename, L"重命名", s_barHover == 2, selected > 0);
    name = (g.src.kind == SRC_FOLDER && g.curDir[0]) ? path_basename(g.curDir) : g.src.label;
    if (selected > 0)
        StringCchPrintfW(text, 400, L"%s · 已选 %d / %d 项", name, selected, g.viewCount);
    else
        StringCchPrintfW(text, 400, L"%s · %d 项", name, g.viewCount);
    info.left = rename.right + S(10);
    info.right = cr.right - S(10);
    info.top = 0;
    info.bottom = h;
    if (info.right > info.left)
        draw_text(hdc, text, info, CLR_TEXT_FAINT, g.fontSmall,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
}

static void paint_content(HWND hwnd)
{
    PaintBuf pb;
    RECT cr;
    paint_begin(hwnd, &pb);
    GetClientRect(hwnd, &cr);
    FillRect(pb.mem, &cr, brush_of(CLR_BG));
    if (g.viewMode == 0) draw_grid(pb.mem);
    else draw_details(pb.mem);
    draw_empty(pb.mem, cr);
    draw_content_bar(pb.mem, cr);
    paint_end(&pb);
}

static void show_context_menu(int idx, POINT pt)
{
    HMENU menu = CreatePopupMenu();
    int cmd;
    BOOL trash = g.src.kind == SRC_TRASH;
    FileEntry *fe = (idx >= 0 && idx < g.viewCount) ? g.view[idx] : NULL;
    if (!fe) {
        AppendMenuW(menu, MF_STRING, ID_REFRESH, L"刷新\tF5");
        AppendMenuW(menu, MF_STRING, ID_NEW_FOLDER, L"新建文件夹\tCtrl+Shift+N");
        AppendMenuW(menu, MF_STRING, ID_IMPORT_FILES, L"导入照片…");
        AppendMenuW(menu, MF_STRING, ID_IMPORT_FOLDER, L"导入文件夹…");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, ID_SELECT_ALL, L"全选\tCtrl+A");
        cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.hwnd, NULL);
        DestroyMenu(menu);
        if (cmd) app_command(cmd);
        return;
    }
    if (fe->isDir) {
        AppendMenuW(menu, MF_STRING, ID_OPEN_APP, L"打开文件夹");
        AppendMenuW(menu, MF_STRING, ID_EXPLORER, L"在资源管理器中显示");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, ID_NEW_FOLDER, L"新建子文件夹…");
        AppendMenuW(menu, MF_STRING, ID_RENAME, L"重命名\tF2");
        AppendMenuW(menu, MF_STRING, ID_DELETE, L"删除到系统回收站\tDel");
        cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.hwnd, NULL);
        DestroyMenu(menu);
        if (cmd) app_command(cmd);
        return;
    }
    if (trash) {
        AppendMenuW(menu, MF_STRING, ID_RESTORE, L"恢复到原位置");
        AppendMenuW(menu, MF_STRING, ID_DELETE_PERM, L"永久删除");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, ID_EXPLORER, L"在资源管理器中显示");
        cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.hwnd, NULL);
        DestroyMenu(menu);
        if (cmd) app_command(cmd);
        return;
    }
    AppendMenuW(menu, MF_STRING, ID_VIEW_BIG, L"大图预览\t空格");
    AppendMenuW(menu, MF_STRING, ID_VIEW_COMPARE, L"比较选中照片…\tC");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, ID_OPEN_APP, L"用默认程序打开");
    AppendMenuW(menu, MF_STRING, ID_EXPLORER, L"在资源管理器中显示");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, ID_METADATA, L"编辑关键词 / 元数据…");
    AppendMenuW(menu, MF_STRING, ID_RENAME, L"重命名\tF2");
    AppendMenuW(menu, MF_STRING, ID_BATCH_RENAME, L"批量重命名…");
    AppendMenuW(menu, MF_STRING, ID_MOVE_TO, L"移动到文件夹…");
    AppendMenuW(menu, MF_STRING, ID_COPY_TO, L"复制到文件夹…");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, ID_LABEL_RATE_BASE + 5, L"5 星");
    AppendMenuW(menu, MF_STRING, ID_LABEL_COLOR_BASE + COLOR_RED, L"红色标签");
    AppendMenuW(menu, MF_STRING, ID_LABEL_KEEP, L"标记为保留\tK");
    AppendMenuW(menu, MF_STRING, ID_LABEL_REJECT, L"标记为排除\tX");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, ID_DELETE, L"删除到系统回收站\tDel");
    cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.hwnd, NULL);
    DestroyMenu(menu);
    if (cmd) app_command(cmd);
}

void view_show_context(int viewIndex, POINT pt)
{
    show_context_menu(viewIndex, pt);
}

void view_navigate(int delta)
{
    int idx = g.anchorView;
    if (idx < 0 && g.viewCount > 0) idx = 0;
    else idx += delta;
    if (idx < 0) idx = 0;
    if (idx >= g.viewCount) idx = g.viewCount - 1;
    if (g.viewCount == 0) return;
    view_focus_item(idx, TRUE);
}

FileEntry *view_focused_entry(void)
{
    int i;
    for (i = 0; i < g.viewCount; i++) if (g.view[i]->selected) return g.view[i];
    if (g.anchorView >= 0 && g.anchorView < g.viewCount) return g.view[g.anchorView];
    return NULL;
}

static void handle_key(WPARAM key)
{
    int idx = g.anchorView;
    int cols = grid_cols();
    int delta = 0;
    BOOL shift = (GetKeyState(VK_SHIFT) & 0x8000) ? TRUE : FALSE;
    if (g.viewCount == 0) return;
    switch (key) {
    case VK_LEFT: delta = -1; break;
    case VK_RIGHT: delta = 1; break;
    case VK_UP: delta = (g.viewMode == 0) ? -cols : -1; break;
    case VK_DOWN: delta = (g.viewMode == 0) ? cols : 1; break;
    case VK_HOME:
        if (shift && idx >= 0) {
            int i;
            for (i = 0; i < g.viewCount; i++) g.view[i]->selected = i <= idx;
            g.anchorView = 0;
            notify_selection();
        } else view_focus_item(0, TRUE);
        return;
    case VK_END:
        if (shift && idx >= 0) {
            int i;
            for (i = 0; i < g.viewCount; i++) g.view[i]->selected = i >= idx;
            g.anchorView = g.viewCount - 1;
            notify_selection();
        } else view_focus_item(g.viewCount - 1, TRUE);
        return;
    case VK_RETURN:
        if (idx >= 0 && idx < g.viewCount) {
            FileEntry *fe = g.view[idx];
            if (fe->isDir) app_navigate_folder(fe->path);
            else app_big_open();
        }
        return;
    case VK_BACK:
        if (g.src.kind == SRC_FOLDER && g.curDir[0]) {
            wchar_t parent[PB_MAX_PATH];
            str_copy(parent, PB_MAX_PATH, g.curDir);
            path_parent_of(parent);
            if (parent[0] && _wcsicmp(parent, g.curDir) != 0) app_navigate_folder(parent);
        }
        return;
    case VK_SPACE:
        app_big_open();
        return;
    case 'A':
        if (GetKeyState(VK_CONTROL) & 0x8000) view_select_all(TRUE);
        return;
    case VK_F2:
        app_command(ID_RENAME);
        return;
    case VK_DELETE:
        app_command(ID_DELETE);
        return;
    default:
        return;
    }
    if (idx < 0) {
        view_focus_item(0, TRUE);
        return;
    }
    if (shift) {
        int j, a = idx, b = idx + delta;
        if (a > b) { int t = a; a = b; b = t; }
        if (b >= g.viewCount) b = g.viewCount - 1;
        for (j = 0; j < g.viewCount; j++) g.view[j]->selected = (j >= a && j <= b);
        g.anchorView = idx + delta;
        if (g.anchorView < 0) g.anchorView = 0;
        if (g.anchorView >= g.viewCount) g.anchorView = g.viewCount - 1;
        ensure_visible(g.anchorView);
        notify_selection();
    } else {
        int n = idx + delta;
        if (n < 0) n = 0;
        if (n >= g.viewCount) n = g.viewCount - 1;
        view_focus_item(n, TRUE);
    }
}

static LRESULT CALLBACK content_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_content(hwnd);
        return 0;
    case WM_SIZE:
        update_scrollbar();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_VSCROLL: {
        SCROLLINFO si;
        int pos = g.scrollY;
        int line = S(40);
        memset(&si, 0, sizeof(si));
        si.cbSize = sizeof(si);
        si.fMask = SIF_ALL;
        GetScrollInfo(hwnd, SB_VERT, &si);
        switch (LOWORD(wp)) {
        case SB_LINEUP: pos -= line; break;
        case SB_LINEDOWN: pos += line; break;
        case SB_PAGEUP: pos -= (int)si.nPage; break;
        case SB_PAGEDOWN: pos += (int)si.nPage; break;
        case SB_THUMBPOSITION:
        case SB_THUMBTRACK: pos = si.nTrackPos; break;
        case SB_TOP: pos = 0; break;
        case SB_BOTTOM: pos = si.nMax; break;
        }
        g.scrollY = pos;
        update_scrollbar();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        g.scrollY -= delta / WHEEL_DELTA * S(90);
        update_scrollbar();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        int idx;
        int barHover = content_bar_hit(x, y);
        track_mouse();
        if (barHover != s_barHover) {
            RECT br;
            s_barHover = barHover;
            /* 只重绘顶部按钮条，避免鼠标划过时整页缩略图重绘 */
            GetClientRect(hwnd, &br);
            br.bottom = content_bar_h();
            InvalidateRect(hwnd, &br, FALSE);
        }
        if (barHover) {
            set_hover(-1);
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return 0;
        }
        idx = view_item_at(x, y);
        set_hover(idx);
        if (g.dragActive && (GetKeyState(VK_LBUTTON) & 0x8000)) {
            SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
        }
        if (s_dragCandidate && (GetKeyState(VK_LBUTTON) & 0x8000)) {
            int dx = x - s_dragOrigin.x, dy = y - s_dragOrigin.y;
            if (dx * dx + dy * dy > S(16) * S(16)) {
                g.dragActive = 1;
                SetCursor(LoadCursorW(NULL, IDC_SIZEALL));
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        s_mouseTracking = 0;
        s_barHover = 0;
        set_hover(-1);
        return 0;
    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        int idx;
        SetFocus(hwnd);
        if (y >= 0 && y < content_bar_h()) {
            int hit = content_bar_hit(x, y);
            if (hit == 1) content_go_back();
            else if (hit == 2) {
                int n = app_selected_count();
                if (n == 1) app_command(ID_RENAME);
                else if (n > 1) app_command(ID_BATCH_RENAME);
            }
            return 0;
        }
        idx = view_item_at(x, y);
        if (g.viewMode == 1 && y >= content_bar_h() && y < content_bar_h() + S(28)) {
            int widths[9], i, col = 0, acc = 0;
            RECT cr;
            GetClientRect(hwnd, &cr);
            col_widths(cr.right, widths, 9);
            for (i = 0; i < 9; i++) {
                if (x >= acc && x < acc + widths[i]) { col = i; break; }
                acc += widths[i];
            }
            {
                int mode = -1;
                if (col == 0) mode = 0;
                else if (col == 1) mode = 2;
                else if (col == 3) mode = 4;
                else if (col == 5) mode = 3;
                else if (col == 6) mode = 1;
                if (mode >= 0) {
                    if (g.sortMode == mode) g.sortAsc = !g.sortAsc;
                    else { g.sortMode = mode; g.sortAsc = 1; }
                    app_apply_filter();
                }
            }
            return 0;
        }
        select_click(idx, wp);
        s_dragCandidate = idx >= 0 ? 1 : 0;
        s_dragOrigin.x = x;
        s_dragOrigin.y = y;
        g.dragActive = 0;
        if (idx >= 0) SetCapture(hwnd);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt;
        GetCursorPos(&pt);
        if (g.dragActive) {
            BOOL copy = (GetKeyState(VK_CONTROL) & 0x8000) ? TRUE : FALSE;
            app_drop_at_screen(pt, copy);
        }
        g.dragActive = 0;
        s_dragCandidate = 0;
        ReleaseCapture();
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        int idx = view_item_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (idx >= 0) {
            FileEntry *fe = g.view[idx];
            select_click(idx, 0);
            if (fe->isDir) app_navigate_folder(fe->path);
            else app_big_open();
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT pt;
        int idx;
        pt.x = GET_X_LPARAM(lp);
        pt.y = GET_Y_LPARAM(lp);
        idx = view_item_at(pt.x, pt.y);
        if (idx >= 0) {
            FileEntry *fe = g.view[idx];
            if (!fe->selected) select_click(idx, 0);
        }
        ClientToScreen(hwnd, &pt);
        SetForegroundWindow(g.hwnd);
        view_show_context(idx, pt);
        return 0;
    }
    case WM_KEYDOWN:
        handle_key(wp);
        return 0;
    case WM_SETFOCUS:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_KILLFOCUS:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

BOOL view_register(HINSTANCE inst)
{
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = content_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = CONTENT_CLASS;
    return RegisterClassExW(&wc) != 0;
}

HWND view_create(HWND parent)
{
    return CreateWindowExW(0, CONTENT_CLASS, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL,
                           0, 0, 10, 10, parent, NULL, g.inst, NULL);
}

void view_set_thumb_size(void)
{
    g.anchorView = -1;
    image_reset_states();
    view_data_changed();
}
