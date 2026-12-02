#include "app.h"
#include <mfapi.h>
#include <mfplay.h>

#define VIDEO_HOST_CLASS L"PBVideoHost"

struct VideoPlayer {
    HWND host;
    IMFPMediaPlayer *player;
    IMFPMediaItem *item;
    wchar_t path[PB_MAX_PATH];
    int opened;
    int failed;
    int nativeW, nativeH;
    float volume;
    BOOL muted;
    RECT lastRc;
    int hasLastRc;
};

static BOOL s_mfStarted = FALSE;
static BOOL s_hostClass = FALSE;

static int S(int v) { return MulDiv(v, g.dpi, 96); }

static LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND) {
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect((HDC)wp, &rc, brush_of(RGB(0, 0, 0)));
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL ensure_host_class(void)
{
    WNDCLASSEXW wc;
    if (s_hostClass) return TRUE;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = host_proc;
    wc.hInstance = g.inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = VIDEO_HOST_CLASS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;
    s_hostClass = TRUE;
    return TRUE;
}

BOOL video_init(void)
{
    if (s_mfStarted) return TRUE;
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) {
        app_log(L"Media Foundation 初始化失败，视频播放不可用");
        return FALSE;
    }
    s_mfStarted = TRUE;
    return TRUE;
}

void video_shutdown(void)
{
    if (!s_mfStarted) return;
    MFShutdown();
    s_mfStarted = FALSE;
}

BOOL video_available(void)
{
    return s_mfStarted;
}

VideoPlayer *video_create(HWND parent)
{
    VideoPlayer *vp;
    if (!parent) return NULL;
    if (!video_init() || !ensure_host_class()) return NULL;
    vp = (VideoPlayer *)xcalloc(sizeof(VideoPlayer));
    vp->volume = 1.0f;
    vp->host = CreateWindowExW(0, VIDEO_HOST_CLASS, L"", WS_CHILD,
                               0, 0, 0, 0, parent, NULL, g.inst, NULL);
    if (!vp->host) {
        free(vp);
        return NULL;
    }
    return vp;
}

static void vp_reset(VideoPlayer *vp)
{
    if (!vp) return;
    if (vp->player) {
        IMFPMediaPlayer_Stop(vp->player);
        IMFPMediaPlayer_ClearMediaItem(vp->player);
        IMFPMediaPlayer_Shutdown(vp->player);
        IMFPMediaPlayer_Release(vp->player);
        vp->player = NULL;
    }
    if (vp->item) {
        IMFPMediaItem_Release(vp->item);
        vp->item = NULL;
    }
    vp->opened = FALSE;
    vp->nativeW = vp->nativeH = 0;
    vp->hasLastRc = 0;
    if (vp->host) ShowWindow(vp->host, SW_HIDE);
}

void video_close(VideoPlayer *vp)
{
    if (!vp) return;
    vp_reset(vp);
    vp->failed = FALSE;
    vp->path[0] = 0;
}

void video_destroy(VideoPlayer **pp)
{
    VideoPlayer *vp;
    if (!pp || !*pp) return;
    vp = *pp;
    vp_reset(vp);
    if (vp->host) DestroyWindow(vp->host);
    free(vp);
    *pp = NULL;
}

