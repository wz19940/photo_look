#include "app.h"

#define PROMPT_CLASS L"PBPromptDlg"
#define META_CLASS   L"PBMetaDlg"
#define BATCH_CLASS  L"PBBatchDlg"
#define CONFIRM_CLASS L"PBConfirmDlg"

static int S(int v) { return MulDiv(v, g.dpi, 96); }

static BOOL CALLBACK set_font_proc(HWND child, LPARAM lp)
{
    SendMessageW(child, WM_SETFONT, (WPARAM)lp, TRUE);
    return TRUE;
}

static void set_child_font(HWND hwnd)
{
    EnumChildWindows(hwnd, set_font_proc, (LPARAM)g.fontUI);
}

static HWND make_dialog_window(const wchar_t *cls, const wchar_t *title, int w, int h)
{
    RECT owner, work;
    MONITORINFO mi;
    int x, y;
    HWND dlg;
    GetWindowRect(g.hwnd, &owner);
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    work = mi.rcWork;
    x = owner.left + (owner.right - owner.left - S(w)) / 2;
    y = owner.top + (owner.bottom - owner.top - S(h)) / 2;
    if (x < work.left + S(10)) x = work.left + S(10);
    if (y < work.top + S(10)) y = work.top + S(10);
    if (x + S(w) > work.right - S(10)) x = work.right - S(10) - S(w);
    if (y + S(h) > work.bottom - S(10)) y = work.bottom - S(10) - S(h);
    dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, cls, title,
                          WS_POPUP | WS_CAPTION | WS_SYSMENU,
                          x, y, S(w), S(h), g.hwnd, NULL, g.inst, NULL);
    if (dlg) set_child_font(dlg);
    return dlg;
}

static void modal_run(HWND dlg)
{
    MSG msg;
    EnableWindow(g.hwnd, FALSE);
    while (IsWindow(dlg) && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g.hwnd, TRUE);
    SetForegroundWindow(g.hwnd);
}

static HBRUSH on_ctl_color(UINT msg, HDC hdc)
{
    if (msg == WM_CTLCOLORSTATIC) {
        SetBkColor(hdc, CLR_PANEL);
        SetTextColor(hdc, CLR_TEXT);
        return brush_of(CLR_PANEL);
    }
    if (msg == WM_CTLCOLOREDIT) {
        SetBkColor(hdc, RGB(24, 24, 24));
        SetTextColor(hdc, RGB(235, 235, 235));
        return brush_of(RGB(24, 24, 24));
    }
    return NULL;
}

/* ========================= 单行输入框 ========================= */

static struct {
    HWND edit;
    wchar_t *result;
} s_prompt;

static LRESULT CALLBACK prompt_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            int n = GetWindowTextLengthW(s_prompt.edit) + 1;
            wchar_t *buf;
            if (n < 2) { MessageBeep(MB_ICONWARNING); return 0; }
            buf = (wchar_t *)xcalloc((size_t)n * sizeof(wchar_t));
            GetWindowTextW(s_prompt.edit, buf, n);
            s_prompt.result = buf;
            DestroyWindow(hwnd);
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        HBRUSH br = on_ctl_color(msg, (HDC)wp);
        if (br) return (LRESULT)br;
        break;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

wchar_t *dlg_prompt(const wchar_t *title, const wchar_t *label, const wchar_t *initial)
{
    HWND dlg, lab, edit, ok, cancel;
    wchar_t *result;
    s_prompt.edit = NULL;
    s_prompt.result = NULL;
    dlg = make_dialog_window(PROMPT_CLASS, title, 500, 180);
    if (!dlg) return NULL;
    lab = CreateWindowExW(0, L"STATIC", label, WS_CHILD | WS_VISIBLE | SS_LEFT,
                          S(20), S(16), S(460), S(42), dlg, NULL, g.inst, NULL);
    edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", initial ? initial : L"",
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                           S(20), S(62), S(460), S(28), dlg, (HMENU)100, g.inst, NULL);
    ok = CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                         S(310), S(112), S(80), S(30), dlg, (HMENU)IDOK, g.inst, NULL);
    cancel = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                             S(400), S(112), S(80), S(30), dlg, (HMENU)IDCANCEL, g.inst, NULL);
    (void)lab;
    SendMessageW(edit, EM_SETLIMITTEXT, 512, 0);
    set_child_font(dlg);
    s_prompt.edit = edit;
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);
    SetFocus(edit);
    SendMessageW(edit, EM_SETSEL, 0, -1);
    modal_run(dlg);
    result = s_prompt.result;
    s_prompt.result = NULL;
    s_prompt.edit = NULL;
    return result;
}

