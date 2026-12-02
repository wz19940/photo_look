#ifndef PB_APP_H
#define PB_APP_H
#define IDI_APP_ICON 101

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl_core.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <wincodec.h>
#include <uxtheme.h>
#include <strsafe.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>
#include <time.h>

#define PB_APPNAME          L"图管理"
#define PB_MAX_PATH         1024
#define PB_APP_TITLE        L"图管理"

/* 自定义消息 / 定时器 */
#define WM_APP_THUMB        (WM_APP + 1)
#define WM_APP_DIRCHANGED   (WM_APP + 2)
#define WM_APP_SEARCH       (WM_APP + 3)
#define WM_APP_THUMBSIZE    (WM_APP + 4)
#define WM_APP_PREVIEW      (WM_APP + 5)

#define TIMER_DB_SAVE       1
#define TIMER_SEARCH        2
#define TIMER_DIR_REFRESH   3
#define TIMER_PREVIEW       4
#define TIMER_THUMB_SIZE    5

/* 配色（Bridge 风格深色） */
#define CLR_BG          RGB(28, 28, 28)
#define CLR_PANEL       RGB(37, 37, 38)
#define CLR_PANEL2      RGB(45, 45, 47)
#define CLR_PANEL3      RGB(54, 54, 56)
#define CLR_BORDER      RGB(66, 66, 68)
#define CLR_TEXT        RGB(219, 219, 219)
#define CLR_TEXT_DIM    RGB(148, 148, 150)
#define CLR_TEXT_FAINT  RGB(104, 104, 106)
#define CLR_ACCENT      RGB(74, 158, 255)
#define CLR_ACCENT_DARK RGB(47, 93, 138)
#define CLR_SEL         RGB(43, 74, 106)
#define CLR_STAR        RGB(230, 193, 90)
#define CLR_RED         RGB(224, 82, 82)
#define CLR_YELLOW      RGB(232, 196, 74)
#define CLR_GREEN       RGB(94, 186, 111)
#define CLR_BLUE        RGB(78, 143, 222)
#define CLR_PURPLE      RGB(166, 118, 214)
#define CLR_GRAYLABEL   RGB(120, 120, 122)

/* 菜单 / 命令 ID */
enum {
    ID_OPEN_FOLDER = 1001, ID_IMPORT_FILES, ID_IMPORT_FOLDER, ID_NEW_FOLDER,
    ID_NEW_COLLECTION, ID_SAVE_SMART, ID_BATCH_RENAME, ID_EXPLORER,
    ID_OPEN_APP, ID_DELETE, ID_REFRESH, ID_EMPTY_TRASH, ID_EXIT,
    ID_SELECT_ALL = 1101, ID_RENAME, ID_MOVE_TO, ID_COPY_TO, ID_METADATA,
    ID_ADD_TO_COLLECTION, ID_RESTORE, ID_DELETE_PERM,
    ID_VIEW_GRID = 1201, ID_VIEW_DETAILS, ID_VIEW_BIG, ID_VIEW_COMPARE,
    ID_VIEW_ZOOM_IN, ID_VIEW_ZOOM_OUT, ID_VIEW_FIT, ID_VIEW_100,
    ID_SORT_NAME = 1210, ID_SORT_DATE, ID_SORT_RATING, ID_SORT_SIZE, ID_SORT_TYPE,
    ID_SORT_ASC, ID_SORT_DESC, ID_VIEW_RESET_NOTES = 1217,
    ID_LABEL_RATE_BASE = 1300,      /* 1300..1305 -> 0..5 星 */
    ID_LABEL_COLOR_BASE = 1310,     /* 1310..1315 -> 无/红/黄/绿/蓝/紫 */
    ID_LABEL_KEEP = 1320, ID_LABEL_REJECT, ID_LABEL_CLEARFLAG,
    ID_TOOLS_CLEAR_CACHE = 1401, ID_TOOLS_REBUILD_CACHE, ID_TOOLS_WORKSPACE,
    ID_TOOLS_SET_WORKSPACE, ID_TOOLS_NEW_SPACE, ID_TOOLS_RENAME_SPACE,
    ID_TOOLS_REMOVE_SPACE,
    ID_HELP_SHORTCUTS = 1501, ID_ABOUT, ID_CLEAR_FILTER,
    ID_TB_GRID = 1601, ID_TB_DETAILS, ID_TB_COMPARE, ID_TB_REFRESH, ID_TB_NEWFOLDER,
    ID_TB_OPTIONS, ID_TB_SEARCH = 1610,
    ID_NOTE_TOGGLE_BASE = 1700,     /* + NOTE_* */
    ID_META_FIELD_BASE = 1750,      /* + MF_* */
    ID_ADD_TO_COLL_BASE = 3000,     /* + collection index */
    ID_DEL_COLL_BASE = 3500,
    ID_OPEN_SMART_BASE = 3600
};

