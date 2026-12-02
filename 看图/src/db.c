#include "app.h"

#define DB_HEADER "PBDB1"

static Meta **s_metas = NULL;
static int s_metaCount = 0;
static int s_metaCap = 0;
static int *s_buckets = NULL;
static int s_bucketCap = 0;
static int s_dirty = 0;

static Collection *s_colls = NULL;
static int s_collCount = 0;
static int s_collCap = 0;

static Smart *s_smarts = NULL;
static int s_smartCount = 0;
static int s_smartCap = 0;

static TrashItem *s_trash = NULL;
static int s_trashCount = 0;
static int s_trashCap = 0;

typedef struct { wchar_t *key; wchar_t *val; } CfgItem;
#define CFG_MAX 256
static CfgItem s_cfg[CFG_MAX];
static int s_cfgCount = 0;

/* ------------------------ UTF-8 ------------------------ */

static wchar_t *utf8_to_w(const char *s)
{
    int n;
    wchar_t *out;
    if (!s) return xwcsdup(L"");
    n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return xwcsdup(L"");
    out = (wchar_t *)xmalloc((size_t)n * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out, n);
    return out;
}

static char *w_to_utf8(const wchar_t *s)
{
    int n;
    char *out;
    if (!s) return _strdup("");
    n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return _strdup("");
    out = (char *)xmalloc((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out, n, NULL, NULL);
    return out;
}

static char *escape_dup(const wchar_t *s)
{
    char *raw = w_to_utf8(s ? s : L"");
    size_t n = strlen(raw);
    char *out = (char *)xmalloc(n * 2 + 1);
    size_t i, j = 0;
    for (i = 0; i < n; i++) {
        char c = raw[i];
        if (c == '\\') { out[j++] = '\\'; out[j++] = '\\'; }
        else if (c == '\t') { out[j++] = '\\'; out[j++] = 't'; }
        else if (c == '\n') { out[j++] = '\\'; out[j++] = 'n'; }
        else if (c == '\r') { out[j++] = '\\'; out[j++] = 'r'; }
        else out[j++] = c;
    }
    out[j] = 0;
    free(raw);
    return out;
}

static void unescape_inplace(char *s)
{
    char *r = s, *w = s;
    while (*r) {
        if (*r == '\\' && r[1]) {
            r++;
            if (*r == 't') *w++ = '\t';
            else if (*r == 'n') *w++ = '\n';
            else if (*r == 'r') *w++ = '\r';
            else *w++ = *r;
            r++;
        } else {
            *w++ = *r++;
        }
    }
    *w = 0;
}

static wchar_t *field_w(char *s)
{
    unescape_inplace(s);
    return utf8_to_w(s);
}

/* ------------------------ 哈希表 ------------------------ */

static void hash_rebuild(int newCap)
{
    int i, *nb;
    if (newCap < 64) newCap = 64;
    nb = (int *)xcalloc((size_t)newCap * sizeof(int));
    for (i = 0; i < s_metaCount; i++) {
        unsigned __int64 h = hash_path(s_metas[i]->path);
        int pos = (int)(h & (unsigned __int64)(newCap - 1));
        while (nb[pos]) pos = (pos + 1) & (newCap - 1);
        nb[pos] = i + 1;
    }
    if (s_buckets) free(s_buckets);
    s_buckets = nb;
    s_bucketCap = newCap;
}

static int meta_index(const wchar_t *path)
{
    unsigned __int64 h;
    int pos;
    if (!s_buckets || !path) return -1;
    h = hash_path(path);
    pos = (int)(h & (unsigned __int64)(s_bucketCap - 1));
    while (s_buckets[pos]) {
        int idx = s_buckets[pos] - 1;
        if (_wcsicmp(s_metas[idx]->path, path) == 0) return idx;
        pos = (pos + 1) & (s_bucketCap - 1);
    }
    return -1;
}

static void meta_append(Meta *m)
{
    if (s_metaCount >= s_metaCap) {
        s_metaCap = s_metaCap ? s_metaCap * 2 : 128;
        s_metas = (Meta **)xrealloc(s_metas, (size_t)s_metaCap * sizeof(Meta *));
    }
    s_metas[s_metaCount++] = m;
    if (!s_buckets) hash_rebuild(1024);
    if (s_metaCount * 10 > s_bucketCap * 7) hash_rebuild(s_bucketCap * 2);
    else {
        unsigned __int64 h = hash_path(m->path);
        int pos = (int)(h & (unsigned __int64)(s_bucketCap - 1));
        while (s_buckets[pos]) pos = (pos + 1) & (s_bucketCap - 1);
        s_buckets[pos] = s_metaCount;
    }
}

static Meta *meta_new(const wchar_t *path)
{
    Meta *m = (Meta *)xcalloc(sizeof(Meta));
    m->path = xwcsdup(path ? path : L"");
    m->keywords = xwcsdup(L"");
    m->author = xwcsdup(L"");
    m->copyright = xwcsdup(L"");
    m->note = xwcsdup(L"");
    return m;
}

static void meta_free(Meta *m)
{
    if (!m) return;
    free(m->path);
    free(m->keywords);
    free(m->author);
    free(m->copyright);
    free(m->note);
    free(m);
}

Meta *db_get(const wchar_t *path)
{
    int idx;
    if (!path) return NULL;
    idx = meta_index(path);
    return idx >= 0 ? s_metas[idx] : NULL;
}

Meta *db_get_or_create(const wchar_t *path)
{
    Meta *m;
    int idx;
    if (!path || !path[0]) return NULL;
    idx = meta_index(path);
    if (idx >= 0) return s_metas[idx];
    m = meta_new(path);
    meta_append(m);
    s_dirty = 1;
    return m;
}

int db_meta_count(void) { return s_metaCount; }
Meta *db_meta_at(int i) { return (i >= 0 && i < s_metaCount) ? s_metas[i] : NULL; }

static void db_rename_path_impl(const wchar_t *oldPath, const wchar_t *newPath, BOOL rebuild)
{
    int i, n;
    Meta *m;
    if (!oldPath || !newPath) return;
    for (i = 0; i < s_metaCount; i++) {
        m = s_metas[i];
        if (_wcsicmp(m->path, oldPath) == 0) {
            free(m->path);
            m->path = xwcsdup(newPath);
            s_dirty = 1;
        } else if (path_is_sub(m->path, oldPath)) {
            wchar_t buf[PB_MAX_PATH];
            n = lstrlenW(oldPath);
            StringCchPrintfW(buf, PB_MAX_PATH, L"%s%s", newPath, m->path + n);
            free(m->path);
            m->path = xwcsdup(buf);
            s_dirty = 1;
        }
    }
    if (rebuild && s_metaCount) hash_rebuild(s_bucketCap);
    for (i = 0; i < s_collCount; i++) {
        int j;
        for (j = 0; j < s_colls[i].count; j++) {
            wchar_t *p = s_colls[i].paths[j];
            if (_wcsicmp(p, oldPath) == 0) {
                free(p);
                s_colls[i].paths[j] = xwcsdup(newPath);
                s_dirty = 1;
            } else if (path_is_sub(p, oldPath)) {
                wchar_t buf[PB_MAX_PATH];
                n = lstrlenW(oldPath);
                StringCchPrintfW(buf, PB_MAX_PATH, L"%s%s", newPath, p + n);
                free(p);
                s_colls[i].paths[j] = xwcsdup(buf);
                s_dirty = 1;
            }
        }
    }
}

void db_rename_path(const wchar_t *oldPath, const wchar_t *newPath)
{
    db_rename_path_impl(oldPath, newPath, TRUE);
}

void db_rename_path_fast(const wchar_t *oldPath, const wchar_t *newPath)
{
    db_rename_path_impl(oldPath, newPath, FALSE);
}

void db_rebuild_index(void)
{
    if (s_metaCount) hash_rebuild(s_bucketCap);
}

void db_remove_path_record(const wchar_t *path)
{
    (void)path;
}

int meta_has_keyword(const Meta *m, const wchar_t *kw)
{
    wchar_t tok[160], *p, *q;
    int n;
    if (!m || !kw || !kw[0]) return 0;
    p = m->keywords;
    while (p && *p) {
        while (*p == L';' || *p == L' ' || *p == L',') p++;
        q = p;
        while (*q && *q != L';' && *q != L',') q++;
        n = (int)(q - p);
        while (n > 0 && (p[n - 1] == L' ')) n--;
        if (n > 0 && n < 160) {
            memcpy(tok, p, (size_t)n * sizeof(wchar_t));
            tok[n] = 0;
            if (_wcsicmp(tok, kw) == 0) return 1;
            {
                int kl = lstrlenW(kw);
                if (_wcsnicmp(tok, kw, kl) == 0 && tok[kl] == L'/') return 1;
            }
        }
        p = q;
    }
    return 0;
}

void meta_set_keywords(Meta *m, const wchar_t *kw)
{
    wchar_t buf[2048];
    if (!m) return;
    str_copy(buf, 2048, kw ? kw : L"");
    meta_normalize_keywords(buf);
    free(m->keywords);
    m->keywords = xwcsdup(buf);
    s_dirty = 1;
}

void meta_append_keyword(Meta *m, const wchar_t *kw)
{
    wchar_t buf[2048];
    if (!m || !kw || !kw[0] || meta_has_keyword(m, kw)) return;
    str_copy(buf, 2048, m->keywords);
    if (buf[0]) str_append(buf, 2048, L"; ");
    str_append(buf, 2048, kw);
    meta_normalize_keywords(buf);
    free(m->keywords);
    m->keywords = xwcsdup(buf);
    s_dirty = 1;
}

void meta_normalize_keywords(wchar_t *kw)
{
    wchar_t *p;
    int n;
    for (p = kw; *p; p++) {
        if (*p == L',' || *p == L'，' || *p == L'、') *p = L';';
    }
    while (*kw == L';' || *kw == L' ') memmove(kw, kw + 1, wcslen(kw) * sizeof(wchar_t));
    n = lstrlenW(kw);
    while (n > 0 && (kw[n - 1] == L';' || kw[n - 1] == L' ' || kw[n - 1] == L'\t')) {
        kw[--n] = 0;
    }
}

/* ------------------------ 集合 ------------------------ */

int coll_count(void) { return s_collCount; }
Collection *coll_at(int i) { return (i >= 0 && i < s_collCount) ? &s_colls[i] : NULL; }

int coll_find(const wchar_t *name)
{
    int i;
    for (i = 0; i < s_collCount; i++) if (_wcsicmp(s_colls[i].name, name) == 0) return i;
    return -1;
}

int coll_create(const wchar_t *name)
{
    Collection *c;
    int i;
    if (!name || !name[0]) return -1;
    i = coll_find(name);
    if (i >= 0) return i;
    if (s_collCount >= s_collCap) {
        s_collCap = s_collCap ? s_collCap * 2 : 8;
        s_colls = (Collection *)xrealloc(s_colls, (size_t)s_collCap * sizeof(Collection));
    }
    c = &s_colls[s_collCount];
    memset(c, 0, sizeof(*c));
    c->name = xwcsdup(name);
    c->cap = 8;
    c->paths = (wchar_t **)xcalloc((size_t)c->cap * sizeof(wchar_t *));
    s_dirty = 1;
    return s_collCount++;
}

void coll_add_path(int idx, const wchar_t *path)
{
    Collection *c = coll_at(idx);
    int i;
    if (!c || !path) return;
    for (i = 0; i < c->count; i++) if (_wcsicmp(c->paths[i], path) == 0) return;
    if (c->count >= c->cap) {
        c->cap *= 2;
        c->paths = (wchar_t **)xrealloc(c->paths, (size_t)c->cap * sizeof(wchar_t *));
    }
    c->paths[c->count++] = xwcsdup(path);
    s_dirty = 1;
}

void coll_remove_path(int idx, const wchar_t *path)
{
    Collection *c = coll_at(idx);
    int i;
    if (!c || !path) return;
    for (i = 0; i < c->count; i++) {
        if (_wcsicmp(c->paths[i], path) == 0) {
            free(c->paths[i]);
            memmove(c->paths + i, c->paths + i + 1, (size_t)(c->count - i - 1) * sizeof(wchar_t *));
            c->count--;
            s_dirty = 1;
            return;
        }
    }
}

void coll_delete(int idx)
{
    Collection *c = coll_at(idx);
    int i;
    if (!c) return;
    for (i = 0; i < c->count; i++) free(c->paths[i]);
    free(c->paths);
    free(c->name);
    memmove(s_colls + idx, s_colls + idx + 1, (size_t)(s_collCount - idx - 1) * sizeof(Collection));
    s_collCount--;
    s_dirty = 1;
}

/* ------------------------ 智能集合 ------------------------ */

int smart_count(void) { return s_smartCount; }
Smart *smart_at(int i) { return (i >= 0 && i < s_smartCount) ? &s_smarts[i] : NULL; }

int smart_add(const wchar_t *name, const Filter *f)
{
    Smart *s;
    if (!name || !name[0] || !f) return -1;
    if (s_smartCount >= s_smartCap) {
        s_smartCap = s_smartCap ? s_smartCap * 2 : 8;
        s_smarts = (Smart *)xrealloc(s_smarts, (size_t)s_smartCap * sizeof(Smart));
    }
    s = &s_smarts[s_smartCount];
    memset(s, 0, sizeof(*s));
    s->name = xwcsdup(name);
    s->filter = *f;
    s_dirty = 1;
    return s_smartCount++;
}

void smart_delete(int idx)
{
    if (idx < 0 || idx >= s_smartCount) return;
    free(s_smarts[idx].name);
    memmove(s_smarts + idx, s_smarts + idx + 1, (size_t)(s_smartCount - idx - 1) * sizeof(Smart));
    s_smartCount--;
    s_dirty = 1;
}

/* ------------------------ 回收站 ------------------------ */

int trash_count(void) { return s_trashCount; }
TrashItem *trash_at(int i) { return (i >= 0 && i < s_trashCount) ? &s_trash[i] : NULL; }

static BOOL sh_move(const wchar_t *from, const wchar_t *to)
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
    op.wFunc = FO_MOVE;
    op.pFrom = f;
    op.pTo = t;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT | FOF_NOCONFIRMMKDIR;
    ok = (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) ? TRUE : FALSE;
    free(f);
    free(t);
    return ok;
}