/* ========================= 元数据编辑 ========================= */

typedef struct {
    HWND kw, author, copyright, note;
    BOOL single;
    BOOL ok;
    wchar_t *vkw, *vauthor, *vcopyright, *vnote;
} MetaDlgState;

static MetaDlgState s_metaDlg;

static wchar_t *get_edit_text(HWND h)
{
    int n = GetWindowTextLengthW(h) + 1;
    wchar_t *b;
    if (n < 1) n = 1;
    b = (wchar_t *)xcalloc((size_t)n * sizeof(wchar_t));
    GetWindowTextW(h, b, n);
    while (*b == L' ' || *b == L'\t' || *b == L'\r' || *b == L'\n') memmove(b, b + 1, wcslen(b) * sizeof(wchar_t));
    {
        int len = lstrlenW(b);
        while (len > 0 && (b[len - 1] == L' ' || b[len - 1] == L'\t' || b[len - 1] == L'\r' || b[len - 1] == L'\n')) b[--len] = 0;
    }
    return b;
}

static LRESULT CALLBACK meta_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            s_metaDlg.vkw = get_edit_text(s_metaDlg.kw);
            s_metaDlg.vauthor = get_edit_text(s_metaDlg.author);
            s_metaDlg.vcopyright = get_edit_text(s_metaDlg.copyright);
            s_metaDlg.vnote = get_edit_text(s_metaDlg.note);
            s_metaDlg.ok = TRUE;
            DestroyWindow(hwnd);
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        HBRUSH br = on_ctl_color(msg, (HDC)wp);
        if (br) return (LRESULT)br;
        break;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void dlg_metadata(void)
{
    int n = app_selected_count();
    FileEntry *first = view_focused_entry();
    Meta *m0 = NULL;
    HWND dlg, lab, ok, cancel;
    int y;
    if (g.src.kind == SRC_TRASH) {
        MessageBoxW(g.hwnd, L"回收站中的项目不能编辑元数据。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    if (n == 0) {
        MessageBoxW(g.hwnd, L"请先选择照片。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    memset(&s_metaDlg, 0, sizeof(s_metaDlg));
    s_metaDlg.single = (n == 1);
    if (first) m0 = db_get(first->path);
    dlg = make_dialog_window(META_CLASS, L"关键词 / 元数据", 620, 470);
    if (!dlg) return;
    {
        wchar_t title[200];
        StringCchPrintfW(title, 200, L"正在编辑 %d 个选中项目的元数据", n);
        lab = CreateWindowExW(0, L"STATIC", title, WS_CHILD | WS_VISIBLE | SS_LEFT,
                              S(20), S(10), S(580), S(22), dlg, NULL, g.inst, NULL);
        (void)lab;
    }
    y = 42;
    CreateWindowExW(0, L"STATIC", L"关键词（多个关键词用逗号或分号分隔，可用“客户/项目A”形成层级）",
                    WS_CHILD | WS_VISIBLE | SS_LEFT, S(20), y, S(580), S(20), dlg, NULL, g.inst, NULL);
    y += 22;
    s_metaDlg.kw = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT",
        (m0 && n == 1) ? m0->keywords : L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL,
        S(20), y, S(580), S(64), dlg, (HMENU)101, g.inst, NULL);
    y += 74;
    CreateWindowExW(0, L"STATIC", L"作者", WS_CHILD | WS_VISIBLE | SS_LEFT,
                    S(20), y, S(100), S(20), dlg, NULL, g.inst, NULL);
    s_metaDlg.author = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", (m0 && n == 1) ? m0->author : L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        S(120), y - 3, S(480), S(26), dlg, (HMENU)102, g.inst, NULL);
    y += 36;
    CreateWindowExW(0, L"STATIC", L"版权", WS_CHILD | WS_VISIBLE | SS_LEFT,
                    S(20), y, S(100), S(20), dlg, NULL, g.inst, NULL);
    s_metaDlg.copyright = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", (m0 && n == 1) ? m0->copyright : L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        S(120), y - 3, S(480), S(26), dlg, (HMENU)103, g.inst, NULL);
    y += 36;
    CreateWindowExW(0, L"STATIC", L"备注", WS_CHILD | WS_VISIBLE | SS_LEFT,
                    S(20), y, S(100), S(20), dlg, NULL, g.inst, NULL);
    s_metaDlg.note = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", (m0 && n == 1) ? m0->note : L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL,
        S(20), y + 20, S(580), S(80), dlg, (HMENU)104, g.inst, NULL);
    y += 110;
    CreateWindowExW(0, L"STATIC",
        n == 1 ? L"单项编辑：清空字段即清除对应信息。"
               : L"批量编辑：留空的字段不会修改；填写关键词会覆盖全部选中照片的关键词。",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, S(20), y, S(580), S(40), dlg, NULL, g.inst, NULL);
    ok = CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                         S(430), S(400), S(80), S(30), dlg, (HMENU)IDOK, g.inst, NULL);
    cancel = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                             S(520), S(400), S(80), S(30), dlg, (HMENU)IDCANCEL, g.inst, NULL);
    (void)ok; (void)cancel;
    set_child_font(dlg);
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);
    SetFocus(s_metaDlg.kw);
    SendMessageW(s_metaDlg.kw, EM_SETSEL, 0, -1);
    modal_run(dlg);
    if (s_metaDlg.ok) {
        int i;
        for (i = 0; i < g.viewCount; i++) {
            FileEntry *fe = g.view[i];
            Meta *m;
            if (!fe->selected || fe->isDir) continue;
            m = db_get_or_create(fe->path);
            if (!m) continue;
            if (s_metaDlg.single || (s_metaDlg.vkw && s_metaDlg.vkw[0])) meta_set_keywords(m, s_metaDlg.vkw);
            if (s_metaDlg.single || (s_metaDlg.vauthor && s_metaDlg.vauthor[0])) {
                free(m->author); m->author = xwcsdup(s_metaDlg.vauthor ? s_metaDlg.vauthor : L"");
            }
            if (s_metaDlg.single || (s_metaDlg.vcopyright && s_metaDlg.vcopyright[0])) {
                free(m->copyright); m->copyright = xwcsdup(s_metaDlg.vcopyright ? s_metaDlg.vcopyright : L"");
            }
            if (s_metaDlg.single || (s_metaDlg.vnote && s_metaDlg.vnote[0])) {
                free(m->note); m->note = xwcsdup(s_metaDlg.vnote ? s_metaDlg.vnote : L"");
            }
        }
        db_mark_dirty();
        app_notify_meta_changed();
    }
    free(s_metaDlg.vkw); free(s_metaDlg.vauthor);
    free(s_metaDlg.vcopyright); free(s_metaDlg.vnote);
    memset(&s_metaDlg, 0, sizeof(s_metaDlg));
}