/* 颜色标签 */
enum { COLOR_NONE = 0, COLOR_RED, COLOR_YELLOW, COLOR_GREEN, COLOR_BLUE, COLOR_PURPLE };
/* 旗标 */
enum { FLAG_NONE = 0, FLAG_KEEP, FLAG_REJECT };
/* 来源类型 */
enum { SRC_NONE = 0, SRC_FOLDER, SRC_COLL, SRC_SMART, SRC_LIB, SRC_TRASH };
/* 树节点类型 */
enum { NODE_SPACE = 1, NODE_FOLDER, NODE_DESKTOP, NODE_COLL_SECTION, NODE_COLL,
       NODE_SMART_SECTION, NODE_SMART, NODE_LIB, NODE_TRASH, NODE_COMPUTER, NODE_DRIVE,
       NODE_SPACE_SECTION };

/* 照片信息可显示字段 */
enum { MF_TAKEN = 0, MF_CAMERA, MF_LENS, MF_APERTURE, MF_SHUTTER, MF_ISO,
       MF_FOCAL, MF_DURATION, MF_TYPE, MF_DIMENSIONS, MF_SIZE, MF_MODIFIED,
       MF_KEYWORDS, MF_AUTHOR, MF_NOTE, MF_COUNT };

typedef struct {
    unsigned starMask;      /* bit0..5，0 表示不限 */
    unsigned colorMask;     /* bit0..5，0 表示不限 */
    unsigned flagMask;      /* bit0..2，0 表示不限 */
    int type;               /* 0 全部, 1 JPEG, 2 RAW, 3 PNG, 4 PSD, 5 PDF, 6 其他 */
    int date;               /* 0 不限, 1 今天, 2 近7天, 3 近30天, 4 今年 */
    wchar_t keyword[160];
    wchar_t search[256];
} Filter;

typedef struct Meta {
    wchar_t *path;
    int rating;
    int color;
    int flag;
    wchar_t *keywords;
    wchar_t *author;
    wchar_t *copyright;
    wchar_t *note;
} Meta;

typedef struct {
    wchar_t *name;
    wchar_t **paths;
    int count;
    int cap;
} Collection;

typedef struct {
    wchar_t *name;
    Filter filter;
} Smart;

typedef struct {
    wchar_t *origPath;
    wchar_t *trashPath;
    FILETIME time;
    int isDir;
} TrashItem;

typedef struct FileEntry {
    wchar_t *path;
    wchar_t *name;
    wchar_t *ext;
    LONGLONG size;
    FILETIME mtime;
    int isDir;
    int isVideo;
    int isTrash;
    int trashIndex;
    int selected;
    int thumbState;     /* 0 未请求, 1 队列中, 2 已就绪, 3 失败 */
    int pixW, pixH;
} FileEntry;

typedef struct {
    int kind;
    int index;
    wchar_t folder[PB_MAX_PATH];
    wchar_t label[160];
} Source;

