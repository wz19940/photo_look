#include "app.h"

typedef struct {
    int kind;
    int index;
    int populated;
    wchar_t path[PB_MAX_PATH];
} TND;

static HTREEITEM s_spaceSection = NULL;
static HTREEITEM s_desktopItem = NULL;
static HTREEITEM s_computerItem = NULL;
static HTREEITEM s_collSection = NULL;
static HTREEITEM s_smartSection = NULL;
static HTREEITEM s_libItem = NULL;
static HTREEITEM s_trashItem = NULL;

static BOOL node_is_folder(int kind)
{
    return kind == NODE_SPACE || kind == NODE_FOLDER ||
           kind == NODE_DESKTOP || kind == NODE_DRIVE;
}

static TND *tnd_of(HTREEITEM item)
{
    TVITEMW tv;
    if (!item) return NULL;
    memset(&tv, 0, sizeof(tv));
    tv.mask = TVIF_HANDLE | TVIF_PARAM;
    tv.hItem = item;
    if (SendMessageW(g.tree, TVM_GETITEMW, 0, (LPARAM)&tv)) return (TND *)tv.lParam;
    return NULL;
}

static HTREEITEM add_node(HTREEITEM parent, const wchar_t *text, int kind, int index,
                          const wchar_t *path, BOOL hasChildren)
{
    TVINSERTSTRUCTW ins;
    TND *t = (TND *)xcalloc(sizeof(TND));
    t->kind = kind;
    t->index = index;
    t->populated = 0;
    if (path) str_copy(t->path, PB_MAX_PATH, path);
    memset(&ins, 0, sizeof(ins));
    ins.hParent = parent;
    ins.hInsertAfter = TVI_LAST;
    ins.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN;
    ins.item.pszText = (LPWSTR)text;
    ins.item.lParam = (LPARAM)t;
    ins.item.cChildren = hasChildren ? 1 : 0;
    return (HTREEITEM)SendMessageW(g.tree, TVM_INSERTITEMW, 0, (LPARAM)&ins);
}

static void free_tree_children(HTREEITEM item)
{
    HTREEITEM child;
    if (!item) return;
    child = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)item);
    while (child) {
        HTREEITEM next = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)child);
        free_tree_children(child);
        free((void *)tnd_of(child));
        SendMessageW(g.tree, TVM_DELETEITEM, 0, (LPARAM)child);
        child = next;
    }
}

static void free_all_nodes(void)
{
    HTREEITEM root = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_ROOT, 0);
    while (root) {
        HTREEITEM next = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)root);
        free_tree_children(root);
        free((void *)tnd_of(root));
        SendMessageW(g.tree, TVM_DELETEITEM, 0, (LPARAM)root);
        root = next;
    }
    s_spaceSection = s_desktopItem = s_computerItem = NULL;
    s_collSection = s_smartSection = s_libItem = s_trashItem = NULL;
}

static int cmp_names(const void *a, const void *b)
{
    return StrCmpLogicalW(*(const wchar_t **)a, *(const wchar_t **)b);
}