/* ========================= 批量重命名 ========================= */

typedef struct {
    HWND prefix, start, digits, preview;
    wchar_t *vprefix;
    int vstart, vdigits;
    BOOL ok;
} BatchDlgState;

static BatchDlgState s_batch;

static FileEntry *batch_first(void)
{
    int i;
    for (i = 0; i < g.viewCount; i++) if (g.view[i]->selected && !g.view[i]->isDir) return g.view[i];
    return NULL;
}

static void batch_update_preview(void)
{
    wchar_t prefix[256], startBuf[32], digitsBuf[16], example[600];
    FileEntry *fe = batch_first();
    int start = 1, digits = 3, i;
    GetWindowTextW(s_batch.prefix, prefix, 256);
    GetWindowTextW(s_batch.start, startBuf, 32);
    GetWindowTextW(s_batch.digits, digitsBuf, 16);
    start = _wtoi(startBuf);
    digits = _wtoi(digitsBuf);
    if (digits < 1) digits = 1;
    if (digits > 6) digits = 6;
    {
        wchar_t num[32];
        StringCchPrintfW(num, 32, L"%d", start);
        i = lstrlenW(num);
        if (i < digits) {
            wchar_t padded[32];
            int z;
            for (z = 0; z < digits - i; z++) padded[z] = L'0';
            str_copy(padded + z, 32 - z, num);
            StringCchPrintfW(example, 600, L"示例：%s%s.%s", prefix, padded, fe ? fe->ext : L"jpg");
        } else {
            StringCchPrintfW(example, 600, L"示例：%s%s.%s", prefix, num, fe ? fe->ext : L"jpg");
        }
    }
    SetWindowTextW(s_batch.preview, example);
}