typedef struct App {
    HINSTANCE inst;
    HWND hwnd;
    HWND toolbar;
    HWND tree;
    HWND content;
    HWND preview;
    HWND meta;
    HWND filterWnd;
    HWND quick;
    HWND status;
    HWND search;

    int dpi;
    int winW, winH;
    int leftW, rightW, previewH;
    int toolbarH, statusH;

    wchar_t appData[PB_MAX_PATH];
    wchar_t cacheDir[PB_MAX_PATH];
    wchar_t trashDir[PB_MAX_PATH];
    wchar_t workspace[PB_MAX_PATH];
    wchar_t desktop[PB_MAX_PATH];
    wchar_t curDir[PB_MAX_PATH];
    wchar_t dbPath[PB_MAX_PATH];
    wchar_t settingsPath[PB_MAX_PATH];
    wchar_t logPath[PB_MAX_PATH];

    Source src;
    Filter filter;
    int viewMode;           /* 0 网格, 1 详细 */
    int thumbSize;
    int sortMode;           /* 0 名称,1 日期,2 星级,3 大小,4 类型 */
    int sortAsc;

    FileEntry *files;
    int fileCount;
    int fileCap;
    FileEntry **view;
    int viewCount;
    int viewCap;

    int anchorView;         /* 最近点击的视图索引 */
    int scrollY;
    int dragActive;
    POINT dragStart;
    unsigned gen;           /* 缩略图请求代次 */
    int treeBusy;

    HWND bigHwnd;
    HWND compareHwnd;
    int previewW, previewH2; /* 预览图实际尺寸 */
    int previewLoading;

    HFONT fontUI;
    HFONT fontBold;
    HFONT fontSmall;
    HFONT fontTitle;
    HFONT fontLarge;

    HBRUSH brushBg;
    HBRUSH brushPanel;
    HBRUSH brushPanel2;
    HBRUSH brushBorder;

    int closing;
    int pendingRefresh;
} App;

extern App g;

/* ---------------- util.c ---------------- */
void *xmalloc(size_t n);
void *xcalloc(size_t n);
void *xrealloc(void *p, size_t n);
wchar_t *xwcsdup(const wchar_t *s);
void xfree(void *p);
void str_copy(wchar_t *dst, int cap, const wchar_t *src);
void str_append(wchar_t *dst, int cap, const wchar_t *src);
int str_ieq(const wchar_t *a, const wchar_t *b);
int str_icontains(const wchar_t *hay, const wchar_t *needle);
unsigned __int64 hash64(const wchar_t *s);
unsigned __int64 hash_path(const wchar_t *s);
void path_join(wchar_t *out, int cap, const wchar_t *dir, const wchar_t *name);
const wchar_t *path_basename(const wchar_t *path);
void path_ext_of(const wchar_t *path, wchar_t *out, int cap);
void path_parent_of(wchar_t *path);
void path_trim_slash(wchar_t *path);
int path_is_sub(const wchar_t *child, const wchar_t *parent);
int path_ieq(const wchar_t *a, const wchar_t *b);
BOOL file_exists_w(const wchar_t *path);
BOOL dir_exists_w(const wchar_t *path);
BOOL ensure_dir_w(const wchar_t *path);
BOOL ensure_parent_dir(const wchar_t *path);
void unique_path(const wchar_t *path, wchar_t *out, int cap);
void format_size(LONGLONG size, wchar_t *out, int cap);
void format_date(FILETIME ft, wchar_t *out, int cap);
void format_datetime(FILETIME ft, wchar_t *out, int cap);
int is_image_ext(const wchar_t *ext);
int is_video_ext(const wchar_t *ext);
int ext_group(const wchar_t *ext);
int clamp_int(int v, int lo, int hi);
void sanitize_filename(wchar_t *name);
BOOL is_protected_path(const wchar_t *path);
void app_log(const wchar_t *fmt, ...);
void upcase_ext(wchar_t *s);

/* GDI 辅助 */
typedef struct {
    HWND hwnd;
    HDC hdc;
    PAINTSTRUCT ps;
    HDC mem;
    HBITMAP bmp;
    HBITMAP old;
    RECT rc;
} PaintBuf;
void paint_begin(HWND hwnd, PaintBuf *pb);
void paint_end(PaintBuf *pb);
void paint_release_window(HWND hwnd);
void paint_release_all(void);
HBRUSH brush_of(COLORREF c);
HPEN pen_of(COLORREF c, int width);
void draw_star(HDC hdc, int cx, int cy, int r, BOOL filled, COLORREF color);
void draw_round_rect(HDC hdc, RECT rc, int radius, COLORREF fill, COLORREF border);
void draw_text(HDC hdc, const wchar_t *text, RECT rc, COLORREF color, HFONT font, UINT flags);
void draw_badge_dot(HDC hdc, int cx, int cy, int r, int colorIndex, BOOL selected);