static BOOL sh_delete(const wchar_t *path)
{
    SHFILEOPSTRUCTW op;
    wchar_t *f;
    int n = lstrlenW(path);
    BOOL ok;
    f = (wchar_t *)xcalloc((size_t)(n + 2) * sizeof(wchar_t));
    memcpy(f, path, (size_t)n * sizeof(wchar_t));
    memset(&op, 0, sizeof(op));
    op.wFunc = FO_DELETE;
    op.pFrom = f;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
    ok = (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) ? TRUE : FALSE;
    free(f);
    return ok;
}

BOOL trash_move_to(const wchar_t *path, int *outIndex)
{
    wchar_t name[600], dest[PB_MAX_PATH];
    static unsigned long counter = 0;
    DWORD attr;
    TrashItem *t;
    if (outIndex) *outIndex = -1;
    if (!path || !file_exists_w(path) && !dir_exists_w(path)) return FALSE;
    if (!ensure_dir_w(g.trashDir)) return FALSE;
    attr = GetFileAttributesW(path);
    StringCchPrintfW(name, 600, L"%08lX_%08lX_%s", (unsigned long)GetTickCount(), ++counter, path_basename(path));
    path_join(dest, PB_MAX_PATH, g.trashDir, name);
    if (file_exists_w(dest) || dir_exists_w(dest)) {
        wchar_t unique[PB_MAX_PATH];
        unique_path(dest, unique, PB_MAX_PATH);
        str_copy(dest, PB_MAX_PATH, unique);
    }
    if (!sh_move(path, dest)) {
        if (!MoveFileExW(path, dest, MOVEFILE_COPY_ALLOWED)) {
            app_log(L"移入回收站失败: %s", path);
            return FALSE;
        }
    }
    if (s_trashCount >= s_trashCap) {
        s_trashCap = s_trashCap ? s_trashCap * 2 : 16;
        s_trash = (TrashItem *)xrealloc(s_trash, (size_t)s_trashCap * sizeof(TrashItem));
    }
    t = &s_trash[s_trashCount];
    memset(t, 0, sizeof(*t));
    t->origPath = xwcsdup(path);
    t->trashPath = xwcsdup(dest);
    GetSystemTimeAsFileTime(&t->time);
    t->isDir = (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) ? 1 : 0;
    if (outIndex) *outIndex = s_trashCount;
    s_trashCount++;
    s_dirty = 1;
    return TRUE;
}