static LRESULT CALLBACK batch_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            wchar_t startBuf[32], digitsBuf[16];
            s_batch.vprefix = get_edit_text(s_batch.prefix);
            GetWindowTextW(s_batch.start, startBuf, 32);
            GetWindowTextW(s_batch.digits, digitsBuf, 16);
            s_batch.vstart = _wtoi(startBuf);
            s_batch.vdigits = _wtoi(digitsBuf);
            if (!s_batch.vprefix[0]) {
                MessageBoxW(hwnd, L"请填写文件名前缀。", PB_APPNAME, MB_ICONWARNING);
                free(s_batch.vprefix);
                s_batch.vprefix = NULL;
                return 0;
            }
            if (s_batch.vdigits < 1) s_batch.vdigits = 1;
            if (s_batch.vdigits > 6) s_batch.vdigits = 6;
            if (s_batch.vstart < 0) s_batch.vstart = 0;
            s_batch.ok = TRUE;
            DestroyWindow(hwnd);
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (HIWORD(wp) == EN_CHANGE && (LOWORD(wp) == 201 || LOWORD(wp) == 202 || LOWORD(wp) == 203)) {
            batch_update_preview();
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        HBRUSH br = on_ctl_color(msg, (HDC)wp);
        if (br) return (LRESULT)br;
        break;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void dlg_batch_rename(void)
{
    int n = 0, i;
    HWND dlg;
    for (i = 0; i < g.viewCount; i++) if (g.view[i]->selected && !g.view[i]->isDir) n++;
    if (n == 0) {
        MessageBoxW(g.hwnd, L"请先选择要重命名的照片。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    if (g.src.kind == SRC_TRASH) {
        MessageBoxW(g.hwnd, L"回收站中的项目不能重命名。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    memset(&s_batch, 0, sizeof(s_batch));
    dlg = make_dialog_window(BATCH_CLASS, L"批量重命名", 560, 320);
    if (!dlg) return;
    CreateWindowExW(0, L"STATIC", L"文件名前缀", WS_CHILD | WS_VISIBLE | SS_LEFT,
                    S(20), S(22), S(120), S(20), dlg, NULL, g.inst, NULL);
    s_batch.prefix = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"照片_",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        S(140), S(18), S(380), S(26), dlg, (HMENU)201, g.inst, NULL);
    CreateWindowExW(0, L"STATIC", L"起始编号", WS_CHILD | WS_VISIBLE | SS_LEFT,
                    S(20), S(62), S(120), S(20), dlg, NULL, g.inst, NULL);
    s_batch.start = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"1",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
        S(140), S(58), S(120), S(26), dlg, (HMENU)202, g.inst, NULL);
    CreateWindowExW(0, L"STATIC", L"编号位数", WS_CHILD | WS_VISIBLE | SS_LEFT,
                    S(280), S(62), S(100), S(20), dlg, NULL, g.inst, NULL);
    s_batch.digits = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"3",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
        S(380), S(58), S(140), S(26), dlg, (HMENU)203, g.inst, NULL);
    s_batch.preview = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
        S(20), S(105), S(500), S(26), dlg, NULL, g.inst, NULL);
    CreateWindowExW(0, L"STATIC", L"将按当前选择顺序重命名；遇到同名文件会自动追加序号。",
                    WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
                    S(20), S(140), S(500), S(24), dlg, NULL, g.inst, NULL);
    CreateWindowExW(0, L"BUTTON", L"开始重命名", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                    S(350), S(200), S(110), S(32), dlg, (HMENU)IDOK, g.inst, NULL);
    CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                    S(470), S(200), S(70), S(32), dlg, (HMENU)IDCANCEL, g.inst, NULL);
    set_child_font(dlg);
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);
    SetFocus(s_batch.prefix);
    SendMessageW(s_batch.prefix, EM_SETSEL, 0, -1);
    batch_update_preview();
    modal_run(dlg);
    if (s_batch.ok) {
        int num = s_batch.vstart, done = 0, fail = 0;
        for (i = 0; i < g.viewCount; i++) {
            FileEntry *fe = g.view[i];
            wchar_t oldPath[PB_MAX_PATH], dir[PB_MAX_PATH], newName[600], numStr[32], newPath[PB_MAX_PATH];
            int len, z;
            if (!fe->selected || fe->isDir) continue;
            StringCchPrintfW(numStr, 32, L"%d", num);
            len = lstrlenW(numStr);
            if (len < s_batch.vdigits) {
                wchar_t padded[32];
                for (z = 0; z < s_batch.vdigits - len; z++) padded[z] = L'0';
                str_copy(padded + z, 32 - z, numStr);
                StringCchPrintfW(newName, 600, L"%s%s.%s", s_batch.vprefix, padded, fe->ext);
            } else {
                StringCchPrintfW(newName, 600, L"%s%s.%s", s_batch.vprefix, numStr, fe->ext);
            }
            str_copy(oldPath, PB_MAX_PATH, fe->path);
            str_copy(dir, PB_MAX_PATH, oldPath);
            path_parent_of(dir);
            path_join(newPath, PB_MAX_PATH, dir, newName);
            if (_wcsicmp(oldPath, newPath) != 0) {
                wchar_t unique[PB_MAX_PATH];
                unique_path(newPath, unique, PB_MAX_PATH);
                if (MoveFileExW(oldPath, unique, 0)) {
                    db_rename_path(oldPath, unique);
                    done++;
                } else fail++;
            }
            num++;
        }
        db_mark_dirty();
        if (fail) {
            wchar_t msg[200];
            StringCchPrintfW(msg, 200, L"批量重命名完成：成功 %d 个，失败 %d 个。", done, fail);
            MessageBoxW(g.hwnd, msg, PB_APPNAME, MB_ICONINFORMATION);
        }
        app_reload();
    }
    free(s_batch.vprefix);
    memset(&s_batch, 0, sizeof(s_batch));
}