static void populate_folder(HTREEITEM item, TND *t)
{
    wchar_t pattern[PB_MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    wchar_t **names = NULL;
    int count = 0, cap = 0, i;
    if (!t || t->populated) return;
    t->populated = 1;
    path_join(pattern, PB_MAX_PATH, t->path, L"*");
    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        TVITEMW tv;
        memset(&tv, 0, sizeof(tv));
        tv.mask = TVIF_CHILDREN;
        tv.hItem = item;
        tv.cChildren = 0;
        SendMessageW(g.tree, TVM_SETITEMW, 0, (LPARAM)&tv);
        return;
    }
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (_wcsicmp(fd.cFileName, L"$RECYCLE.BIN") == 0 ||
            _wcsicmp(fd.cFileName, L"System Volume Information") == 0) continue;
        if (count >= cap) {
            cap = cap ? cap * 2 : 32;
            names = (wchar_t **)xrealloc(names, (size_t)cap * sizeof(wchar_t *));
        }
        names[count++] = xwcsdup(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (count > 1) qsort(names, (size_t)count, sizeof(wchar_t *), cmp_names);
    for (i = 0; i < count; i++) {
        wchar_t full[PB_MAX_PATH];
        path_join(full, PB_MAX_PATH, t->path, names[i]);
        add_node(item, names[i], NODE_FOLDER, 0, full, TRUE);
    }
    {
        TVITEMW tv;
        memset(&tv, 0, sizeof(tv));
        tv.mask = TVIF_CHILDREN;
        tv.hItem = item;
        tv.cChildren = count > 0 ? 1 : 0;
        SendMessageW(g.tree, TVM_SETITEMW, 0, (LPARAM)&tv);
    }
    for (i = 0; i < count; i++) free(names[i]);
    free(names);
}

static void add_drives(void)
{
    wchar_t drives[512];
    wchar_t *p;
    if (!s_computerItem) return;
    if (!GetLogicalDriveStringsW(511, drives)) return;
    p = drives;
    while (*p) {
        UINT type = GetDriveTypeW(p);
        if (type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_REMOTE) {
            add_node(s_computerItem, p, NODE_DRIVE, 0, p, TRUE);
        }
        p += lstrlenW(p) + 1;
    }
}

void tree_build(void)
{
    int i;
    BOOL oldBusy = g.treeBusy;
    if (!g.tree) return;
    g.treeBusy = 1;
    free_all_nodes();
    if (space_count() > 0) {
        s_spaceSection = add_node(TVI_ROOT, L"本地空间", NODE_SPACE_SECTION, 0, NULL, TRUE);
        for (i = 0; i < space_count(); i++) {
            const wchar_t *nm = space_name(i);
            const wchar_t *pp = space_path(i);
            if (!pp[0]) continue;
            add_node(s_spaceSection, nm[0] ? nm : L"本地空间", NODE_SPACE, i, pp, TRUE);
        }
    }
    if (g.desktop[0]) {
        s_desktopItem = add_node(TVI_ROOT, L"桌面", NODE_DESKTOP, 0, g.desktop, TRUE);
    }
    s_computerItem = add_node(TVI_ROOT, L"此电脑", NODE_COMPUTER, 0, NULL, TRUE);
    add_drives();
    if (s_spaceSection) {
        HTREEITEM first;
        SendMessageW(g.tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)s_spaceSection);
        first = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)s_spaceSection);
        if (first) SendMessageW(g.tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)first);
    }
    SendMessageW(g.tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)s_computerItem);
    g.treeBusy = oldBusy;
}

static HTREEITEM find_root_by_kind(int kind)
{
    HTREEITEM item = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_ROOT, 0);
    while (item) {
        TND *t = tnd_of(item);
        if (t && t->kind == kind) return item;
        item = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)item);
    }
    return NULL;
}

static HTREEITEM space_item_at(int index)
{
    HTREEITEM item;
    if (!s_spaceSection || index < 0) return NULL;
    item = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)s_spaceSection);
    while (item) {
        TND *t = tnd_of(item);
        if (t && t->kind == NODE_SPACE && t->index == index) return item;
        item = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)item);
    }
    return NULL;
}

BOOL tree_reveal(const wchar_t *path)
{
    HTREEITEM cur = NULL, item;
    BOOL oldBusy;
    int si;
    if (!g.tree || !path) return FALSE;
    oldBusy = g.treeBusy;
    g.treeBusy = 1;
    si = space_parent_index(path);
    if (si >= 0) cur = space_item_at(si);
    if (!cur && g.desktop[0] && s_desktopItem && path_is_sub(path, g.desktop)) {
        cur = s_desktopItem;
    }
    if (!cur) {
        HTREEITEM child = s_computerItem ? (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)s_computerItem) : NULL;
        while (child) {
            TND *ct = tnd_of(child);
            if (ct && ct->path[0] && path_is_sub(path, ct->path)) { cur = child; break; }
            child = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)child);
        }
    }
    while (cur) {
        TND *t = tnd_of(cur);
        if (!t) break;
        if (_wcsicmp(t->path, path) == 0) {
            SendMessageW(g.tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)cur);
            SendMessageW(g.tree, TVM_ENSUREVISIBLE, 0, (LPARAM)cur);
            g.treeBusy = oldBusy;
            return TRUE;
        }
        if (node_is_folder(t->kind)) {
            HTREEITEM best = NULL;
            int bestLen = -1;
            if (!t->populated) {
                SendMessageW(g.tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)cur);
            }
            item = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)cur);
            while (item) {
                TND *ct = tnd_of(item);
                if (ct && ct->path[0] && path_is_sub(path, ct->path)) {
                    int len = lstrlenW(ct->path);
                    if (len > bestLen) { best = item; bestLen = len; }
                }
                item = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)item);
            }
            if (best) { cur = best; continue; }
        }
        break;
    }
    g.treeBusy = oldBusy;
    return FALSE;
}

