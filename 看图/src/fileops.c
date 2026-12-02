#include "app.h"

/* ------------------------- 扫描 ------------------------- */

BOOL scan_folder(const wchar_t *dir, FileEntry **outEntries, int *outCount)
{
    wchar_t pattern[PB_MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    FileEntry *arr = NULL;
    int count = 0, cap = 0;
    if (!dir || !dir[0]) return FALSE;
    path_join(pattern, PB_MAX_PATH, dir, L"*");
    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        *outEntries = NULL;
        *outCount = 0;
        return FALSE;
    }
    do {
        FileEntry *e;
        wchar_t ext[64];
        DWORD attr = fd.dwFileAttributes;
        int isDir;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        if (attr & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        isDir = (attr & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
        path_ext_of(fd.cFileName, ext, 64);
        if (!isDir && !is_image_ext(ext) && !is_video_ext(ext)) continue;
        if (count >= cap) {
            cap = cap ? cap * 2 : 64;
            arr = (FileEntry *)xrealloc(arr, (size_t)cap * sizeof(FileEntry));
        }
        e = &arr[count];
        memset(e, 0, sizeof(*e));
        e->name = xwcsdup(fd.cFileName);
        e->path = (wchar_t *)xcalloc((size_t)PB_MAX_PATH * sizeof(wchar_t));
        path_join(e->path, PB_MAX_PATH, dir, fd.cFileName);
        e->ext = xwcsdup(ext);
        e->isDir = isDir;
        e->isVideo = isDir ? 0 : is_video_ext(ext);
        e->size = ((LONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        e->mtime = fd.ftLastWriteTime;
        e->thumbState = 0;
        count++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    *outEntries = arr;
    *outCount = count;
    return TRUE;
}

void free_entries(FileEntry *entries, int count)
{
    int i;
    for (i = 0; i < count; i++) {
        free(entries[i].path);
        free(entries[i].name);
        free(entries[i].ext);
    }
    if (entries) free(entries);
}

/* ------------------------- Shell 传输 ------------------------- */

static BOOL sh_transfer(UINT func, const wchar_t *from, const wchar_t *to)
{
    SHFILEOPSTRUCTW op;
    wchar_t *f, *t;
    int nf = lstrlenW(from), nt = lstrlenW(to);
    BOOL ok;
    f = (wchar_t *)xcalloc((size_t)(nf + 2) * sizeof(wchar_t));
    t = (wchar_t *)xcalloc((size_t)(nt + 2) * sizeof(wchar_t));
    memcpy(f, from, (size_t)nf * sizeof(wchar_t));
    memcpy(t, to, (size_t)nt * sizeof(wchar_t));
    memset(&op, 0, sizeof(op));
    op.wFunc = func;
    op.pFrom = f;
    op.pTo = t;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_NOCONFIRMMKDIR;
    ok = (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) ? TRUE : FALSE;
    free(f);
    free(t);
    return ok;
}

/* ------------------------- 文件操作 ------------------------- */

BOOL make_folder(const wchar_t *parent, const wchar_t *name, wchar_t *out, int cap)
{
    wchar_t path[PB_MAX_PATH];
    if (!parent || !name || !name[0]) return FALSE;
    path_join(path, PB_MAX_PATH, parent, name);
    if (file_exists_w(path) || dir_exists_w(path)) return FALSE;
    if (!CreateDirectoryW(path, NULL)) return FALSE;
    if (out) str_copy(out, cap, path);
    return TRUE;
}

BOOL rename_entry(const wchar_t *path, const wchar_t *newName, wchar_t *out, int cap)
{
    wchar_t dir[PB_MAX_PATH], dest[PB_MAX_PATH];
    if (!path || !newName || !newName[0]) return FALSE;
    str_copy(dir, PB_MAX_PATH, path);
    path_parent_of(dir);
    path_join(dest, PB_MAX_PATH, dir, newName);
    if (file_exists_w(dest) || dir_exists_w(dest)) return FALSE;
    if (!MoveFileExW(path, dest, 0)) return FALSE;
    if (out) str_copy(out, cap, dest);
    return TRUE;
}

BOOL move_entry_to_dir(const wchar_t *path, const wchar_t *dir, wchar_t *out, int cap)
{
    wchar_t dest[PB_MAX_PATH], candidate[PB_MAX_PATH];
    if (!path || !dir || !dir_exists_w(dir)) return FALSE;
    path_join(candidate, PB_MAX_PATH, dir, path_basename(path));
    unique_path(candidate, dest, PB_MAX_PATH);
    if (!sh_transfer(FO_MOVE, path, dest)) {
        if (!MoveFileExW(path, dest, MOVEFILE_COPY_ALLOWED)) return FALSE;
    }
    if (out) str_copy(out, cap, dest);
    return TRUE;
}

BOOL copy_entry_to_dir(const wchar_t *path, const wchar_t *dir, wchar_t *out, int cap)
{
    wchar_t dest[PB_MAX_PATH], candidate[PB_MAX_PATH];
    DWORD attr;
    if (!path || !dir || !dir_exists_w(dir)) return FALSE;
    path_join(candidate, PB_MAX_PATH, dir, path_basename(path));
    unique_path(candidate, dest, PB_MAX_PATH);
    attr = GetFileAttributesW(path);
    if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        if (!CopyFileW(path, dest, TRUE)) return FALSE;
    } else {
        if (!sh_transfer(FO_COPY, path, dest)) return FALSE;
    }
    if (out) str_copy(out, cap, dest);
    return TRUE;
}

BOOL import_path_to_dir(const wchar_t *path, const wchar_t *dir, wchar_t *out, int cap)
{
    return copy_entry_to_dir(path, dir, out, cap);
}

BOOL recycle_entry(const wchar_t *path)
{
    SHFILEOPSTRUCTW op;
    wchar_t *f;
    int n;
    BOOL ok;
    if (!path || !path[0]) return FALSE;
    n = lstrlenW(path);
    f = (wchar_t *)xcalloc((size_t)(n + 2) * sizeof(wchar_t));
    memcpy(f, path, (size_t)n * sizeof(wchar_t));
    memset(&op, 0, sizeof(op));
    op.wFunc = FO_DELETE;
    op.pFrom = f;
    /* FOF_ALLOWUNDO：移入 Windows 回收站，而不是永久删除 */
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    ok = (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) ? TRUE : FALSE;
    free(f);
    if (!ok) app_log(L"移入系统回收站失败: %s", path);
    return ok;
}

BOOL delete_entry(const wchar_t *path)
{
    if (!path) return FALSE;
    return recycle_entry(path);
}

void open_in_explorer(const wchar_t *path)
{
    wchar_t args[PB_MAX_PATH + 32];
    if (!path) return;
    StringCchPrintfW(args, PB_MAX_PATH + 32, L"/select,\"%s\"", path);
    ShellExecuteW(NULL, L"open", L"explorer.exe", args, NULL, SW_SHOWNORMAL);
}

void open_default(const wchar_t *path)
{
    if (path) ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL);
}

BOOL is_workspace_path(const wchar_t *path)
{
    int i, n;
    if (!path || !path[0]) return FALSE;
    n = space_count();
    for (i = 0; i < n; i++) {
        const wchar_t *p = space_path(i);
        if (p[0] && path_is_sub(path, p)) return TRUE;
    }
    return FALSE;
}

int count_selected_files(void)
{
    int i, n = 0;
    for (i = 0; i < g.fileCount; i++) {
        if (g.files[i].selected && !g.files[i].isDir) n++;
    }
    return n;
}

/* ------------------------- 我的空间迁移 ------------------------- */

static int count_files_rec(const wchar_t *dir, int depth)
{
    wchar_t pattern[PB_MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    int total = 0;
    if (depth > 40 || !dir || !dir[0]) return 0;
    path_join(pattern, PB_MAX_PATH, dir, L"*");
    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        wchar_t full[PB_MAX_PATH];
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        path_join(full, PB_MAX_PATH, dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            total += count_files_rec(full, depth + 1);
        } else {
            total++;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return total;
}

int count_files_recursive(const wchar_t *dir)
{
    return count_files_rec(dir, 0);
}

static void move_merge_rec(const wchar_t *src, const wchar_t *dst,
                           int *moved, int *failed, int depth)
{
    wchar_t pattern[PB_MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    if (depth > 40) { (*failed)++; return; }
    ensure_dir_w(dst);
    path_join(pattern, PB_MAX_PATH, src, L"*");
    h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        wchar_t srcPath[PB_MAX_PATH], dstPath[PB_MAX_PATH];
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        path_join(srcPath, PB_MAX_PATH, src, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) { (*failed)++; continue; }
            path_join(dstPath, PB_MAX_PATH, dst, fd.cFileName);
            if (file_exists_w(dstPath)) { (*failed)++; continue; }
            if (!dir_exists_w(dstPath)) {
                if (!CreateDirectoryW(dstPath, NULL)) { (*failed)++; continue; }
            }
            move_merge_rec(srcPath, dstPath, moved, failed, depth + 1);
            if (PathIsDirectoryEmptyW(srcPath)) RemoveDirectoryW(srcPath);
        } else {
            path_join(dstPath, PB_MAX_PATH, dst, fd.cFileName);
            if (file_exists_w(dstPath) || dir_exists_w(dstPath)) {
                wchar_t unique[PB_MAX_PATH];
                unique_path(dstPath, unique, PB_MAX_PATH);
                str_copy(dstPath, PB_MAX_PATH, unique);
            }
            if (MoveFileExW(srcPath, dstPath, MOVEFILE_COPY_ALLOWED)) {
                db_rename_path_fast(srcPath, dstPath);
                (*moved)++;
            } else {
                (*failed)++;
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void move_workspace_contents(const wchar_t *src, const wchar_t *dst, int *moved, int *failed)
{
    int m = 0, f = 0;
    if (moved) *moved = 0;
    if (failed) *failed = 0;
    if (!src || !dst || !src[0] || !dst[0]) return;
    if (path_is_sub(dst, src)) return;
    if (!dir_exists_w(src)) return;
    ensure_dir_w(dst);
    move_merge_rec(src, dst, &m, &f, 0);
    if (m > 0) {
        db_rebuild_index();
        db_mark_dirty();
    }
    if (moved) *moved = m;
    if (failed) *failed = f;
}

void delete_workspace_contents(const wchar_t *src, int *deleted, int *failed)
{
    wchar_t pattern[PB_MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    wchar_t **paths = NULL;
    int count = 0, cap = 0, i, d = 0, f = 0;
    if (deleted) *deleted = 0;
    if (failed) *failed = 0;
    if (!src || !src[0]) return;
    path_join(pattern, PB_MAX_PATH, src, L"*");
    h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            wchar_t full[PB_MAX_PATH];
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            if (count >= cap) {
                cap = cap ? cap * 2 : 16;
                paths = (wchar_t **)xrealloc(paths, (size_t)cap * sizeof(wchar_t *));
            }
            path_join(full, PB_MAX_PATH, src, fd.cFileName);
            paths[count++] = xwcsdup(full);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    for (i = 0; i < count; i++) {
        if (delete_entry(paths[i])) d++;
        else f++;
        free(paths[i]);
    }
    if (paths) free(paths);
    if (d > 0) db_mark_dirty();
    if (deleted) *deleted = d;
    if (failed) *failed = f;
}

/* ------------------------- 目录监听 ------------------------- */

static HANDLE s_watchStop = NULL;
static HANDLE s_watchThread = NULL;
static wchar_t s_watchDir[PB_MAX_PATH];

static DWORD WINAPI watch_thread(LPVOID param)
{
    HANDLE hDir;
    OVERLAPPED ov;
    BYTE *buffer;
    DWORD bytes;
    HANDLE events[2];
    (void)param;
    hDir = CreateFileW(s_watchDir, FILE_LIST_DIRECTORY,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    if (hDir == INVALID_HANDLE_VALUE) return 0;
    buffer = (BYTE *)xmalloc(65536);
    memset(&ov, 0, sizeof(ov));
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    events[0] = s_watchStop;
    events[1] = ov.hEvent;
    for (;;) {
        BOOL ok = ReadDirectoryChangesW(hDir, buffer, 65536, FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
            FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
            NULL, &ov, NULL);
        if (!ok) break;
        if (WaitForMultipleObjects(2, events, FALSE, INFINITE) == WAIT_OBJECT_0) {
            CancelIo(hDir);
            break;
        }
        if (!GetOverlappedResult(hDir, &ov, &bytes, FALSE)) break;
        ResetEvent(ov.hEvent);
        if (bytes > 0 && g.hwnd) PostMessageW(g.hwnd, WM_APP_DIRCHANGED, 0, 0);
    }
    CloseHandle(ov.hEvent);
    free(buffer);
    CloseHandle(hDir);
    return 0;
}

void watch_stop(void)
{
    if (s_watchThread) {
        if (s_watchStop) SetEvent(s_watchStop);
        WaitForSingleObject(s_watchThread, 800);
        CloseHandle(s_watchThread);
        s_watchThread = NULL;
    }
    if (s_watchStop) { CloseHandle(s_watchStop); s_watchStop = NULL; }
}

void watch_start(const wchar_t *dir)
{
    watch_stop();
    if (!dir || !dir[0] || !dir_exists_w(dir)) return;
    str_copy(s_watchDir, PB_MAX_PATH, dir);
    s_watchStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_watchThread = CreateThread(NULL, 0, watch_thread, NULL, 0, NULL);
}