/* ========================= 常用命令 ========================= */

static struct {
    HWND check;
    BOOL ok;
    BOOL skip;
    BOOL checked;
} s_confirmDelete;

static void draw_confirm_check(HWND hwnd, const DRAWITEMSTRUCT *dis)
{
    RECT rc = dis->rcItem;
    RECT box, tr;
    int bs = S(14);
    HDC hdc = dis->hDC;
    FillRect(hdc, &rc, brush_of(CLR_PANEL));
    box.left = rc.left + S(2);
    box.right = box.left + bs;
    box.top = rc.top + (rc.bottom - rc.top - bs) / 2;
    box.bottom = box.top + bs;
    draw_round_rect(hdc, box, S(3),
                    s_confirmDelete.checked ? CLR_ACCENT_DARK : RGB(30, 30, 32),
                    s_confirmDelete.checked ? CLR_ACCENT : RGB(150, 150, 150));
    if (s_confirmDelete.checked) {
        HPEN pen = pen_of(RGB(255, 255, 255), S(2));
        HPEN old = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, box.left + S(3), box.top + bs / 2, NULL);
        LineTo(hdc, box.left + bs / 2 - S(1), box.bottom - S(3));
        LineTo(hdc, box.right - S(3), box.top + S(3));
        SelectObject(hdc, old);
    }
    tr = rc;
    tr.left = box.right + S(8);
    tr.right -= S(2);
    draw_text(hdc, L"如果勾取下次不再提醒", tr, RGB(255, 255, 255), g.fontUI,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (dis->itemState & ODS_FOCUS) {
        RECT fr = rc;
        InflateRect(&fr, -S(1), -S(1));
        SetTextColor(hdc, RGB(255, 255, 255));
        SetBkColor(hdc, CLR_PANEL);
        DrawFocusRect(hdc, &fr);
    }
    (void)hwnd;
}