/* ---------------- db.c ---------------- */
void db_init(void);
void db_shutdown(void);
void db_mark_dirty(void);
void db_save_now(void);
Meta *db_get(const wchar_t *path);
Meta *db_get_or_create(const wchar_t *path);
int db_meta_count(void);
Meta *db_meta_at(int i);
void db_rename_path(const wchar_t *oldPath, const wchar_t *newPath);
void db_rename_path_fast(const wchar_t *oldPath, const wchar_t *newPath);
void db_rebuild_index(void);
void db_remove_path_record(const wchar_t *path);
BOOL meta_has_keyword(const Meta *m, const wchar_t *kw);
void meta_set_keywords(Meta *m, const wchar_t *kw);
void meta_append_keyword(Meta *m, const wchar_t *kw);
void meta_normalize_keywords(wchar_t *kw);

int coll_count(void);
Collection *coll_at(int i);
int coll_create(const wchar_t *name);
int coll_find(const wchar_t *name);
void coll_add_path(int idx, const wchar_t *path);
void coll_remove_path(int idx, const wchar_t *path);
void coll_delete(int idx);

int smart_count(void);
Smart *smart_at(int i);
int smart_add(const wchar_t *name, const Filter *f);
void smart_delete(int i);

int trash_count(void);
TrashItem *trash_at(int i);
BOOL trash_move_to(const wchar_t *path, int *outIndex);
BOOL trash_restore(int i, wchar_t *outPath, int cap);
BOOL trash_delete_permanent(int i);
void trash_empty_all(void);
void trash_remove_record(int i);
int trash_migrate_to_windows(void);

const wchar_t *cfg_get(const wchar_t *key, const wchar_t *def);
void cfg_set(const wchar_t *key, const wchar_t *val);
void cfg_load(void);
void cfg_save(void);

/* 本地空间（可创建多个） */
int space_count(void);
const wchar_t *space_name(int i);
const wchar_t *space_path(int i);
int space_add(const wchar_t *name, const wchar_t *path);
BOOL space_rename(int i, const wchar_t *name);
BOOL space_remove(int i);
void space_set_path(int i, const wchar_t *path);
int space_index_of_path(const wchar_t *path);
int space_parent_index(const wchar_t *path);
void space_init_defaults(void);

BOOL filter_any(const Filter *f);
BOOL filter_match(const wchar_t *path, const Meta *m, const Filter *f, const FILETIME *mt);
void filter_clear(Filter *f);
void filter_describe(const Filter *f, wchar_t *out, int cap);

/* ---------------- image.c ---------------- */
typedef struct PreviewResult {
    wchar_t *path;
    HBITMAP bmp;
    int w, h;
    int slot;
    unsigned gen;
    int ok;
} PreviewResult;

void image_init(void);
void image_shutdown(void);
void image_clear_memory(void);
void image_reset_states(void);
void image_thumb_cancel(void);
void image_purge_disk_cache(void);
HBITMAP image_get_thumb(FileEntry *fe, int size, int *pw, int *ph);
void image_handle_result(WPARAM wp, LPARAM lp);
HBITMAP image_load_full(const wchar_t *path, int maxDim, int *pw, int *ph);
HBITMAP image_load_quick(const wchar_t *path, int maxDim, int *pw, int *ph);
HBITMAP image_load_thumb_cache(const wchar_t *path, int size, int *pw, int *ph);
void image_free(HBITMAP bmp);
int image_cache_count(void);
BOOL image_decode_test(const wchar_t *path, int *w, int *h);
BOOL image_encode_test(const wchar_t *path);
void image_preview_request(const wchar_t *path, int maxDim, int slot, unsigned gen);
void image_preview_cancel(void);