BOOL video_open(VideoPlayer *vp, const wchar_t *path)
{
    HRESULT hr;
    if (!vp || !path || !path[0]) return FALSE;
    vp_reset(vp);
    vp->failed = FALSE;
    str_copy(vp->path, PB_MAX_PATH, path);
    if (!video_init()) {
        vp->failed = TRUE;
        return FALSE;
    }
    hr = MFPCreateMediaPlayer(NULL, FALSE, MFP_OPTION_NONE, NULL, vp->host, &vp->player);
    if (FAILED(hr) || !vp->player) {
        vp->failed = TRUE;
        app_log(L"创建视频播放器失败: 0x%08X", (unsigned)hr);
        return FALSE;
    }
    hr = IMFPMediaPlayer_CreateMediaItemFromURL(vp->player, path, TRUE, 0, &vp->item);
    if (FAILED(hr) || !vp->item) {
        vp->failed = TRUE;
        app_log(L"无法打开视频: %s (0x%08X)", path, (unsigned)hr);
        return FALSE;
    }
    hr = IMFPMediaPlayer_SetMediaItem(vp->player, vp->item);
    if (FAILED(hr)) {
        vp->failed = TRUE;
        app_log(L"无法加载视频: %s (0x%08X)", path, (unsigned)hr);
        return FALSE;
    }
    {
        SIZE sz, ar;
        memset(&sz, 0, sizeof(sz));
        memset(&ar, 0, sizeof(ar));
        if (SUCCEEDED(IMFPMediaPlayer_GetNativeVideoSize(vp->player, &sz, &ar))) {
            vp->nativeW = sz.cx;
            vp->nativeH = sz.cy;
        }
    }
    IMFPMediaPlayer_SetVolume(vp->player, vp->volume);
    IMFPMediaPlayer_SetMute(vp->player, vp->muted ? TRUE : FALSE);
    vp->opened = TRUE;
    return TRUE;
}

void video_set_volume(VideoPlayer *vp, float v)
{
    if (!vp) return;
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    vp->volume = v;
    if (vp->player && vp->opened) IMFPMediaPlayer_SetVolume(vp->player, v);
}

float video_get_volume(VideoPlayer *vp)
{
    float v = 1.0f;
    if (!vp) return 1.0f;
    if (vp->player && vp->opened) {
        if (FAILED(IMFPMediaPlayer_GetVolume(vp->player, &v))) v = vp->volume;
    } else {
        v = vp->volume;
    }
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    return v;
}

void video_set_muted(VideoPlayer *vp, BOOL mute)
{
    if (!vp) return;
    vp->muted = mute ? TRUE : FALSE;
    if (vp->player && vp->opened) IMFPMediaPlayer_SetMute(vp->player, vp->muted ? TRUE : FALSE);
}

BOOL video_is_muted(VideoPlayer *vp)
{
    BOOL m = FALSE;
    if (!vp) return FALSE;
    if (vp->player && vp->opened) {
        if (FAILED(IMFPMediaPlayer_GetMute(vp->player, &m))) m = vp->muted;
    } else {
        m = vp->muted;
    }
    return m;
}

BOOL video_is_open(VideoPlayer *vp)
{
    return vp && vp->opened;
}

BOOL video_is_failed(VideoPlayer *vp)
{
    return vp && vp->failed;
}

BOOL video_is_playing(VideoPlayer *vp)
{
    MFP_MEDIAPLAYER_STATE st = MFP_MEDIAPLAYER_STATE_EMPTY;
    if (!vp || !vp->player || !vp->opened) return FALSE;
    if (FAILED(IMFPMediaPlayer_GetState(vp->player, &st))) return FALSE;
    return st == MFP_MEDIAPLAYER_STATE_PLAYING;
}

void video_play(VideoPlayer *vp)
{
    if (vp && vp->player && vp->opened) IMFPMediaPlayer_Play(vp->player);
}

void video_pause(VideoPlayer *vp)
{
    if (vp && vp->player && vp->opened) IMFPMediaPlayer_Pause(vp->player);
}

void video_toggle(VideoPlayer *vp)
{
    if (!vp || !vp->opened) return;
    if (video_is_playing(vp)) video_pause(vp);
    else video_play(vp);
}

static LONGLONG player_time(IMFPMediaPlayer *player, BOOL duration)
{
    PROPVARIANT var;
    HRESULT hr;
    LONGLONG t = 0;
    if (!player) return 0;
    memset(&var, 0, sizeof(var));
    hr = duration ? IMFPMediaPlayer_GetDuration(player, &GUID_NULL, &var)
                  : IMFPMediaPlayer_GetPosition(player, &GUID_NULL, &var);
    if (SUCCEEDED(hr)) {
        if (var.vt == VT_I8) t = var.hVal.QuadPart;
        else if (var.vt == VT_UI8) t = (LONGLONG)var.uhVal.QuadPart;
    }
    return t;
}