static LRESULT CALLBACK confirm_delete_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) == 100) {
            if (HIWORD(wp) == BN_CLICKED) {
                s_confirmDelete.checked = !s_confirmDelete.checked;
                InvalidateRect(s_confirmDelete.check, NULL, FALSE);
            }
            return 0;
        }
        if (LOWORD(wp) == IDOK) {
            s_confirmDelete.ok = TRUE;
            s_confirmDelete.skip = s_confirmDelete.checked;
            DestroyWindow(hwnd);
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lp;
        if (dis && dis->CtlID == 100) {
            draw_confirm_check(hwnd, dis);
            return TRUE;
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HBRUSH br = on_ctl_color(msg, (HDC)wp);
        if (br) return (LRESULT)br;
        if (msg == WM_CTLCOLORBTN) {
            SetBkColor((HDC)wp, CLR_PANEL);
            SetTextColor((HDC)wp, RGB(255, 255, 255));
            return (LRESULT)brush_of(CLR_PANEL);
        }
        break;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* 删除到系统回收站的确认框：带“下次不再提醒”勾选项 */
int dlg_confirm_delete(const wchar_t *msg)
{
    const wchar_t *skip = cfg_get(L"skipDeleteConfirm", L"0");
    HWND dlg, check, ok, cancel;
    if (skip && _wcsicmp(skip, L"1") == 0) return TRUE;
    s_confirmDelete.check = NULL;
    s_confirmDelete.ok = FALSE;
    s_confirmDelete.skip = FALSE;
    s_confirmDelete.checked = FALSE;
    dlg = make_dialog_window(CONFIRM_CLASS, L"删除", 540, 280);
    if (!dlg) return dlg_confirm(msg, L"删除");
    CreateWindowExW(0, L"STATIC", msg, WS_CHILD | WS_VISIBLE | SS_LEFT,
                    S(20), S(16), S(500), S(94), dlg, NULL, g.inst, NULL);
    check = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                            S(20), S(118), S(300), S(24), dlg, (HMENU)100, g.inst, NULL);
    ok = CreateWindowExW(0, L"BUTTON", L"删除", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                         S(350), S(190), S(80), S(30), dlg, (HMENU)IDOK, g.inst, NULL);
    cancel = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                             S(440), S(190), S(80), S(30), dlg, (HMENU)IDCANCEL, g.inst, NULL);
    set_child_font(dlg);
    s_confirmDelete.check = check;
    ShowWindow(dlg, SW_SHOW);
    SetForegroundWindow(dlg);
    SetFocus(ok);
    modal_run(dlg);
    if (s_confirmDelete.ok && s_confirmDelete.skip) {
        cfg_set(L"skipDeleteConfirm", L"1");
        cfg_save();
    }
    s_confirmDelete.check = NULL;
    return s_confirmDelete.ok;
}

int dlg_confirm(const wchar_t *msg, const wchar_t *title)
{
    return MessageBoxW(g.hwnd, msg, title ? title : PB_APPNAME, MB_YESNO | MB_ICONQUESTION) == IDYES;
}

static const wchar_t *current_target_dir(void)
{
    if (g.src.kind == SRC_FOLDER && g.curDir[0]) return g.curDir;
    return g.workspace;
}

void dlg_new_folder(void)
{
    wchar_t *name;
    wchar_t path[PB_MAX_PATH];
    const wchar_t *target = current_target_dir();
    if (!target || !target[0]) return;
    if (!is_workspace_path(target) && !dlg_confirm(L"将在“我的空间”之外创建文件夹，是否继续？", L"新建文件夹"))
        return;
    name = dlg_prompt(L"新建文件夹", L"文件夹名称：", L"新建文件夹");
    if (!name) return;
    sanitize_filename(name);
    if (!name[0]) { free(name); return; }
    if (make_folder(target, name, path, PB_MAX_PATH)) {
        if (g.src.kind != SRC_FOLDER) app_open_folder(target);
        else app_reload();
        app_update_status();
    } else {
        MessageBoxW(g.hwnd, L"创建文件夹失败：名称可能已存在或包含非法字符。", PB_APPNAME, MB_ICONWARNING);
    }
    free(name);
}