void tree_select_current_source(void)
{
    BOOL oldBusy = g.treeBusy;
    g.treeBusy = 1;
    if (g.src.kind == SRC_FOLDER) {
        tree_reveal(g.src.folder);
    } else if (g.src.kind == SRC_COLL && s_collSection) {
        HTREEITEM item = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)s_collSection);
        while (item) {
            TND *t = tnd_of(item);
            if (t && t->kind == NODE_COLL && t->index == g.src.index) {
                SendMessageW(g.tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)item);
                SendMessageW(g.tree, TVM_ENSUREVISIBLE, 0, (LPARAM)item);
                break;
            }
            item = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)item);
        }
    } else if (g.src.kind == SRC_SMART && s_smartSection) {
        HTREEITEM item = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)s_smartSection);
        while (item) {
            TND *t = tnd_of(item);
            if (t && t->kind == NODE_SMART && t->index == g.src.index) {
                SendMessageW(g.tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)item);
                SendMessageW(g.tree, TVM_ENSUREVISIBLE, 0, (LPARAM)item);
                break;
            }
            item = (HTREEITEM)SendMessageW(g.tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)item);
        }
    } else if (g.src.kind == SRC_LIB && s_libItem) {
        SendMessageW(g.tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)s_libItem);
    } else if (g.src.kind == SRC_TRASH && s_trashItem) {
        SendMessageW(g.tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)s_trashItem);
    }
    g.treeBusy = oldBusy;
}

void tree_refresh(void)
{
    tree_build();
    tree_select_current_source();
}

static void delete_collection_node(int index)
{
    wchar_t msg[300];
    if (index < 0 || index >= coll_count()) return;
    StringCchPrintfW(msg, 300, L"删除收藏集“%s”？照片文件不会被删除。", coll_at(index)->name);
    if (!dlg_confirm(msg, L"删除收藏集")) return;
    if (g.src.kind == SRC_COLL) {
        if (g.src.index == index) g.src.kind = 0;
        else if (g.src.index > index) g.src.index--;
    }
    coll_delete(index);
    db_mark_dirty();
    if (g.src.kind == 0) app_open_folder(g.workspace);
    else tree_refresh();
}

static void delete_smart_node(int index)
{
    wchar_t msg[300];
    if (index < 0 || index >= smart_count()) return;
    StringCchPrintfW(msg, 300, L"删除智能集合“%s”？", smart_at(index)->name);
    if (!dlg_confirm(msg, L"删除智能集合")) return;
    if (g.src.kind == SRC_SMART) {
        if (g.src.index == index) g.src.kind = 0;
        else if (g.src.index > index) g.src.index--;
    }
    smart_delete(index);
    db_mark_dirty();
    if (g.src.kind == 0) app_open_folder(g.workspace);
    else tree_refresh();
}