/* ---------------- fileops.c ---------------- */
BOOL scan_folder(const wchar_t *dir, FileEntry **outEntries, int *outCount);
void free_entries(FileEntry *entries, int count);
BOOL make_folder(const wchar_t *parent, const wchar_t *name, wchar_t *out, int cap);
BOOL rename_entry(const wchar_t *path, const wchar_t *newName, wchar_t *out, int cap);
BOOL move_entry_to_dir(const wchar_t *path, const wchar_t *dir, wchar_t *out, int cap);
BOOL copy_entry_to_dir(const wchar_t *path, const wchar_t *dir, wchar_t *out, int cap);
BOOL import_path_to_dir(const wchar_t *path, const wchar_t *dir, wchar_t *out, int cap);
BOOL delete_entry(const wchar_t *path);
BOOL recycle_entry(const wchar_t *path);
void open_in_explorer(const wchar_t *path);
void open_default(const wchar_t *path);
void watch_start(const wchar_t *dir);
void watch_stop(void);
BOOL is_workspace_path(const wchar_t *path);
int count_selected_files(void);
int count_files_recursive(const wchar_t *dir);
void move_workspace_contents(const wchar_t *src, const wchar_t *dst, int *moved, int *failed);
void delete_workspace_contents(const wchar_t *src, int *deleted, int *failed);

/* ---------------- tree.c ---------------- */
HWND tree_create(HWND parent);
void tree_build(void);
void tree_refresh(void);
BOOL tree_reveal(const wchar_t *path);
void tree_select_current_source(void);
void tree_on_notify(LPARAM lp);
BOOL tree_handle_drop(POINT screenPt, BOOL copy);

/* ---------------- view.c ---------------- */
BOOL view_register(HINSTANCE inst);
HWND view_create(HWND parent);
void view_data_changed(void);
void view_invalidate(void);
void view_invalidate_path(const wchar_t *path);
void view_clear_thumbs(void);
void view_focus_item(int viewIndex, BOOL ensureVisible);
void view_ensure_index_visible(int viewIndex);
void view_select_all(BOOL sel);
void view_reset_scroll(void);
void view_update_scroll(void);
void view_set_thumb_size(void);
void view_show_context(int viewIndex, POINT pt);
void view_select_paths(const wchar_t **paths, int count);
int view_get_selected_paths(const wchar_t ***outPaths);
void view_selection_changed(void);
int view_item_at(int x, int y);
void view_navigate(int delta);
FileEntry *view_focused_entry(void);

/* ---------------- notes.c ---------------- */
enum { NOTE_TREE = 0, NOTE_CONTENT, NOTE_PREVIEW, NOTE_META, NOTE_FILTER, NOTE_QUICK, NOTE_COUNT };
BOOL notes_register(HINSTANCE inst);
HWND notes_create(HWND parent, int id, const wchar_t *key, const wchar_t *title, COLORREF accent);
void notes_attach(int id, HWND child);
void notes_layout(int clientW, int clientH, int top, int bottom);
void notes_save_all(void);
void notes_reset_layout(void);
void notes_activate(int id);
void notes_set_visible(int id, BOOL visible);
BOOL notes_is_visible(int id);

/* ---------------- panels.c ---------------- */
BOOL panels_register(HINSTANCE inst);
HWND panel_preview_create(HWND parent);
HWND panel_meta_create(HWND parent);
HWND panel_quick_create(HWND parent);
BOOL panels_meta_field_on(int field);
void panels_meta_field_toggle(int field);
const wchar_t *panels_meta_field_name(int field);
BOOL panels_toggle_video(void);
HWND panel_filter_create(HWND parent);
void panels_reload_preview(void);
void panels_preview_invalidate_cache(void);
void panels_invalidate_all(void);
void panels_meta_invalidate(void);
void panels_filter_invalidate(BOOL rebuildKeywords);
void panels_filter_set_keywords(void);
void panels_preview_fit(void);
void panels_preview_actual(void);
void panels_preview_result(LPARAM lp);
void panels_release_preview(void);
void panels_stop_video(void);

/* ---------------- exif.c ---------------- */
typedef struct {
    int hasTaken;
    FILETIME taken;
    wchar_t camera[160];
    wchar_t lens[96];
    int hasFNumber;
    double fNumber;
    int hasExposure;
    double exposure;
    int hasIso;
    unsigned iso;
    int hasFocal;
    double focal;
    int hasDuration;
    LONGLONG duration;
    int hasVideoSize;
    int videoW, videoH;
} MediaInfo;
const MediaInfo *media_info_get(const wchar_t *path);