void trash_remove_record(int i)
{
    if (i < 0 || i >= s_trashCount) return;
    free(s_trash[i].origPath);
    free(s_trash[i].trashPath);
    memmove(s_trash + i, s_trash + i + 1, (size_t)(s_trashCount - i - 1) * sizeof(TrashItem));
    s_trashCount--;
    s_dirty = 1;
}

BOOL trash_restore(int i, wchar_t *outPath, int cap)
{
    TrashItem *t = trash_at(i);
    wchar_t dest[PB_MAX_PATH];
    if (!t) return FALSE;
    str_copy(dest, PB_MAX_PATH, t->origPath);
    if (file_exists_w(dest) || dir_exists_w(dest)) unique_path(t->origPath, dest, PB_MAX_PATH);
    if (!ensure_parent_dir(dest)) return FALSE;
    if (!sh_move(t->trashPath, dest)) {
        if (!MoveFileExW(t->trashPath, dest, MOVEFILE_COPY_ALLOWED)) {
            app_log(L"恢复失败: %s", t->trashPath);
            return FALSE;
        }
    }
    if (outPath) str_copy(outPath, cap, dest);
    trash_remove_record(i);
    return TRUE;
}

BOOL trash_delete_permanent(int i)
{
    TrashItem *t = trash_at(i);
    if (!t) return FALSE;
    if (!sh_delete(t->trashPath)) {
        app_log(L"永久删除失败: %s", t->trashPath);
        return FALSE;
    }
    trash_remove_record(i);
    return TRUE;
}