static void tree_context_menu(HWND hwnd)
{
    POINT pt;
    TVHITTESTINFO ht;
    TND *t;
    HMENU menu;
    int cmd;
    GetCursorPos(&pt);
    ht.pt = pt;
    ScreenToClient(hwnd, &ht.pt);
    memset(&ht, 0, sizeof(ht));
    ht.pt = pt;
    ScreenToClient(hwnd, &ht.pt);
    {
        HTREEITEM hit = (HTREEITEM)SendMessageW(hwnd, TVM_HITTEST, 0, (LPARAM)&ht);
        if (!hit) return;
        t = tnd_of(hit);
        if (!t) return;
        menu = CreatePopupMenu();
        if (t->kind == NODE_COLL || t->kind == NODE_SMART) {
            AppendMenuW(menu, MF_STRING, 1, L"删除");
        } else if (t->kind == NODE_TRASH) {
            AppendMenuW(menu, MF_STRING, 2, L"清空回收站");
        } else if (t->kind == NODE_LIB) {
            AppendMenuW(menu, MF_STRING, 3, L"刷新");
        } else if (t->kind == NODE_SPACE_SECTION) {
            AppendMenuW(menu, MF_STRING, 6, L"新建本地空间…");
        } else if (node_is_folder(t->kind)) {
            if (t->kind == NODE_SPACE) {
                AppendMenuW(menu, MF_STRING, 7, L"重命名本地空间…");
                AppendMenuW(menu, MF_STRING, 8, L"移除本地空间");
                AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            }
            AppendMenuW(menu, MF_STRING, 4, L"在资源管理器中打开");
            AppendMenuW(menu, MF_STRING, 5, L"刷新");
        } else {
            DestroyMenu(menu);
            return;
        }
        SetForegroundWindow(g.hwnd);
        cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g.hwnd, NULL);
        DestroyMenu(menu);
        if (cmd == 1) {
            if (t->kind == NODE_COLL) delete_collection_node(t->index);
            else delete_smart_node(t->index);
        } else if (cmd == 2) {
            app_empty_trash();
        } else if (cmd == 3) {
            app_reload();
        } else if (cmd == 6) {
            app_space_new();
        } else if (cmd == 7 && t->kind == NODE_SPACE) {
            app_space_rename(t->index);
        } else if (cmd == 8 && t->kind == NODE_SPACE) {
            app_space_remove(t->index);
        } else if (cmd == 4) {
            ShellExecuteW(NULL, L"open", t->path, NULL, NULL, SW_SHOWNORMAL);
        } else if (cmd == 5) {
            if (g.src.kind == SRC_FOLDER && _wcsicmp(g.src.folder, t->path) == 0) app_reload();
        }
    }
}

void tree_on_notify(LPARAM lp)
{
    NMHDR *hdr = (NMHDR *)lp;
    if (!hdr || hdr->hwndFrom != g.tree) return;
    if (hdr->code == TVN_SELCHANGEDW) {
        NMTREEVIEWW *nt = (NMTREEVIEWW *)lp;
        TND *t = (TND *)nt->itemNew.lParam;
        Source src;
        memset(&src, 0, sizeof(src));
        if (g.treeBusy || !t) return;
        notes_activate(NOTE_TREE);
        if (node_is_folder(t->kind)) {
            if (!t->path[0]) return;
            src.kind = SRC_FOLDER;
            str_copy(src.folder, PB_MAX_PATH, t->path);
            if (t->kind == NODE_SPACE) {
                const wchar_t *nm = space_name(t->index);
                str_copy(src.label, 160, nm[0] ? nm : L"本地空间");
            } else if (t->kind == NODE_DESKTOP || (g.desktop[0] && _wcsicmp(t->path, g.desktop) == 0)) {
                str_copy(src.label, 160, L"桌面");
            } else {
                str_copy(src.label, 160, path_basename(t->path));
            }
            cfg_set(L"lastFolder", t->path);
        } else if (t->kind == NODE_COLL) {
            Collection *c = coll_at(t->index);
            if (!c) return;
            src.kind = SRC_COLL;
            src.index = t->index;
            str_copy(src.label, 160, c->name);
        } else if (t->kind == NODE_SMART) {
            Smart *s = smart_at(t->index);
            if (!s) return;
            src.kind = SRC_SMART;
            src.index = t->index;
            str_copy(src.label, 160, s->name);
            g.filter = s->filter;
        } else if (t->kind == NODE_LIB) {
            src.kind = SRC_LIB;
            str_copy(src.label, 160, L"项目库");
        } else if (t->kind == NODE_TRASH) {
            src.kind = SRC_TRASH;
            str_copy(src.label, 160, L"回收站");
        } else {
            return;
        }
        app_load_source(src, FALSE);
    } else if (hdr->code == TVN_ITEMEXPANDINGW) {
        NMTREEVIEWW *nt = (NMTREEVIEWW *)lp;
        TND *t = (TND *)nt->itemNew.lParam;
        if (t && node_is_folder(t->kind) && nt->action == TVE_EXPAND) {
            populate_folder(nt->itemNew.hItem, t);
        }
    } else if (hdr->code == NM_RCLICK) {
        tree_context_menu(hdr->hwndFrom);
    }
}