/* ---------------- video.c ---------------- */
typedef struct VideoPlayer VideoPlayer;
BOOL video_init(void);
void video_shutdown(void);
BOOL video_available(void);
VideoPlayer *video_create(HWND parent);
void video_destroy(VideoPlayer **pp);
BOOL video_open(VideoPlayer *vp, const wchar_t *path);
void video_close(VideoPlayer *vp);
void video_play(VideoPlayer *vp);
void video_pause(VideoPlayer *vp);
void video_toggle(VideoPlayer *vp);
BOOL video_is_open(VideoPlayer *vp);
BOOL video_is_playing(VideoPlayer *vp);
BOOL video_is_failed(VideoPlayer *vp);
LONGLONG video_position(VideoPlayer *vp);
LONGLONG video_duration(VideoPlayer *vp);
void video_seek_fraction(VideoPlayer *vp, double frac);
void video_seek_relative(VideoPlayer *vp, LONGLONG delta);
void video_set_bounds(VideoPlayer *vp, RECT rc, BOOL visible);
void video_get_native_size(VideoPlayer *vp, int *w, int *h);
void video_set_volume(VideoPlayer *vp, float v);
float video_get_volume(VideoPlayer *vp);
void video_set_muted(VideoPlayer *vp, BOOL mute);
BOOL video_is_muted(VideoPlayer *vp);
void video_draw_bar(HDC hdc, RECT bar, VideoPlayer *vp);
int video_bar_hit(RECT bar, int x, int y);
BOOL video_bar_seek_fraction(RECT bar, int x, double *out);
BOOL video_bar_volume_fraction(RECT bar, int x, double *out);
void video_format_time(LONGLONG t, wchar_t *out, int cap);

/* ---------------- bigview.c ---------------- */
BOOL bigview_register(HINSTANCE inst);
void bigview_open(void);
void bigview_open_path(const wchar_t *path);
void bigview_close(void);
BOOL bigview_is_open(void);
void bigview_reload(void);

/* ---------------- compare.c ---------------- */
BOOL compare_register(HINSTANCE inst);
void compare_open(void);
void compare_close(void);
BOOL compare_is_open(void);
void compare_reload(void);

/* ---------------- dialogs.c ---------------- */
BOOL dialogs_register(HINSTANCE inst);
wchar_t *dlg_prompt(const wchar_t *title, const wchar_t *label, const wchar_t *initial);
void dlg_new_folder(void);
void dlg_rename(void);
void dlg_metadata(void);
void dlg_batch_rename(void);
void dlg_new_collection(void);
void dlg_save_smart(void);
void dlg_shortcuts(void);
void dlg_about(void);
int dlg_confirm(const wchar_t *msg, const wchar_t *title);
int dlg_confirm_delete(const wchar_t *msg);
void dlg_choose_folder(wchar_t *out, int cap, const wchar_t *title);
void dlg_import_files(void);
void dlg_import_folder(void);

/* ---------------- main.c ---------------- */
void app_init_paths(void);
void app_init_fonts(void);
void app_load_source(Source src, BOOL keepSelection);
void app_reload(void);
void app_apply_filter(void);
void app_apply_search(void);
void app_open_folder(const wchar_t *path);
void app_navigate_folder(const wchar_t *path);
void app_open_workspace(void);
void app_space_new(void);
void app_space_rename(int index);
void app_space_remove(int index);
void app_selection_changed(void);
void app_notify_meta_changed(void);
void app_update_status(void);
void app_update_title(void);
void app_mark_selection(int kind, int value);
void app_mark_path(const wchar_t *path, int kind, int value);
int app_selected_count(void);
int app_get_selected_view_indices(int *out, int max);
FileEntry *app_first_selected(void);
void app_refresh_tree(void);
void app_set_thumb_size(int size);
void app_compare_open(void);
void app_big_open(void);
void app_delete_selection(BOOL permanent);
void app_restore_trash(void);
void app_empty_trash(void);
void app_move_or_copy_selection(BOOL copy);
void app_add_selection_to_collection(int collIndex);
void app_toggle_filter_type(void);
void app_toggle_filter_date(void);
void app_command(int id);
BOOL app_drop_at_screen(POINT pt, BOOL copy);

#endif