void dlg_rename(void)
{
    FileEntry *fe = view_focused_entry();
    wchar_t *name;
    wchar_t newPath[PB_MAX_PATH];
    if (!fe) {
        MessageBoxW(g.hwnd, L"请先选择一个文件或文件夹。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    if (fe->isTrash || g.src.kind == SRC_TRASH) {
        MessageBoxW(g.hwnd, L"请先将项目从回收站恢复后再重命名。", PB_APPNAME, MB_ICONINFORMATION);
        return;
    }
    if (is_protected_path(fe->path)) {
        MessageBoxW(g.hwnd, L"该位置受系统保护，不能重命名。", PB_APPNAME, MB_ICONWARNING);
        return;
    }
    if (!is_workspace_path(fe->path) && !dlg_confirm(L"该项目位于“我的空间”之外，重命名可能影响其他程序，是否继续？", L"重命名"))
        return;
    name = dlg_prompt(L"重命名", L"输入新的名称（不要包含路径分隔符）：", fe->name);
    if (!name) return;
    sanitize_filename(name);
    if (!name[0] || _wcsicmp(name, fe->name) == 0) { free(name); return; }
    if (rename_entry(fe->path, name, newPath, PB_MAX_PATH)) {
        db_rename_path(fe->path, newPath);
        db_mark_dirty();
        app_reload();
    } else {
        MessageBoxW(g.hwnd, L"重命名失败：目标名称可能已存在。", PB_APPNAME, MB_ICONWARNING);
    }
    free(name);
}

void dlg_new_collection(void)
{
    wchar_t *name = dlg_prompt(L"新建收藏集", L"收藏集名称：", L"新收藏集");
    if (!name) return;
    if (name[0]) {
        coll_create(name);
        db_mark_dirty();
        app_refresh_tree();
    }
    free(name);
}

void dlg_save_smart(void)
{
    wchar_t *name;
    if (!filter_any(&g.filter)) {
        if (!dlg_confirm(L"当前没有筛选条件。仍要保存为显示全部照片的智能集合吗？", L"保存智能集合")) return;
    }
    name = dlg_prompt(L"保存智能集合", L"名称：", L"我的智能集合");
    if (!name) return;
    if (name[0]) {
        smart_add(name, &g.filter);
        db_mark_dirty();
        app_refresh_tree();
    }
    free(name);
}

void dlg_choose_folder(wchar_t *out, int cap, const wchar_t *title)
{
    BROWSEINFOW bi;
    LPITEMIDLIST pidl;
    wchar_t path[PB_MAX_PATH];
    out[0] = 0;
    memset(&bi, 0, sizeof(bi));
    bi.hwndOwner = g.hwnd;
    bi.lpszTitle = title ? title : L"选择文件夹";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        if (SHGetPathFromIDListW(pidl, path)) str_copy(out, cap, path);
        CoTaskMemFree(pidl);
    }
}

void dlg_import_files(void)
{
    OPENFILENAMEW ofn;
    wchar_t files[32768];
    const wchar_t *target = current_target_dir();
    int okCount = 0;
    if (!target || !dir_exists_w(target)) return;
    memset(files, 0, sizeof(files));
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = L"照片与视频\0*.jpg;*.jpeg;*.png;*.gif;*.bmp;*.tif;*.tiff;*.webp;*.heic;*.avif;*.psd;*.psb;*.ai;*.pdf;*.cr2;*.cr3;*.nef;*.arw;*.dng;*.orf;*.rw2;*.raf;*.mp4;*.m4v;*.mov;*.avi;*.wmv;*.mkv;*.webm;*.mpg;*.mpeg;*.m2ts;*.mts;*.3gp;*.ogv;*.flv;*.asf\0图片文件\0*.jpg;*.jpeg;*.png;*.gif;*.bmp;*.tif;*.tiff;*.webp;*.heic;*.avif;*.psd;*.psb;*.ai;*.pdf;*.cr2;*.cr3;*.nef;*.arw;*.dng;*.orf;*.rw2;*.raf\0视频文件\0*.mp4;*.m4v;*.mov;*.avi;*.wmv;*.mkv;*.webm;*.mpg;*.mpeg;*.m2ts;*.mts;*.3gp;*.ogv;*.flv;*.asf\0所有文件\0*.*\0";
    ofn.lpstrFile = files;
    ofn.nMaxFile = 32768;
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = L"导入照片或视频";
    if (!GetOpenFileNameW(&ofn)) return;
    {
        wchar_t *p = files;
        wchar_t dir[PB_MAX_PATH];
        int multi = 0;
        str_copy(dir, PB_MAX_PATH, p);
        p += lstrlenW(p) + 1;
        if (*p) multi = 1;
        if (!multi) {
            wchar_t dest[PB_MAX_PATH];
            if (copy_entry_to_dir(dir, target, dest, PB_MAX_PATH)) okCount++;
        } else {
            while (*p) {
                wchar_t src[PB_MAX_PATH], dest[PB_MAX_PATH];
                path_join(src, PB_MAX_PATH, dir, p);
                if (copy_entry_to_dir(src, target, dest, PB_MAX_PATH)) okCount++;
                p += lstrlenW(p) + 1;
            }
        }
    }
    if (okCount) app_reload();
    else MessageBoxW(g.hwnd, L"没有导入任何文件。", PB_APPNAME, MB_ICONINFORMATION);
}