void trash_empty_all(void)
{
    while (s_trashCount > 0) {
        if (!trash_delete_permanent(0)) break;
    }
}

/* 旧版本使用软件内回收站；现在改为系统回收站，启动时把旧项目恢复到原位置后移入 Windows 回收站 */
int trash_migrate_to_windows(void)
{
    int moved = 0, guard = 0;
    while (s_trashCount > 0 && guard++ < 4096) {
        TrashItem *t = trash_at(0);
        wchar_t restored[PB_MAX_PATH];
        if (!t) break;
        if (!file_exists_w(t->trashPath) && !dir_exists_w(t->trashPath)) {
            trash_remove_record(0);
            continue;
        }
        if (!trash_restore(0, restored, PB_MAX_PATH)) {
            /* 原位置不可用时至少把旧回收站里的文件移入 Windows 回收站，避免丢失 */
            if (recycle_entry(t->trashPath)) {
                trash_remove_record(0);
                moved++;
                continue;
            }
            app_log(L"迁移旧回收站项目失败: %s", t->trashPath);
            break;
        }
        if (!recycle_entry(restored))
            app_log(L"已恢复到原位置，但移入系统回收站失败: %s", restored);
        moved++;
    }
    return moved;
}

/* ------------------------ 配置 ------------------------ */

const wchar_t *cfg_get(const wchar_t *key, const wchar_t *def)
{
    int i;
    for (i = 0; i < s_cfgCount; i++) {
        if (_wcsicmp(s_cfg[i].key, key) == 0) return s_cfg[i].val;
    }
    return def;
}

void cfg_set(const wchar_t *key, const wchar_t *val)
{
    int i;
    for (i = 0; i < s_cfgCount; i++) {
        if (_wcsicmp(s_cfg[i].key, key) == 0) {
            free(s_cfg[i].val);
            s_cfg[i].val = xwcsdup(val ? val : L"");
            return;
        }
    }
    if (s_cfgCount < CFG_MAX) {
        s_cfg[s_cfgCount].key = xwcsdup(key);
        s_cfg[s_cfgCount].val = xwcsdup(val ? val : L"");
        s_cfgCount++;
    }
}

/* ------------------------ 文件读写 ------------------------ */