LONGLONG video_position(VideoPlayer *vp)
{
    if (!vp || !vp->opened) return 0;
    return player_time(vp->player, FALSE);
}

LONGLONG video_duration(VideoPlayer *vp)
{
    if (!vp || !vp->opened) return 0;
    return player_time(vp->player, TRUE);
}

void video_seek_fraction(VideoPlayer *vp, double frac)
{
    PROPVARIANT var;
    LONGLONG dur;
    if (!vp || !vp->player || !vp->opened) return;
    dur = video_duration(vp);
    if (dur <= 0) return;
    if (frac < 0.0) frac = 0.0;
    if (frac > 0.999) frac = 0.999;
    memset(&var, 0, sizeof(var));
    var.vt = VT_I8;
    var.hVal.QuadPart = (LONGLONG)((double)dur * frac);
    IMFPMediaPlayer_SetPosition(vp->player, &GUID_NULL, &var);
}

void video_seek_relative(VideoPlayer *vp, LONGLONG delta)
{
    LONGLONG dur, pos;
    if (!vp || !vp->player || !vp->opened) return;
    dur = video_duration(vp);
    if (dur <= 0) return;
    pos = video_position(vp) + delta;
    if (pos < 0) pos = 0;
    if (pos > dur - 1000000LL) pos = dur - 1000000LL;
    if (pos < 0) pos = 0;
    video_seek_fraction(vp, (double)pos / (double)dur);
}