BOOL tree_handle_drop(POINT screenPt, BOOL copy)
{
    HWND hwnd;
    POINT pt;
    TVHITTESTINFO ht;
    HTREEITEM item;
    TND *t;
    const wchar_t **sel = NULL;
    wchar_t **paths = NULL;
    int n = 0, i, done = 0, fail = 0;
    BOOL moved = FALSE;

    hwnd = WindowFromPoint(screenPt);
    if (hwnd != g.tree) return FALSE;
    pt = screenPt;
    ScreenToClient(g.tree, &pt);
    memset(&ht, 0, sizeof(ht));
    ht.pt = pt;
    item = (HTREEITEM)SendMessageW(g.tree, TVM_HITTEST, 0, (LPARAM)&ht);
    t = tnd_of(item);
    if (!t) return FALSE;
    if (t->kind == NODE_COLL) {
        app_add_selection_to_collection(t->index);
        return TRUE;
    }
    if (!node_is_folder(t->kind)) return FALSE;
    if (!t->path[0] || !dir_exists_w(t->path)) return FALSE;

    n = view_get_selected_paths(&sel);
    if (n <= 0) { free((void *)sel); return FALSE; }
    paths = (wchar_t **)xcalloc((size_t)n * sizeof(wchar_t *));
    for (i = 0; i < n; i++) paths[i] = xwcsdup(sel[i]);
    free((void *)sel);
    for (i = 0; i < n; i++) {
        wchar_t dest[PB_MAX_PATH], parent[PB_MAX_PATH];
        BOOL ok;
        str_copy(parent, PB_MAX_PATH, paths[i]);
        path_parent_of(parent);
        if (_wcsicmp(parent, t->path) == 0) continue;
        if (path_is_sub(t->path, paths[i]) && dir_exists_w(paths[i])) { fail++; continue; }
        if (copy) ok = copy_entry_to_dir(paths[i], t->path, dest, PB_MAX_PATH);
        else ok = move_entry_to_dir(paths[i], t->path, dest, PB_MAX_PATH);
        if (ok) {
            if (!copy) { db_rename_path(paths[i], dest); moved = TRUE; }
            done++;
        } else fail++;
    }
    for (i = 0; i < n; i++) free(paths[i]);
    free(paths);
    if (moved) { db_mark_dirty(); app_reload(); }
    if (fail) {
        wchar_t msg[200];
        StringCchPrintfW(msg, 200, L"完成 %d 个，失败 %d 个。", done, fail);
        MessageBoxW(g.hwnd, msg, PB_APPNAME, MB_ICONINFORMATION);
    }
    return TRUE;
}

HWND tree_create(HWND parent)
{
    HWND hwnd = CreateWindowExW(0, WC_TREEVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS |
        TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS,
        0, 0, 10, 10, parent, NULL, g.inst, NULL);
    if (!hwnd) return NULL;
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)g.fontUI, TRUE);
    SendMessageW(hwnd, TVM_SETBKCOLOR, 0, (LPARAM)CLR_PANEL);
    SendMessageW(hwnd, TVM_SETTEXTCOLOR, 0, (LPARAM)CLR_TEXT);
    SendMessageW(hwnd, TVM_SETLINECOLOR, 0, (LPARAM)CLR_BORDER);
    SendMessageW(hwnd, TVM_SETITEMHEIGHT, (WPARAM)MulDiv(24, g.dpi, 96), 0);
    return hwnd;
}