static char *read_whole(const wchar_t *path, DWORD *outLen)
{
    FILE *f;
    long sz;
    char *buf;
    if (outLen) *outLen = 0;
    f = _wfopen(path, L"rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    buf = (char *)xmalloc((size_t)sz + 1);
    if (sz > 0) fread(buf, 1, (size_t)sz, f);
    buf[sz] = 0;
    fclose(f);
    if (outLen) *outLen = (DWORD)sz;
    return buf;
}

static BOOL write_whole_atomic(const wchar_t *path, const char *data, size_t len)
{
    wchar_t tmp[PB_MAX_PATH];
    FILE *f;
    StringCchPrintfW(tmp, PB_MAX_PATH, L"%s.tmp", path);
    f = _wfopen(tmp, L"wb");
    if (!f) return FALSE;
    if (len && fwrite(data, 1, len, f) != len) { fclose(f); _wremove(tmp); return FALSE; }
    fclose(f);
    if (!MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        _wremove(tmp);
        return FALSE;
    }
    return TRUE;
}

static int split_tabs(char *line, char **fields, int max)
{
    int n = 0;
    char *p = line;
    while (n < max) {
        fields[n++] = p;
        p = strchr(p, '\t');
        if (!p) break;
        *p++ = 0;
    }
    return n;
}

static void parse_db(const char *buf, DWORD len)
{
    char *copy = (char *)xmalloc((size_t)len + 1);
    char *line, *next;
    Collection *lastColl = NULL;
    memcpy(copy, buf, len);
    copy[len] = 0;
    if (strncmp(copy, DB_HEADER, strlen(DB_HEADER)) == 0) {
        line = strchr(copy, '\n');
        if (line) line++;
    } else line = copy;
    while (line && *line) {
        char *fields[16];
        int n;
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (line[0] && line[strlen(line) - 1] == '\r') line[strlen(line) - 1] = 0;
        n = split_tabs(line, fields, 16);
        if (n >= 2) {
            switch (fields[0][0]) {
            case 'F':
                if (n >= 9) {
                    Meta *m = meta_new(field_w(fields[8]));
                    m->rating = atoi(fields[1]);
                    m->color = atoi(fields[2]);
                    m->flag = atoi(fields[3]);
                    free(m->keywords); m->keywords = field_w(fields[4]);
                    free(m->author); m->author = field_w(fields[5]);
                    free(m->copyright); m->copyright = field_w(fields[6]);
                    free(m->note); m->note = field_w(fields[7]);
                    m->rating = clamp_int(m->rating, 0, 5);
                    m->color = clamp_int(m->color, 0, 5);
                    m->flag = clamp_int(m->flag, 0, 2);
                    meta_append(m);
                }
                break;
            case 'C':
                coll_create(field_w(fields[1]));
                lastColl = coll_count() ? coll_at(coll_count() - 1) : NULL;
                break;
            case 'I':
                if (lastColl) coll_add_path((int)(lastColl - s_colls), field_w(fields[1]));
                break;
            case 'S':
                if (n >= 9) {
                    Filter f;
                    Smart *s;
                    int idx;
                    memset(&f, 0, sizeof(f));
                    f.starMask = (unsigned)strtoul(fields[2], NULL, 10);
                    f.colorMask = (unsigned)strtoul(fields[3], NULL, 10);
                    f.flagMask = (unsigned)strtoul(fields[4], NULL, 10);
                    f.type = atoi(fields[5]);
                    f.date = atoi(fields[6]);
                    str_copy(f.keyword, 160, field_w(fields[7]));
                    str_copy(f.search, 256, field_w(fields[8]));
                    idx = smart_add(field_w(fields[1]), &f);
                    if (idx >= 0) { s = smart_at(idx); s->filter = f; }
                }
                break;
            case 'T':
                if (n >= 5) {
                    TrashItem *t;
                    ULARGE_INTEGER uli;
                    if (s_trashCount >= s_trashCap) {
                        s_trashCap = s_trashCap ? s_trashCap * 2 : 16;
                        s_trash = (TrashItem *)xrealloc(s_trash, (size_t)s_trashCap * sizeof(TrashItem));
                    }
                    t = &s_trash[s_trashCount];
                    memset(t, 0, sizeof(*t));
                    t->origPath = field_w(fields[1]);
                    t->trashPath = field_w(fields[2]);
                    uli.QuadPart = _strtoui64(fields[3], NULL, 10);
                    t->time.dwLowDateTime = uli.LowPart;
                    t->time.dwHighDateTime = uli.HighPart;
                    t->isDir = atoi(fields[4]);
                    s_trashCount++;
                }
                break;
            }
        }
        line = next;
    }
    free(copy);
}

static void load_db(void)
{
    DWORD len = 0;
    char *buf = read_whole(g.dbPath, &len);
    if (!buf) return;
    parse_db(buf, len);
    free(buf);
}

static void save_db(void)
{
    FILE *f;
    wchar_t tmp[PB_MAX_PATH];
    int i, j;
    if (!g.dbPath[0]) return;
    StringCchPrintfW(tmp, PB_MAX_PATH, L"%s.tmp", g.dbPath);
    f = _wfopen(tmp, L"wb");
    if (!f) { app_log(L"无法写入数据库: %s", tmp); return; }
    fprintf(f, DB_HEADER "\n");
    for (i = 0; i < s_metaCount; i++) {
        Meta *m = s_metas[i];
        char *p = escape_dup(m->path);
        char *kw = escape_dup(m->keywords);
        char *au = escape_dup(m->author);
        char *cp = escape_dup(m->copyright);
        char *nt = escape_dup(m->note);
        fprintf(f, "F\t%d\t%d\t%d\t%s\t%s\t%s\t%s\t%s\n",
                m->rating, m->color, m->flag, kw, au, cp, nt, p);
        free(p); free(kw); free(au); free(cp); free(nt);
    }
    for (i = 0; i < s_collCount; i++) {
        char *name = escape_dup(s_colls[i].name);
        fprintf(f, "C\t%s\n", name);
        free(name);
        for (j = 0; j < s_colls[i].count; j++) {
            char *p = escape_dup(s_colls[i].paths[j]);
            fprintf(f, "I\t%s\n", p);
            free(p);
        }
    }
    for (i = 0; i < s_smartCount; i++) {
        char *name = escape_dup(s_smarts[i].name);
        char *kw = escape_dup(s_smarts[i].filter.keyword);
        char *se = escape_dup(s_smarts[i].filter.search);
        fprintf(f, "S\t%s\t%u\t%u\t%u\t%d\t%d\t%s\t%s\n", name,
                s_smarts[i].filter.starMask, s_smarts[i].filter.colorMask,
                s_smarts[i].filter.flagMask, s_smarts[i].filter.type,
                s_smarts[i].filter.date, kw, se);
        free(name); free(kw); free(se);
    }
    for (i = 0; i < s_trashCount; i++) {
        char *o = escape_dup(s_trash[i].origPath);
        char *t = escape_dup(s_trash[i].trashPath);
        ULARGE_INTEGER uli;
        uli.LowPart = s_trash[i].time.dwLowDateTime;
        uli.HighPart = s_trash[i].time.dwHighDateTime;
        fprintf(f, "T\t%s\t%s\t%llu\t%d\n", o, t, uli.QuadPart, s_trash[i].isDir);
        free(o); free(t);
    }
    fclose(f);
    if (!MoveFileExW(tmp, g.dbPath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        _wremove(tmp);
        app_log(L"数据库替换失败");
    }
    s_dirty = 0;
}

void db_mark_dirty(void)
{
    s_dirty = 1;
    if (g.hwnd) SetTimer(g.hwnd, TIMER_DB_SAVE, 1000, NULL);
}

void db_save_now(void)
{
    if (g.hwnd) KillTimer(g.hwnd, TIMER_DB_SAVE);
    if (s_dirty) save_db();
}

void db_init(void)
{
    int i;
    s_metas = NULL; s_metaCount = 0; s_metaCap = 0;
    s_buckets = NULL; s_bucketCap = 0;
    s_colls = NULL; s_collCount = 0; s_collCap = 0;
    s_smarts = NULL; s_smartCount = 0; s_smartCap = 0;
    s_trash = NULL; s_trashCount = 0; s_trashCap = 0;
    s_dirty = 0;
    ensure_dir_w(g.appData);
    if (g.dbPath[0]) load_db();
    if (!s_buckets) hash_rebuild(1024);
    for (i = 0; i < s_trashCount;) {
        if (!file_exists_w(s_trash[i].trashPath) && !dir_exists_w(s_trash[i].trashPath)) {
            trash_remove_record(i);
        } else {
            i++;
        }
    }
}

void db_shutdown(void)
{
    int i, j;
    if (s_dirty) save_db();
    if (s_buckets) free(s_buckets);
    s_buckets = NULL;
    for (i = 0; i < s_metaCount; i++) meta_free(s_metas[i]);
    if (s_metas) free(s_metas);
    s_metas = NULL; s_metaCount = s_metaCap = 0;
    for (i = 0; i < s_collCount; i++) {
        for (j = 0; j < s_colls[i].count; j++) free(s_colls[i].paths[j]);
        free(s_colls[i].paths);
        free(s_colls[i].name);
    }
    if (s_colls) free(s_colls);
    s_colls = NULL; s_collCount = s_collCap = 0;
    for (i = 0; i < s_smartCount; i++) free(s_smarts[i].name);
    if (s_smarts) free(s_smarts);
    s_smarts = NULL; s_smartCount = s_smartCap = 0;
    for (i = 0; i < s_trashCount; i++) { free(s_trash[i].origPath); free(s_trash[i].trashPath); }
    if (s_trash) free(s_trash);
    s_trash = NULL; s_trashCount = s_trashCap = 0;
}

/* ------------------------ 配置存取 ------------------------ */

void cfg_load(void)
{
    DWORD len = 0;
    char *buf = read_whole(g.settingsPath, &len);
    char *line, *next;
    int i;
    for (i = 0; i < s_cfgCount; i++) { free(s_cfg[i].key); free(s_cfg[i].val); }
    s_cfgCount = 0;
    if (!buf) return;
    line = buf;
    while (line && *line) {
        char *tab;
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (line[0] && line[strlen(line) - 1] == '\r') line[strlen(line) - 1] = 0;
        tab = strchr(line, '\t');
        if (tab && s_cfgCount < CFG_MAX) {
            wchar_t *key;
            wchar_t *val;
            int j, found = 0;
            *tab++ = 0;
            unescape_inplace(line);
            unescape_inplace(tab);
            key = utf8_to_w(line);
            val = utf8_to_w(tab);
            if (key[0] == 0xFEFF) memmove(key, key + 1, wcslen(key) * sizeof(wchar_t));
            for (j = 0; j < s_cfgCount; j++) {
                if (_wcsicmp(s_cfg[j].key, key) == 0) {
                    free(s_cfg[j].val);
                    s_cfg[j].val = val;
                    free(key);
                    found = 1;
                    break;
                }
            }
            if (!found) {
                s_cfg[s_cfgCount].key = key;
                s_cfg[s_cfgCount].val = val;
                s_cfgCount++;
            }
        }
        line = next;
    }
    free(buf);
}

void cfg_save(void)
{
    char *data;
    size_t cap = 8192, len = 0;
    int i;
    data = (char *)xmalloc(cap);
    for (i = 0; i < s_cfgCount; i++) {
        char *k;
        char *v;
        size_t need;
        int dup = 0, j;
        for (j = 0; j < i; j++) {
            if (_wcsicmp(s_cfg[j].key, s_cfg[i].key) == 0) { dup = 1; break; }
        }
        if (dup) continue;
        k = escape_dup(s_cfg[i].key);
        v = escape_dup(s_cfg[i].val);
        need = strlen(k) + strlen(v) + 4;
        if (len + need > cap) {
            while (len + need > cap) cap *= 2;
            data = (char *)xrealloc(data, cap);
        }
        len += (size_t)sprintf(data + len, "%s\t%s\n", k, v);
        free(k); free(v);
    }
    write_whole_atomic(g.settingsPath, data, len);
    free(data);
}

/* ------------------------ 本地空间 ------------------------ */

#define SPACE_MAX 32

static void space_key(wchar_t *out, int cap, int i, const wchar_t *field)
{
    StringCchPrintfW(out, cap, L"space.%d.%s", i, field);
}

int space_count(void)
{
    return clamp_int(_wtoi(cfg_get(L"space.count", L"0")), 0, SPACE_MAX);
}

const wchar_t *space_name(int i)
{
    wchar_t key[64];
    if (i < 0 || i >= SPACE_MAX) return L"";
    space_key(key, 64, i, L"name");
    return cfg_get(key, L"");
}

const wchar_t *space_path(int i)
{
    wchar_t key[64];
    if (i < 0 || i >= SPACE_MAX) return L"";
    space_key(key, 64, i, L"path");
    return cfg_get(key, L"");
}

static void space_set_name(int i, const wchar_t *name)
{
    wchar_t key[64];
    if (i < 0 || i >= SPACE_MAX) return;
    space_key(key, 64, i, L"name");
    cfg_set(key, name);
}

void space_set_path(int i, const wchar_t *path)
{
    wchar_t key[64];
    if (i < 0 || i >= SPACE_MAX) return;
    space_key(key, 64, i, L"path");
    cfg_set(key, path);
}

int space_index_of_path(const wchar_t *path)
{
    int n, i;
    if (!path || !path[0]) return -1;
    n = space_count();
    for (i = 0; i < n; i++) {
        const wchar_t *p = space_path(i);
        if (p[0] && path_ieq(p, path)) return i;
    }
    return -1;
}

int space_parent_index(const wchar_t *path)
{
    int n, i, best = -1, bestLen = -1;
    if (!path || !path[0]) return -1;
    n = space_count();
    for (i = 0; i < n; i++) {
        const wchar_t *p = space_path(i);
        int len;
        if (!p[0]) continue;
        if (path_ieq(p, path)) {
            len = lstrlenW(p) + 1;
            if (len > bestLen) { bestLen = len; best = i; }
        } else if (path_is_sub(path, p)) {
            len = lstrlenW(p);
            if (len > bestLen) { bestLen = len; best = i; }
        }
    }
    return best;
}

int space_add(const wchar_t *name, const wchar_t *path)
{
    int n;
    wchar_t buf[160], val[16];
    if (!path || !path[0]) return -1;
    if (space_index_of_path(path) >= 0) return -1;
    n = space_count();
    if (n >= SPACE_MAX) return -1;
    str_copy(buf, 160, (name && name[0]) ? name : L"本地空间");
    space_set_name(n, buf);
    space_set_path(n, path);
    StringCchPrintfW(val, 16, L"%d", n + 1);
    cfg_set(L"space.count", val);
    cfg_save();
    return n;
}

BOOL space_rename(int i, const wchar_t *name)
{
    wchar_t buf[160];
    if (i < 0 || i >= space_count() || !name || !name[0]) return FALSE;
    str_copy(buf, 160, name);
    space_set_name(i, buf);
    cfg_save();
    return TRUE;
}

BOOL space_remove(int i)
{
    int n = space_count(), j;
    wchar_t key[64], val[16];
    if (i < 0 || i >= n || n <= 1) return FALSE;
    for (j = i; j < n - 1; j++) {
        wchar_t name[160], path[PB_MAX_PATH];
        str_copy(name, 160, space_name(j + 1));
        str_copy(path, PB_MAX_PATH, space_path(j + 1));
        space_set_name(j, name);
        space_set_path(j, path);
    }
    space_key(key, 64, n - 1, L"name");
    cfg_set(key, L"");
    space_key(key, 64, n - 1, L"path");
    cfg_set(key, L"");
    StringCchPrintfW(val, 16, L"%d", n - 1);
    cfg_set(L"space.count", val);
    cfg_save();
    return TRUE;
}

void space_init_defaults(void)
{
    int n = space_count();
    const wchar_t *wp;
    if (n <= 0) {
        cfg_set(L"space.count", L"1");
        space_set_name(0, L"我的空间");
        space_set_path(0, g.workspace);
        cfg_set(L"workspacePath", g.workspace);
        return;
    }
    if (!space_name(0)[0]) space_set_name(0, L"我的空间");
    wp = cfg_get(L"workspacePath", NULL);
    if (wp && wp[0]) {
        if (!space_path(0)[0] || !path_ieq(space_path(0), wp)) space_set_path(0, wp);
    } else if (space_path(0)[0]) {
        str_copy(g.workspace, PB_MAX_PATH, space_path(0));
        cfg_set(L"workspacePath", g.workspace);
    } else {
        space_set_path(0, g.workspace);
        cfg_set(L"workspacePath", g.workspace);
    }
}

/* ------------------------ 筛选 ------------------------ */

void filter_clear(Filter *f)
{
    if (!f) return;
    f->starMask = f->colorMask = f->flagMask = 0;
    f->type = 0;
    f->date = 0;
    f->keyword[0] = 0;
    f->search[0] = 0;
}

BOOL filter_any(const Filter *f)
{
    if (!f) return FALSE;
    return f->starMask || f->colorMask || f->flagMask || f->type || f->date ||
           f->keyword[0] || f->search[0];
}

static int date_match(int mode, FILETIME ft)
{
    FILETIME local;
    SYSTEMTIME st, now;
    if (mode <= 0) return 1;
    if (!ft.dwLowDateTime && !ft.dwHighDateTime) return 0;
    FileTimeToLocalFileTime(&ft, &local);
    if (!FileTimeToSystemTime(&local, &st)) return 0;
    GetLocalTime(&now);
    if (mode == 1) return st.wYear == now.wYear && st.wMonth == now.wMonth && st.wDay == now.wDay;
    if (mode == 4) return st.wYear == now.wYear;
    {
        FILETIME nowFt, cutoff;
        ULARGE_INTEGER u;
        GetSystemTimeAsFileTime(&nowFt);
        u.LowPart = nowFt.dwLowDateTime;
        u.HighPart = nowFt.dwHighDateTime;
        u.QuadPart -= (unsigned __int64)(mode == 2 ? 7 : 30) * 24ULL * 60ULL * 60ULL * 10000000ULL;
        cutoff.dwLowDateTime = u.LowPart;
        cutoff.dwHighDateTime = u.HighPart;
        return CompareFileTime(&ft, &nowFt) <= 0 && CompareFileTime(&ft, &cutoff) >= 0;
    }
}

BOOL filter_match(const wchar_t *path, const Meta *m, const Filter *f, const FILETIME *mt)
{
    wchar_t ext[32], base[512];
    int rating, color, flag;
    const wchar_t *kw, *au, *cp, *nt;
    if (!f) return TRUE;
    rating = m ? m->rating : 0;
    color = m ? m->color : 0;
    flag = m ? m->flag : 0;
    kw = m ? m->keywords : L"";
    au = m ? m->author : L"";
    cp = m ? m->copyright : L"";
    nt = m ? m->note : L"";
    if (f->starMask && !(f->starMask & (1u << rating))) return FALSE;
    if (f->colorMask && !(f->colorMask & (1u << color))) return FALSE;
    if (f->flagMask && !(f->flagMask & (1u << flag))) return FALSE;
    path_ext_of(path, ext, 32);
    if (f->type && ext_group(ext) != f->type) return FALSE;
    {
        FILETIME emptyTime;
        emptyTime.dwLowDateTime = 0;
        emptyTime.dwHighDateTime = 0;
        if (f->date && !date_match(f->date, mt ? *mt : emptyTime)) return FALSE;
    }
    if (f->keyword[0] && !meta_has_keyword(m, f->keyword)) return FALSE;
    if (f->search[0]) {
        str_copy(base, 512, path_basename(path));
        if (!str_icontains(base, f->search) && !str_icontains(kw, f->search) &&
            !str_icontains(au, f->search) && !str_icontains(cp, f->search) &&
            !str_icontains(nt, f->search)) return FALSE;
    }
    return TRUE;
}

void filter_describe(const Filter *f, wchar_t *out, int cap)
{
    wchar_t buf[800];
    int i, first = 1;
    out[0] = 0;
    if (!filter_any(f)) { str_copy(out, cap, L"无筛选"); return; }
    if (f->starMask) {
        str_append(out, cap, L"星级:");
        for (i = 0; i <= 5; i++) {
            if (f->starMask & (1u << i)) {
                if (i == 0) str_append(out, cap, L"未评 ");
                else { StringCchPrintfW(buf, 800, L"%d★ ", i); str_append(out, cap, buf); }
            }
        }
        first = 0;
    }
    if (f->colorMask) {
        static const wchar_t *names[] = { L"无", L"红", L"黄", L"绿", L"蓝", L"紫" };
        if (!first) str_append(out, cap, L"· ");
        str_append(out, cap, L"色标:");
        for (i = 0; i <= 5; i++) if (f->colorMask & (1u << i)) { str_append(out, cap, names[i]); str_append(out, cap, L" "); }
        first = 0;
    }
    if (f->flagMask) {
        if (!first) str_append(out, cap, L"· ");
        str_append(out, cap, L"旗标:");
        if (f->flagMask & 2) str_append(out, cap, L"保留 ");
        if (f->flagMask & 4) str_append(out, cap, L"排除 ");
        if (f->flagMask & 1) str_append(out, cap, L"无 ");
        first = 0;
    }
    if (f->type) {
        static const wchar_t *types[] = { L"", L"JPEG", L"RAW", L"PNG", L"PSD", L"PDF", L"其他", L"视频" };
        if (!first) str_append(out, cap, L"· ");
        StringCchPrintfW(buf, 800, L"类型:%s ", types[f->type]);
        str_append(out, cap, buf);
        first = 0;
    }
    if (f->date) {
        static const wchar_t *dates[] = { L"", L"今天", L"近7天", L"近30天", L"今年" };
        if (!first) str_append(out, cap, L"· ");
        StringCchPrintfW(buf, 800, L"日期:%s ", dates[f->date]);
        str_append(out, cap, buf);
        first = 0;
    }
    if (f->keyword[0]) {
        if (!first) str_append(out, cap, L"· ");
        StringCchPrintfW(buf, 800, L"关键词:%s ", f->keyword);
        str_append(out, cap, buf);
        first = 0;
    }
    if (f->search[0]) {
        if (!first) str_append(out, cap, L"· ");
        StringCchPrintfW(buf, 800, L"搜索:%s", f->search);
        str_append(out, cap, buf);
    }
    if (!out[0]) str_copy(out, cap, L"无筛选");
}