void dlg_import_folder(void)
{
    wchar_t src[PB_MAX_PATH], dest[PB_MAX_PATH];
    const wchar_t *target = current_target_dir();
    if (!target) return;
    dlg_choose_folder(src, PB_MAX_PATH, L"选择要导入的文件夹");
    if (!src[0]) return;
    if (copy_entry_to_dir(src, target, dest, PB_MAX_PATH)) app_reload();
    else MessageBoxW(g.hwnd, L"导入文件夹失败。", PB_APPNAME, MB_ICONWARNING);
}

void dlg_shortcuts(void)
{
    MessageBoxW(g.hwnd,
        L"常用快捷键\n\n"
        L"Ctrl+O          打开文件夹\n"
        L"Ctrl+Shift+N    新建文件夹\n"
        L"Ctrl+I          导入照片\n"
        L"F5              刷新\n"
        L"F2              重命名\n"
        L"Del             删除到系统回收站\n"
        L"Ctrl+A          全选\n"
        L"Ctrl+F          搜索\n"
        L"空格            大图预览 / 关闭大图\n"
        L"C               比较选中的 2-4 张照片\n"
        L"0-5             设置星级（0 为清除）\n"
        L"6-9             红 / 黄 / 绿 / 蓝色标\n"
        L"Shift+6         紫色色标\n"
        L"K / X / U       保留 / 排除 / 清除旗标\n"
        L"Ctrl+1 / Ctrl+2 缩略图 / 详细视图\n"
        L"Ctrl+= / Ctrl+- 放大 / 缩小缩略图\n"
        L"← → ↑ ↓         切换照片\n"
        L"Backspace       返回上一级文件夹\n\n"
        L"便签面板：拖动标题栏移动，拖动边缘或右下角改变大小；\n"
        L"靠近其他面板边缘会自动吸附。点击面板任意区域可置顶。\n"
        L"视图 → 重置便签布局可恢复默认排列。\n\n"
        L"预览面板：选择 1-4 张照片会同时预览；鼠标悬停在哪张图上，\n"
        L"滚轮就缩放哪张图，按住拖动可独立平移。\n\n"
        L"大图预览中：← → 切换，+/- 缩放，F 适应窗口，1 实际像素。\n"
        L"比较视图中：点击面板聚焦，Tab 切换，滚轮缩放，拖动平移。",
        L"快捷键", MB_OK | MB_ICONINFORMATION);
}

void dlg_about(void)
{
    MessageBoxW(g.hwnd,
        L"图管理 · 照片资产管理\n"
        L"版本 1.0（C / Win32 原生实现）\n\n"
        L"复刻 Adobe Bridge 式工作流：\n"
        L"浏览 · 标记 · 分类 · 筛选 · 预览 · 比较 · 文件管理\n\n"
        L"布局：便签式面板，可自由拖动、缩放并记忆位置。\n"
        L"“我的空间”位置可在 工具 → 设置我的空间位置 中自定义。\n\n"
        L"图像解码：Windows Imaging Component（WIC）\n"
        L"特殊格式：内嵌 JPEG 预览 + Windows Shell 缩略图\n"
        L"支持 JPEG / PNG / GIF / BMP / TIFF / WebP / HEIC / AVIF /\n"
        L"PSD / PSB / AI / PDF / 常见 RAW（尽力解码）。\n\n"
        L"索引数据保存在：%LOCALAPPDATA%\\PhotoBridge",
        L"关于 图管理", MB_OK | MB_ICONINFORMATION);
}

/* ========================= 注册 ========================= */

BOOL dialogs_register(HINSTANCE inst)
{
    WNDCLASSEXW wc;
    (void)inst;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = prompt_proc;
    wc.hInstance = g.inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = g.brushPanel;
    wc.lpszClassName = PROMPT_CLASS;
    if (!RegisterClassExW(&wc)) return FALSE;
    wc.lpfnWndProc = meta_dlg_proc;
    wc.lpszClassName = META_CLASS;
    if (!RegisterClassExW(&wc)) return FALSE;
    wc.lpfnWndProc = batch_proc;
    wc.lpszClassName = BATCH_CLASS;
    if (!RegisterClassExW(&wc)) return FALSE;
    wc.lpfnWndProc = confirm_delete_proc;
    wc.lpszClassName = CONFIRM_CLASS;
    if (!RegisterClassExW(&wc)) return FALSE;
    return TRUE;
}