void video_set_bounds(VideoPlayer *vp, RECT rc, BOOL visible)
{
    if (!vp || !vp->host) return;
    if (!visible || rc.right <= rc.left || rc.bottom <= rc.top) {
        ShowWindow(vp->host, SW_HIDE);
        vp->hasLastRc = 0;
        return;
    }
    if (vp->hasLastRc && EqualRect(&vp->lastRc, &rc) && IsWindowVisible(vp->host)) return;
    SetWindowPos(vp->host, HWND_TOP, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    vp->lastRc = rc;
    vp->hasLastRc = 1;
}

void video_get_native_size(VideoPlayer *vp, int *w, int *h)
{
    if (w) *w = vp ? vp->nativeW : 0;
    if (h) *h = vp ? vp->nativeH : 0;
}

void video_format_time(LONGLONG t, wchar_t *out, int cap)
{
    int total, h, m, s;
    if (!out || cap <= 0) return;
    if (t < 0) t = 0;
    total = (int)(t / 10000000LL);
    h = total / 3600;
    m = (total % 3600) / 60;
    s = total % 60;
    if (h > 0) StringCchPrintfW(out, cap, L"%d:%02d:%02d", h, m, s);
    else StringCchPrintfW(out, cap, L"%02d:%02d", m, s);
}

static void bar_layout(RECT bar, RECT *btn, RECT *timeRc, RECT *track,
                       RECT *volBtn, RECT *volTrack)
{
    int h = bar.bottom - bar.top;
    int bh = S(22);
    int width = bar.right - bar.left;
    btn->left = bar.left + S(5);
    btn->top = bar.top + (h - bh) / 2;
    btn->right = btn->left + S(26);
    btn->bottom = btn->top + bh;
    timeRc->left = btn->right + S(7);
    timeRc->right = timeRc->left + S(92);
    timeRc->top = bar.top;
    timeRc->bottom = bar.bottom;
    volBtn->right = bar.right - S(4);
    volBtn->left = volBtn->right - S(24);
    volBtn->top = btn->top;
    volBtn->bottom = btn->bottom;
    volTrack->left = volTrack->right = 0;
    volTrack->top = volTrack->bottom = 0;
    track->left = timeRc->right + S(6);
    track->top = bar.top + h / 2 - S(2);
    track->bottom = track->top + S(4);
    if (width >= S(390)) {
        volTrack->right = volBtn->left - S(6);
        volTrack->left = volTrack->right - S(62);
        volTrack->top = track->top;
        volTrack->bottom = track->bottom;
        track->right = volTrack->left - S(10);
    } else {
        track->right = volBtn->left - S(8);
    }
    if (track->right < track->left + S(16)) track->right = track->left + S(16);
}

static void draw_volume_icon(HDC hdc, RECT rc, BOOL muted)
{
    int cy = (rc.top + rc.bottom) / 2;
    int x = rc.left + S(3);
    RECT body;
    POINT pts[3];
    HBRUSH br, ob;
    HPEN pen, op;
    body.left = x;
    body.right = x + S(5);
    body.top = cy - S(4);
    body.bottom = cy + S(4);
    br = brush_of(RGB(220, 220, 222));
    ob = (HBRUSH)SelectObject(hdc, br);
    FillRect(hdc, &body, br);
    pts[0].x = body.right;
    pts[0].y = cy - S(8);
    pts[1].x = body.right;
    pts[1].y = cy + S(8);
    pts[2].x = body.right + S(7);
    pts[2].y = cy;
    pen = pen_of(RGB(220, 220, 222), 1);
    op = (HPEN)SelectObject(hdc, pen);
    Polygon(hdc, pts, 3);
    SelectObject(hdc, ob);
    SelectObject(hdc, op);
    if (muted) {
        HPEN rp = pen_of(RGB(232, 110, 110), S(2));
        HPEN rop = (HPEN)SelectObject(hdc, rp);
        MoveToEx(hdc, body.right + S(10), cy - S(6), NULL);
        LineTo(hdc, body.right + S(18), cy + S(6));
        MoveToEx(hdc, body.right + S(18), cy - S(6), NULL);
        LineTo(hdc, body.right + S(10), cy + S(6));
        SelectObject(hdc, rop);
    }
}

void video_draw_bar(HDC hdc, RECT bar, VideoPlayer *vp)
{
    RECT btn, timeRc, track, fill, volBtn, volTrack, vfill, knob;
    wchar_t cur[32], total[32], text[80];
    LONGLONG pos = 0, dur = 0;
    BOOL opened = video_is_open(vp);
    BOOL playing = video_is_playing(vp);
    BOOL muted = video_is_muted(vp);
    float volume = video_get_volume(vp);
    FillRect(hdc, &bar, brush_of(RGB(26, 26, 28)));
    {
        RECT line = bar;
        line.bottom = line.top + 1;
        FillRect(hdc, &line, brush_of(RGB(48, 48, 50)));
    }
    bar_layout(bar, &btn, &timeRc, &track, &volBtn, &volTrack);
    draw_round_rect(hdc, btn, S(4), playing ? CLR_ACCENT_DARK : RGB(58, 58, 60), RGB(86, 86, 88));
    if (playing) {
        RECT b1 = btn, b2 = btn;
        b1.left = btn.left + S(8);
        b1.right = b1.left + S(3);
        b1.top += S(6);
        b1.bottom -= S(6);
        b2.left = b1.right + S(4);
        b2.right = b2.left + S(3);
        b2.top = b1.top;
        b2.bottom = b1.bottom;
        FillRect(hdc, &b1, brush_of(RGB(240, 240, 240)));
        FillRect(hdc, &b2, brush_of(RGB(240, 240, 240)));
    } else {
        POINT pts[3];
        int cx = (btn.left + btn.right) / 2 + S(1);
        int cy = (btn.top + btn.bottom) / 2;
        pts[0].x = cx - S(5);
        pts[0].y = cy - S(6);
        pts[1].x = cx - S(5);
        pts[1].y = cy + S(6);
        pts[2].x = cx + S(7);
        pts[2].y = cy;
        {
            HPEN pen = pen_of(RGB(240, 240, 240), 1);
            HPEN old = (HPEN)SelectObject(hdc, pen);
            HBRUSH br = brush_of(RGB(240, 240, 240));
            HBRUSH ob = (HBRUSH)SelectObject(hdc, br);
            Polygon(hdc, pts, 3);
            SelectObject(hdc, ob);
            SelectObject(hdc, old);
        }
    }
    if (opened) {
        pos = video_position(vp);
        dur = video_duration(vp);
    }
    video_format_time(pos, cur, 32);
    if (dur > 0) video_format_time(dur, total, 32);
    else str_copy(total, 32, L"--:--");
    if (!opened) str_copy(cur, 32, L"--:--");
    StringCchPrintfW(text, 80, L"%s / %s", cur, total);
    draw_text(hdc, text, timeRc, RGB(196, 196, 198), g.fontSmall,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    draw_round_rect(hdc, track, S(2), RGB(62, 62, 64), RGB(62, 62, 64));
    if (dur > 0 && pos > 0) {
        double frac = (double)pos / (double)dur;
        if (frac > 1.0) frac = 1.0;
        fill = track;
        fill.right = fill.left + (int)((track.right - track.left) * frac);
        if (fill.right > fill.left + S(2)) {
            draw_round_rect(hdc, fill, S(2), CLR_ACCENT, CLR_ACCENT);
        }
    }
    draw_volume_icon(hdc, volBtn, muted);
    if (volTrack.right > volTrack.left + S(8)) {
        draw_round_rect(hdc, volTrack, S(2), RGB(62, 62, 64), RGB(62, 62, 64));
        vfill = volTrack;
        vfill.right = vfill.left + (int)((volTrack.right - volTrack.left) * (muted ? 0.0 : volume));
        if (vfill.right > vfill.left + S(2)) {
            draw_round_rect(hdc, vfill, S(2), muted ? RGB(96, 96, 98) : CLR_ACCENT,
                            muted ? RGB(96, 96, 98) : CLR_ACCENT);
        }
        knob = volTrack;
        knob.right = knob.left + (int)((volTrack.right - volTrack.left) * (muted ? 0.0 : volume));
        knob.left = knob.right - S(3);
        knob.top -= S(3);
        knob.bottom += S(3);
        if (knob.left < volTrack.left) knob.left = volTrack.left;
        draw_round_rect(hdc, knob, S(2), RGB(220, 220, 222), RGB(220, 220, 222));
    }
}

int video_bar_hit(RECT bar, int x, int y)
{
    RECT btn, timeRc, track, hit, volBtn, volTrack;
    bar_layout(bar, &btn, &timeRc, &track, &volBtn, &volTrack);
    if (x >= btn.left && x < btn.right && y >= btn.top && y < btn.bottom) return 1;
    hit = track;
    hit.top -= S(9);
    hit.bottom += S(9);
    if (x >= hit.left && x <= hit.right && y >= hit.top && y < hit.bottom) return 2;
    if (x >= volBtn.left && x < volBtn.right && y >= volBtn.top && y < volBtn.bottom) return 3;
    hit = volTrack;
    hit.top -= S(9);
    hit.bottom += S(9);
    if (hit.right > hit.left + S(4) && x >= hit.left && x <= hit.right && y >= hit.top && y < hit.bottom) return 4;
    return 0;
}

BOOL video_bar_seek_fraction(RECT bar, int x, double *out)
{
    RECT btn, timeRc, track, volBtn, volTrack;
    double f;
    if (!out) return FALSE;
    bar_layout(bar, &btn, &timeRc, &track, &volBtn, &volTrack);
    if (track.right <= track.left) return FALSE;
    f = (double)(x - track.left) / (double)(track.right - track.left);
    if (f < 0.0) f = 0.0;
    if (f > 1.0) f = 1.0;
    *out = f;
    return TRUE;
}

BOOL video_bar_volume_fraction(RECT bar, int x, double *out)
{
    RECT btn, timeRc, track, volBtn, volTrack;
    double f;
    if (!out) return FALSE;
    bar_layout(bar, &btn, &timeRc, &track, &volBtn, &volTrack);
    if (volTrack.right <= volTrack.left) return FALSE;
    f = (double)(x - volTrack.left) / (double)(volTrack.right - volTrack.left);
    if (f < 0.0) f = 0.0;
    if (f > 1.0) f = 1.0;
    *out = f;
    return TRUE;
}
