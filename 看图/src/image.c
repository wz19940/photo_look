#include "app.h"
#include <propidl.h>

#define THUMB_CACHE_MAX 400
#define THUMB_QUEUE_MAX 1200
#define THUMB_THREADS 6
#define PREVIEW_THREADS 6
#define PREVIEW_QUEUE_MAX 16

typedef struct ThumbCacheEntry {
    wchar_t *path;
    int bucket;
    HBITMAP bmp;
    int w, h;
    unsigned lastUse;
    unsigned hash;      /* 路径哈希，避免每次查找都做 wcsicmp */
} ThumbCacheEntry;

typedef struct ThumbJob {
    wchar_t *path;
    int itemIndex;
    int size;
    unsigned gen;
    struct ThumbJob *next;
} ThumbJob;

typedef struct ThumbResult {
    wchar_t *path;
    int itemIndex;
    int size;
    unsigned gen;
    HBITMAP bmp;
    int w, h;
    int pixW, pixH;
    int ok;
} ThumbResult;

static __declspec(thread) IWICImagingFactory *t_wic = NULL;

static ThumbCacheEntry s_cache[THUMB_CACHE_MAX];
static int s_cacheCount = 0;
static size_t s_cacheBytes = 0;
static unsigned s_useTick = 0;
#define THUMB_CACHE_BUDGET (48u * 1024u * 1024u)

static CRITICAL_SECTION s_lock;
static int s_lockInit = 0;
static HANDLE s_threads[THUMB_THREADS];
static HANDLE s_jobEvent = NULL;
static HANDLE s_stopEvent = NULL;
static ThumbJob *s_head = NULL;
static ThumbJob *s_tail = NULL;
static int s_jobCount = 0;
static volatile int s_stop = 0;

typedef struct PreviewJob {
    wchar_t *path;
    int maxDim;
    int slot;
    unsigned gen;
    struct PreviewJob *next;
} PreviewJob;

static CRITICAL_SECTION s_pvLock;
static BOOL s_pvLockInit = FALSE;
static HANDLE s_pvThreads[PREVIEW_THREADS];
static HANDLE s_pvEvent = NULL;
static HANDLE s_pvStopEvent = NULL;
static PreviewJob *s_pvHead = NULL;
static PreviewJob *s_pvTail = NULL;
static int s_pvCount = 0;
static volatile int s_pvStop = 0;

static IWICImagingFactory *wic_factory(void)
{
    if (!t_wic) {
        HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                                      &IID_IWICImagingFactory, (void **)&t_wic);
        if (FAILED(hr)) t_wic = NULL;
    }
    return t_wic;
}

static void release_unk(IUnknown *p)
{
    if (p) p->lpVtbl->Release(p);
}

static HBITMAP make_dib(int w, int h, void **bits)
{
    BITMAPINFO bi;
    if (w <= 0 || h <= 0 || w > 20000 || h > 20000) return NULL;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    return CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, bits, NULL, 0);
}

/* 对已经缩放后的小图按 EXIF 方向做旋转/镜像，避免对整张原图做 WIC 翻转 */
static HBITMAP orient_small_dib(HBITMAP src, int w, int h, UINT o, int *outW, int *outH)
{
    DIBSECTION ds;
    BYTE *srcBits;
    void *dstBits = NULL;
    HBITMAP dst;
    int ow, oh, x, y;
    if (!src || o < 2 || o > 8 || w <= 0 || h <= 0) return src;
    if (GetObjectW(src, sizeof(ds), &ds) != sizeof(ds) || !ds.dsBm.bmBits) return src;
    srcBits = (BYTE *)ds.dsBm.bmBits;
    ow = (o >= 5) ? h : w;
    oh = (o >= 5) ? w : h;
    dst = make_dib(ow, oh, &dstBits);
    if (!dst) return src;
    for (y = 0; y < oh; y++) {
        BYTE *drow = (BYTE *)dstBits + (size_t)y * ow * 4;
        for (x = 0; x < ow; x++) {
            int sx, sy;
            switch (o) {
            case 2: sx = w - 1 - x; sy = y; break;          /* 水平镜像 */
            case 3: sx = w - 1 - x; sy = h - 1 - y; break;  /* 旋转 180° */
            case 4: sx = x; sy = h - 1 - y; break;          /* 垂直镜像 */
            case 5: sx = y; sy = x; break;                    /* 转置 */
            case 6: sx = y; sy = h - 1 - x; break;          /* 顺时针 90° */
            case 7: sx = w - 1 - y; sy = h - 1 - x; break;  /* 反对角 */
            default: sx = w - 1 - y; sy = x; break;         /* 逆时针 90° */
            }
            memcpy(drow + x * 4, srcBits + (size_t)sy * w * 4 + sx * 4, 4);
        }
    }
    DeleteObject(src);
    if (outW) *outW = ow;
    if (outH) *outH = oh;
    return dst;
}

static UINT exif_orientation(IWICBitmapFrameDecode *frame)
{
    IWICMetadataQueryReader *qr = NULL;
    PROPVARIANT pv;
    UINT o = 1;
    static const wchar_t *paths[] = {
        L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}", L"/{ushort=274}", NULL
    };
    int i;
    PropVariantInit(&pv);
    if (FAILED(IWICBitmapFrameDecode_GetMetadataQueryReader(frame, &qr)) || !qr) return 1;
    for (i = 0; paths[i]; i++) {
        PropVariantClear(&pv);
        PropVariantInit(&pv);
        if (SUCCEEDED(IWICMetadataQueryReader_GetMetadataByName(qr, paths[i], &pv))) {
            if (pv.vt == VT_UI2) { o = pv.uiVal; break; }
            if (pv.vt == VT_UI4) { o = pv.ulVal; break; }
        }
    }
    PropVariantClear(&pv);
    release_unk((IUnknown *)qr);
    return (o >= 1 && o <= 8) ? o : 1;
}

static IWICBitmapSource *apply_orientation(IWICImagingFactory *fac, IWICBitmapSource *src, UINT o)
{
    WICBitmapTransformOptions opt = WICBitmapTransformRotate0;
    IWICBitmapFlipRotator *rot = NULL;
    IWICBitmapSource *out = NULL;
    switch (o) {
    case 2: opt = WICBitmapTransformFlipHorizontal; break;
    case 3: opt = WICBitmapTransformRotate180; break;
    case 4: opt = WICBitmapTransformFlipVertical; break;
    case 5: opt = (WICBitmapTransformOptions)(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal); break;
    case 6: opt = WICBitmapTransformRotate90; break;
    case 7: opt = (WICBitmapTransformOptions)(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal); break;
    case 8: opt = WICBitmapTransformRotate270; break;
    default: return src;
    }
    if (FAILED(IWICImagingFactory_CreateBitmapFlipRotator(fac, &rot))) return src;
    if (FAILED(IWICBitmapFlipRotator_Initialize(rot, src, opt))) {
        release_unk((IUnknown *)rot);
        return src;
    }
    out = (IWICBitmapSource *)rot;
    release_unk((IUnknown *)src);
    return out;
}

static HRESULT source_to_dib(IWICBitmapSource *src, HBITMAP *outBmp, int *outW, int *outH)
{
    UINT w = 0, h = 0;
    void *bits = NULL;
    HBITMAP bmp;
    UINT stride, size;
    HRESULT hr;
    IWICBitmapSource_GetSize(src, &w, &h);
    if (w == 0 || h == 0 || w > 20000 || h > 20000) return E_FAIL;
    bmp = make_dib((int)w, (int)h, &bits);
    if (!bmp) return E_OUTOFMEMORY;
    stride = w * 4;
    size = stride * h;
    hr = IWICBitmapSource_CopyPixels(src, NULL, stride, size, (BYTE *)bits);
    if (FAILED(hr)) {
        DeleteObject(bmp);
        return hr;
    }
    *outBmp = bmp;
    *outW = (int)w;
    *outH = (int)h;
    return S_OK;
}

static HRESULT finish_source(IWICImagingFactory *fac, IWICBitmapSource *src, int maxDim,
                             HBITMAP *bmp, int *w, int *h)
{
    IWICBitmapSource *cur = src;
    UINT sw = 0, sh = 0;
    HRESULT hr = S_OK;
    IWICBitmapScaler *scaler = NULL;
    IWICFormatConverter *conv = NULL;
    IWICBitmapSource_GetSize(cur, &sw, &sh);
    if (maxDim > 0 && (sw > (UINT)maxDim || sh > (UINT)maxDim)) {
        UINT nw, nh;
        if (sw >= sh) { nw = (UINT)maxDim; nh = (UINT)((unsigned __int64)sh * maxDim / sw); }
        else { nh = (UINT)maxDim; nw = (UINT)((unsigned __int64)sw * maxDim / sh); }
        if (nw < 1) nw = 1;
        if (nh < 1) nh = 1;
        if (SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(fac, &scaler)) &&
            SUCCEEDED(IWICBitmapScaler_Initialize(scaler, cur, nw, nh,
                     WICBitmapInterpolationModeCubic))) {
            release_unk((IUnknown *)cur);
            cur = (IWICBitmapSource *)scaler;
        } else {
            release_unk((IUnknown *)scaler);
            scaler = NULL;
        }
    }
    if (SUCCEEDED(IWICImagingFactory_CreateFormatConverter(fac, &conv)) &&
        SUCCEEDED(IWICFormatConverter_Initialize(conv, cur, &GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))) {
        hr = source_to_dib((IWICBitmapSource *)conv, bmp, w, h);
        release_unk((IUnknown *)conv);
        release_unk((IUnknown *)cur);
    } else {
        release_unk((IUnknown *)cur);
        release_unk((IUnknown *)conv);
        hr = E_FAIL;
    }
    return hr;
}

static HRESULT decoder_to_dib(IWICImagingFactory *fac, IWICBitmapDecoder *dec, int maxDim,
                              HBITMAP *bmp, int *w, int *h, int *origW, int *origH)
{
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapSource *thumb = NULL;
    IWICBitmapSource *src;
    UINT fw = 0, fh = 0, o;
    BOOL usingThumb = FALSE;
    HRESULT hr;
    if (FAILED(IWICBitmapDecoder_GetFrame(dec, 0, &frame)) || !frame) return E_FAIL;
    IWICBitmapFrameDecode_GetSize(frame, &fw, &fh);
    if (origW) *origW = (int)fw;
    if (origH) *origH = (int)fh;
    src = (IWICBitmapSource *)frame;
    o = exif_orientation(frame);
    /* 缩略图尺寸较小时优先使用文件内嵌缩略图，避免为 128px 预览解码整张大图 */
    if (maxDim > 0 && maxDim <= 512 &&
        SUCCEEDED(IWICBitmapDecoder_GetThumbnail(dec, &thumb)) && thumb) {
        UINT tw = 0, th = 0;
        IWICBitmapSource_GetSize(thumb, &tw, &th);
        if (tw >= (UINT)(maxDim / 2) && th >= (UINT)(maxDim / 2)) {
            src = thumb;
            usingThumb = TRUE;
        } else {
            release_unk((IUnknown *)thumb);
            thumb = NULL;
        }
    }
    if (o >= 2 && maxDim <= 0) src = apply_orientation(fac, src, o);
    hr = finish_source(fac, src, maxDim, bmp, w, h);
    if (usingThumb) release_unk((IUnknown *)frame);
    if (SUCCEEDED(hr) && o >= 2 && maxDim > 0 && bmp && *bmp) {
        int nw = w ? *w : 0, nh = h ? *h : 0;
        HBITMAP oriented = orient_small_dib(*bmp, nw, nh, o, &nw, &nh);
        if (oriented != *bmp) {
            *bmp = oriented;
            if (w) *w = nw;
            if (h) *h = nh;
        }
    }
    return hr;
}

static BOOL get_wic_size(const wchar_t *path, int *pw, int *ph)
{
    IWICImagingFactory *fac = wic_factory();
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    UINT w = 0, h = 0;
    if (!fac || !path) return FALSE;
    if (FAILED(IWICImagingFactory_CreateDecoderFromFilename(fac, path, NULL, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, &dec)) || !dec) return FALSE;
    if (FAILED(IWICBitmapDecoder_GetFrame(dec, 0, &frame)) || !frame) {
        release_unk((IUnknown *)dec);
        return FALSE;
    }
    IWICBitmapFrameDecode_GetSize(frame, &w, &h);
    release_unk((IUnknown *)frame);
    release_unk((IUnknown *)dec);
    if (w > 0 && h > 0) {
        if (pw) *pw = (int)w;
        if (ph) *ph = (int)h;
        return TRUE;
    }
    return FALSE;
}

static HBITMAP decode_wic_file(const wchar_t *path, int maxDim, int *w, int *h, int *ow, int *oh)
{
    IWICImagingFactory *fac = wic_factory();
    IWICBitmapDecoder *dec = NULL;
    HBITMAP bmp = NULL;
    HRESULT hr;
    if (!fac || !path) return NULL;
    hr = IWICImagingFactory_CreateDecoderFromFilename(fac, path, NULL, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnDemand, &dec);
    if (FAILED(hr) || !dec) return NULL;
    hr = decoder_to_dib(fac, dec, maxDim, &bmp, w, h, ow, oh);
    release_unk((IUnknown *)dec);
    if (FAILED(hr)) return NULL;
    return bmp;
}

static HBITMAP shell_thumbnail(const wchar_t *path, int size)
{
    IShellItemImageFactory *fac = NULL;
    HBITMAP hb = NULL;
    SIZE sz;
    if (!path) return NULL;
    if (FAILED(SHCreateItemFromParsingName(path, NULL, &IID_IShellItemImageFactory, (void **)&fac)) || !fac)
        return NULL;
    sz.cx = size;
    sz.cy = size;
    if (FAILED(fac->lpVtbl->GetImage(fac, sz, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hb))) hb = NULL;
    release_unk((IUnknown *)fac);
    return hb;
}

static HBITMAP decode_shell(const wchar_t *path, int maxDim, int *w, int *h)
{
    IWICImagingFactory *fac = wic_factory();
    HBITMAP shell = NULL, out = NULL;
    IWICBitmap *wb = NULL;
    IWICBitmapSource *src;
    int req = maxDim > 0 ? maxDim : 1024;
    if (req > 1024) req = 1024;
    if (req < 64) req = 64;
    shell = shell_thumbnail(path, req);
    if (!shell) return NULL;
    if (FAILED(IWICImagingFactory_CreateBitmapFromHBITMAP(fac, shell, NULL,
            WICBitmapUsePremultipliedAlpha, &wb)) || !wb) {
        DeleteObject(shell);
        return NULL;
    }
    src = (IWICBitmapSource *)wb;
    if (FAILED(finish_source(fac, src, maxDim, &out, w, h))) out = NULL;
    DeleteObject(shell);
    return out;
}

static void add_jpeg_candidate(__int64 *starts, __int64 *lengths, int *count,
                               __int64 start, __int64 len)
{
    int i, slot, smallest;
    if (len < 2048 || len > 134217728LL) return;
    if (*count < 8) {
        slot = (*count)++;
    } else {
        smallest = 0;
        for (i = 1; i < 8; i++) if (lengths[i] < lengths[smallest]) smallest = i;
        if (len <= lengths[smallest]) return;
        slot = smallest;
    }
    starts[slot] = start;
    lengths[slot] = len;
}

static HBITMAP decode_embedded(const wchar_t *path, int maxDim, int *w, int *h, int *ow, int *oh)
{
    FILE *f;
    BYTE *chunk;
    __int64 sz, pos = 0, curStart = -1;
    __int64 starts[8], lengths[8];
    int n = 0, k, last = -1;
    BOOL smallThumb = (maxDim > 0 && maxDim <= 320);
    __int64 scanLimit;
    HBITMAP result = NULL;
    IWICImagingFactory *fac = wic_factory();
    if (!fac) return NULL;
    f = _wfopen(path, L"rb");
    if (!f) return NULL;
    _fseeki64(f, 0, SEEK_END);
    sz = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    if (sz <= 4096 || sz > 536870912LL) { fclose(f); return NULL; }
    /* 缩略图只在文件前部寻找内嵌小预览，避免为 128px 缩略图扫描几十 MB 的 RAW */
    scanLimit = smallThumb ? 2097152LL : sz;
    if (scanLimit > sz) scanLimit = sz;
    chunk = (BYTE *)xmalloc(65536);
    for (;;) {
        size_t got = fread(chunk, 1, 65536, f);
        size_t i;
        if (!got) break;
        for (i = 0; i < got; i++) {
            int b = chunk[i];
            if (last == 0xFF) {
                if (b == 0xD8) {
                    if (curStart < 0) curStart = pos + (__int64)i - 1;
                } else if (b == 0xD9 && curStart >= 0) {
                    __int64 end = pos + (__int64)i + 1;
                    add_jpeg_candidate(starts, lengths, &n, curStart, end - curStart);
                    curStart = -1;
                }
            }
            last = b;
        }
        pos += (__int64)got;
        if (got < 65536 || pos >= scanLimit) break;
    }
    /* 缩略图优先尝试最小的内嵌 JPEG；预览则优先尝试最大的 */
    for (k = 0; k < n; k++) {
        int m, best;
        for (m = k + 1; m < n; m++) {
            best = k;
            if (smallThumb ? (lengths[m] < lengths[best]) : (lengths[m] > lengths[best])) {
                __int64 ts = starts[k], tl = lengths[k];
                starts[k] = starts[m]; lengths[k] = lengths[m];
                starts[m] = ts; lengths[m] = tl;
            }
        }
    }
    for (k = 0; k < n; k++) {
        BYTE *data;
        IWICStream *stream = NULL;
        IWICBitmapDecoder *dec = NULL;
        if (lengths[k] <= 0) continue;
        data = (BYTE *)xmalloc((size_t)lengths[k]);
        _fseeki64(f, starts[k], SEEK_SET);
        if (fread(data, 1, (size_t)lengths[k], f) != (size_t)lengths[k]) {
            free(data);
            continue;
        }
        if (SUCCEEDED(IWICImagingFactory_CreateStream(fac, &stream)) &&
            SUCCEEDED(IWICStream_InitializeFromMemory(stream, data, (DWORD)lengths[k]))) {
            if (SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(fac, (IStream *)stream, NULL,
                    WICDecodeMetadataCacheOnDemand, &dec)) && dec) {
                if (SUCCEEDED(decoder_to_dib(fac, dec, maxDim, &result, w, h, ow, oh))) {
                    release_unk((IUnknown *)dec);
                    release_unk((IUnknown *)stream);
                    free(data);
                    break;
                }
                release_unk((IUnknown *)dec);
            }
        }
        release_unk((IUnknown *)stream);
        free(data);
        result = NULL;
    }
    free(chunk);
    fclose(f);
    return result;
}

static HBITMAP decode_any_to_dib(const wchar_t *path, int maxDim, int *w, int *h, int *ow, int *oh)
{
    HBITMAP bmp;
    wchar_t ext[32];
    if (!path || !path[0]) return NULL;
    bmp = decode_wic_file(path, maxDim, w, h, ow, oh);
    if (bmp) return bmp;
    path_ext_of(path, ext, 32);
    if (ext_group(ext) == 2 || ext_group(ext) == 4 || !_wcsicmp(ext, L"ai")) {
        bmp = decode_embedded(path, maxDim, w, h, ow, oh);
        if (bmp) return bmp;
    }
    return decode_shell(path, maxDim, w, h);
}

/* ------------------------- 磁盘缓存 ------------------------- */

static void cache_file_for(const wchar_t *path, int bucket, wchar_t *out, int cap)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    unsigned __int64 h;
    memset(&fad, 0, sizeof(fad));
    GetFileAttributesExW(path, GetFileExInfoStandard, &fad);
    h = hash_path(path);
    h ^= ((unsigned __int64)fad.ftLastWriteTime.dwHighDateTime << 32) | fad.ftLastWriteTime.dwLowDateTime;
    h *= 1099511628211ULL;
    h ^= ((unsigned __int64)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    h *= 1099511628211ULL;
    h ^= (unsigned __int64)bucket;
    h *= 1099511628211ULL;
    StringCchPrintfW(out, cap, L"%s\\%016I64X_%d.png", g.cacheDir, h, bucket);
}

static BOOL save_png(HBITMAP bmp, const wchar_t *file)
{
    IWICImagingFactory *fac = wic_factory();
    IWICBitmap *wb = NULL;
    IWICFormatConverter *conv = NULL;
    IWICStream *stream = NULL;
    IWICBitmapEncoder *enc = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    IPropertyBag2 *props = NULL;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    UINT w, h;
    BOOL ok = FALSE;
    if (!fac) return FALSE;
    if (FAILED(IWICImagingFactory_CreateBitmapFromHBITMAP(fac, bmp, NULL,
            WICBitmapUsePremultipliedAlpha, &wb)) || !wb) return FALSE;
    IWICBitmap_GetSize(wb, &w, &h);
    if (FAILED(IWICImagingFactory_CreateFormatConverter(fac, &conv))) goto done;
    if (FAILED(IWICFormatConverter_Initialize(conv, (IWICBitmapSource *)wb, &GUID_WICPixelFormat32bppBGRA,
            WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))) goto done;
    if (FAILED(IWICImagingFactory_CreateStream(fac, &stream))) goto done;
    if (FAILED(IWICStream_InitializeFromFilename(stream, file, GENERIC_WRITE))) goto done;
    if (FAILED(IWICImagingFactory_CreateEncoder(fac, &GUID_ContainerFormatPng, NULL, &enc)) || !enc) goto done;
    if (FAILED(IWICBitmapEncoder_Initialize(enc, (IStream *)stream, WICBitmapEncoderNoCache))) goto done;
    if (FAILED(IWICBitmapEncoder_CreateNewFrame(enc, &frame, &props)) || !frame) goto done;
    if (FAILED(IWICBitmapFrameEncode_Initialize(frame, props))) goto done;
    if (FAILED(IWICBitmapFrameEncode_SetSize(frame, w, h))) goto done;
    if (FAILED(IWICBitmapFrameEncode_SetPixelFormat(frame, &fmt))) {
        WICPixelFormatGUID fmt24 = GUID_WICPixelFormat24bppBGR;
        IWICFormatConverter *conv24 = NULL;
        if (FAILED(IWICImagingFactory_CreateFormatConverter(fac, &conv24))) goto done;
        if (FAILED(IWICFormatConverter_Initialize(conv24, (IWICBitmapSource *)wb, &GUID_WICPixelFormat24bppBGR,
                WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom))) {
            release_unk((IUnknown *)conv24);
            goto done;
        }
        release_unk((IUnknown *)conv);
        conv = conv24;
        if (FAILED(IWICBitmapFrameEncode_SetPixelFormat(frame, &fmt24))) goto done;
    }
    if (FAILED(IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)conv, NULL))) goto done;
    if (FAILED(IWICBitmapFrameEncode_Commit(frame))) goto done;
    if (FAILED(IWICBitmapEncoder_Commit(enc))) goto done;
    ok = TRUE;
done:
    release_unk((IUnknown *)frame);
    release_unk((IUnknown *)props);
    release_unk((IUnknown *)enc);
    release_unk((IUnknown *)stream);
    release_unk((IUnknown *)conv);
    release_unk((IUnknown *)wb);
    return ok;
}

/* ------------------------- 内存缓存 ------------------------- */

/* 与 _wcsicmp 一致的忽略大小写哈希 */
static unsigned path_hash_ci(const wchar_t *s)
{
    unsigned h = 2166136261u;
    if (!s) return 0;
    while (*s) {
        wchar_t c = *s++;
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + (L'a' - L'A'));
        h ^= (unsigned)(c & 0xFFFFu);
        h *= 16777619u;
    }
    return h;
}

static ThumbCacheEntry *cache_find(const wchar_t *path, int bucket)
{
    int i;
    unsigned h = path_hash_ci(path);
    for (i = 0; i < s_cacheCount; i++) {
        if (s_cache[i].bucket != bucket || s_cache[i].hash != h) continue;
        if (_wcsicmp(s_cache[i].path, path) == 0) {
            s_cache[i].lastUse = ++s_useTick;
            return &s_cache[i];
        }
    }
    return NULL;
}

static void cache_put(const wchar_t *path, int bucket, HBITMAP bmp, int w, int h)
{
    int i, slot;
    size_t need;
    if (!bmp || !path) return;
    if (cache_find(path, bucket)) { DeleteObject(bmp); return; }
    need = (size_t)(w > 0 ? w : bucket) * (size_t)(h > 0 ? h : bucket) * 4u;
    if (need > THUMB_CACHE_BUDGET) { DeleteObject(bmp); return; }
    while (s_cacheCount > 0 && (s_cacheCount >= THUMB_CACHE_MAX || s_cacheBytes + need > THUMB_CACHE_BUDGET)) {
        int lru = 0;
        unsigned best = 0xFFFFFFFFu;
        for (i = 0; i < s_cacheCount; i++) {
            if (s_cache[i].lastUse < best) { best = s_cache[i].lastUse; lru = i; }
        }
        if (s_cache[lru].bmp) DeleteObject(s_cache[lru].bmp);
        if (s_cache[lru].w > 0) {
            size_t bytes = (size_t)s_cache[lru].w * (size_t)s_cache[lru].h * 4u;
            if (bytes <= s_cacheBytes) s_cacheBytes -= bytes;
            else s_cacheBytes = 0;
        }
        free(s_cache[lru].path);
        memmove(&s_cache[lru], &s_cache[lru + 1],
                (size_t)(s_cacheCount - lru - 1) * sizeof(ThumbCacheEntry));
        s_cacheCount--;
    }
    slot = s_cacheCount++;
    s_cache[slot].path = xwcsdup(path);
    s_cache[slot].bucket = bucket;
    s_cache[slot].bmp = bmp;
    s_cache[slot].w = w;
    s_cache[slot].h = h;
    s_cache[slot].lastUse = ++s_useTick;
    s_cache[slot].hash = path_hash_ci(path);
    s_cacheBytes += need;
}

void image_clear_memory(void)
{
    int i;
    for (i = 0; i < s_cacheCount; i++) {
        if (s_cache[i].bmp) DeleteObject(s_cache[i].bmp);
        free(s_cache[i].path);
    }
    memset(s_cache, 0, sizeof(s_cache));
    s_cacheCount = 0;
    s_cacheBytes = 0;
}

void image_reset_states(void)
{
    int i;
    for (i = 0; i < g.fileCount; i++) g.files[i].thumbState = 0;
}

int image_cache_count(void) { return s_cacheCount; }

/* ------------------------- 队列与线程 ------------------------- */

static BOOL queue_push(ThumbJob *job)
{
    EnterCriticalSection(&s_lock);
    if (s_jobCount >= THUMB_QUEUE_MAX) {
        LeaveCriticalSection(&s_lock);
        free(job->path);
        free(job);
        return FALSE;
    }
    job->next = NULL;
    if (s_tail) s_tail->next = job;
    else s_head = job;
    s_tail = job;
    s_jobCount++;
    LeaveCriticalSection(&s_lock);
    SetEvent(s_jobEvent);
    return TRUE;
}

static ThumbJob *queue_pop(void)
{
    ThumbJob *job = NULL;
    EnterCriticalSection(&s_lock);
    job = s_head;
    if (job) {
        s_head = job->next;
        if (!s_head) s_tail = NULL;
        s_jobCount--;
    }
    LeaveCriticalSection(&s_lock);
    return job;
}

/* 切换文件夹/刷新时丢弃尚未开始的缩略图任务，避免旧任务占用线程拖慢新列表 */
void image_thumb_cancel(void)
{
    ThumbJob *job;
    if (!s_lockInit) return;
    EnterCriticalSection(&s_lock);
    job = s_head;
    s_head = s_tail = NULL;
    s_jobCount = 0;
    LeaveCriticalSection(&s_lock);
    while (job) {
        ThumbJob *next = job->next;
        free(job->path);
        free(job);
        job = next;
    }
}

static DWORD WINAPI thumb_worker(LPVOID param)
{
    (void)param;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    for (;;) {
        HANDLE events[2];
        DWORD wait;
        ThumbJob *job;
        ThumbResult *res;
        wchar_t cacheFile[PB_MAX_PATH];
        HBITMAP bmp = NULL;
        int w = 0, h = 0, ow = 0, oh = 0;
        events[0] = s_stopEvent;
        events[1] = s_jobEvent;
        wait = WaitForMultipleObjects(2, events, FALSE, INFINITE);
        if (wait == WAIT_OBJECT_0) break;
        if (wait != WAIT_OBJECT_0 + 1) continue;
        job = queue_pop();
        if (!job) continue;
        if (s_stop) { free(job->path); free(job); break; }
        {
            BOOL more;
            EnterCriticalSection(&s_lock);
            more = s_jobCount > 0;
            LeaveCriticalSection(&s_lock);
            if (more) SetEvent(s_jobEvent);
        }
        cache_file_for(job->path, job->size, cacheFile, PB_MAX_PATH);
        if (file_exists_w(cacheFile)) {
            wchar_t ext[32];
            bmp = decode_wic_file(cacheFile, 0, &w, &h, NULL, NULL);
            if (bmp) {
                path_ext_of(job->path, ext, 32);
                if (ext_group(ext) != 2 && ext_group(ext) != 4 &&
                    _wcsicmp(ext, L"pdf") != 0 && _wcsicmp(ext, L"ai") != 0 &&
                    !is_video_ext(ext)) {
                    get_wic_size(job->path, &ow, &oh);
                }
            }
        }
        if (!bmp) {
            bmp = decode_any_to_dib(job->path, job->size, &w, &h, &ow, &oh);
            if (bmp) {
                ensure_dir_w(g.cacheDir);
                save_png(bmp, cacheFile);
            }
        }
        res = (ThumbResult *)xcalloc(sizeof(ThumbResult));
        res->path = job->path;
        res->itemIndex = job->itemIndex;
        res->size = job->size;
        res->gen = job->gen;
        res->bmp = bmp;
        res->w = w;
        res->h = h;
        res->pixW = ow ? ow : w;
        res->pixH = oh ? oh : h;
        res->ok = bmp ? 1 : 0;
        free(job);
        if (g.hwnd) PostMessageW(g.hwnd, WM_APP_THUMB, 0, (LPARAM)res);
        else { if (res->bmp) DeleteObject(res->bmp); free(res->path); free(res); }
        if (s_stop) break;
    }
    if (t_wic) { release_unk((IUnknown *)t_wic); t_wic = NULL; }
    CoUninitialize();
    return 0;
}

static void preview_queue_push(PreviewJob *job)
{
    EnterCriticalSection(&s_pvLock);
    if (s_pvCount >= PREVIEW_QUEUE_MAX) {
        PreviewJob *old = s_pvHead;
        if (old) {
            s_pvHead = old->next;
            if (!s_pvHead) s_pvTail = NULL;
            s_pvCount--;
            free(old->path);
            free(old);
        }
    }
    if (job->slot >= 0) {
        /* 用户当前选中的图片优先解码，预热任务排在后面 */
        job->next = s_pvHead;
        s_pvHead = job;
        if (!s_pvTail) s_pvTail = job;
    } else {
        job->next = NULL;
        if (s_pvTail) s_pvTail->next = job;
        else s_pvHead = job;
        s_pvTail = job;
    }
    s_pvCount++;
    LeaveCriticalSection(&s_pvLock);
    SetEvent(s_pvEvent);
}

static PreviewJob *preview_queue_pop(void)
{
    PreviewJob *job;
    EnterCriticalSection(&s_pvLock);
    job = s_pvHead;
    if (job) {
        s_pvHead = job->next;
        if (!s_pvHead) s_pvTail = NULL;
        s_pvCount--;
    }
    LeaveCriticalSection(&s_pvLock);
    return job;
}

static DWORD WINAPI preview_worker(LPVOID param)
{
    (void)param;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    for (;;) {
        HANDLE events[2];
        DWORD wait;
        PreviewJob *job;
        PreviewResult *res;
        HBITMAP bmp = NULL;
        int w = 0, h = 0, ow = 0, oh = 0;
        events[0] = s_pvStopEvent;
        events[1] = s_pvEvent;
        wait = WaitForMultipleObjects(2, events, FALSE, INFINITE);
        if (wait == WAIT_OBJECT_0) break;
        if (wait != WAIT_OBJECT_0 + 1) continue;
        job = preview_queue_pop();
        if (!job) continue;
        if (s_pvStop) { free(job->path); free(job); break; }
        {
            BOOL more;
            EnterCriticalSection(&s_pvLock);
            more = s_pvCount > 0;
            LeaveCriticalSection(&s_pvLock);
            if (more) SetEvent(s_pvEvent);
        }
        if (job->maxDim > 0) {
            bmp = decode_any_to_dib(job->path, job->maxDim, &w, &h, &ow, &oh);
        }
        res = (PreviewResult *)xcalloc(sizeof(PreviewResult));
        res->path = xwcsdup(job->path);
        res->bmp = bmp;
        res->w = w;
        res->h = h;
        res->slot = job->slot;
        res->gen = job->gen;
        res->ok = bmp ? 1 : 0;
        free(job->path);
        free(job);
        if (g.hwnd) PostMessageW(g.hwnd, WM_APP_PREVIEW, 0, (LPARAM)res);
        else {
            if (res->bmp) DeleteObject(res->bmp);
            free(res->path);
            free(res);
        }
        if (s_pvStop) break;
    }
    if (t_wic) { release_unk((IUnknown *)t_wic); t_wic = NULL; }
    CoUninitialize();
    return 0;
}

void image_preview_request(const wchar_t *path, int maxDim, int slot, unsigned gen)
{
    PreviewJob *job;
    if (!path || !s_pvEvent) return;
    job = (PreviewJob *)xcalloc(sizeof(PreviewJob));
    job->path = xwcsdup(path);
    job->maxDim = maxDim;
    job->slot = slot;
    job->gen = gen;
    preview_queue_push(job);
}

void image_preview_cancel(void)
{
    PreviewJob *job;
    if (!s_pvLockInit) return;
    EnterCriticalSection(&s_pvLock);
    job = s_pvHead;
    s_pvHead = s_pvTail = NULL;
    s_pvCount = 0;
    LeaveCriticalSection(&s_pvLock);
    while (job) {
        PreviewJob *next = job->next;
        free(job->path);
        free(job);
        job = next;
    }
}

void image_handle_result(WPARAM wp, LPARAM lp)
{
    ThumbResult *res = (ThumbResult *)lp;
    (void)wp;
    if (!res) return;
    if (res->gen != g.gen) {
        if (res->bmp) DeleteObject(res->bmp);
        free(res->path);
        free(res);
        return;
    }
    if (res->ok && res->bmp) {
        cache_put(res->path, res->size, res->bmp, res->w, res->h);
        if (res->itemIndex >= 0 && res->itemIndex < g.fileCount &&
            _wcsicmp(g.files[res->itemIndex].path, res->path) == 0) {
            wchar_t ext[32];
            g.files[res->itemIndex].thumbState = 2;
            path_ext_of(res->path, ext, 32);
            if (!(ext_group(ext) == 2 || ext_group(ext) == 4 || ext_group(ext) == 5 ||
                  _wcsicmp(ext, L"ai") == 0 || is_video_ext(ext))) {
                if (res->pixW > 0) g.files[res->itemIndex].pixW = res->pixW;
                if (res->pixH > 0) g.files[res->itemIndex].pixH = res->pixH;
            }
        }
    } else {
        if (res->itemIndex >= 0 && res->itemIndex < g.fileCount &&
            _wcsicmp(g.files[res->itemIndex].path, res->path) == 0) {
            g.files[res->itemIndex].thumbState = 3;
        }
    }
    view_invalidate_path(res->path);
    free(res->path);
    free(res);
}

HBITMAP image_get_thumb(FileEntry *fe, int size, int *pw, int *ph)
{
    ThumbCacheEntry *ce;
    int bucket = ((size + 31) / 32) * 32;
    if (!fe || fe->isDir || !fe->path[0]) return NULL;
    if (bucket < 64) bucket = 64;
    if (bucket > 512) bucket = 512;
    ce = cache_find(fe->path, bucket);
    if (ce) {
        if (pw) *pw = ce->w;
        if (ph) *ph = ce->h;
        return ce->bmp;
    }
    if (fe->thumbState == 1) return NULL;
    if (fe->thumbState == 2) fe->thumbState = 0;
    if (fe->thumbState == 0) {
        ThumbJob *job = (ThumbJob *)xcalloc(sizeof(ThumbJob));
        job->path = xwcsdup(fe->path);
        job->itemIndex = (int)(fe - g.files);
        job->size = bucket;
        job->gen = g.gen;
        fe->thumbState = 1;
        if (!queue_push(job)) fe->thumbState = 0;
    }
    return NULL;
}

void image_purge_disk_cache(void)
{
    wchar_t pattern[PB_MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    path_join(pattern, PB_MAX_PATH, g.cacheDir, L"*.png");
    h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            wchar_t full[PB_MAX_PATH];
            path_join(full, PB_MAX_PATH, g.cacheDir, fd.cFileName);
            DeleteFileW(full);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    image_clear_memory();
    image_reset_states();
}

HBITMAP image_load_full(const wchar_t *path, int maxDim, int *pw, int *ph)
{
    int w = 0, h = 0, ow = 0, oh = 0;
    HBITMAP bmp;
    wchar_t ext[32];
    if (!path || !path[0]) return NULL;
    path_ext_of(path, ext, 32);
    if (!is_image_ext(ext) && !is_video_ext(ext)) return NULL;
    bmp = decode_any_to_dib(path, maxDim, &w, &h, &ow, &oh);
    if (pw) *pw = w;
    if (ph) *ph = h;
    return bmp;
}

HBITMAP image_load_thumb_cache(const wchar_t *path, int size, int *pw, int *ph)
{
    wchar_t file[PB_MAX_PATH];
    int bucket = ((size + 31) / 32) * 32;
    if (!path || !path[0]) return NULL;
    if (bucket < 64) bucket = 64;
    if (bucket > 512) bucket = 512;
    cache_file_for(path, bucket, file, PB_MAX_PATH);
    if (!file_exists_w(file)) return NULL;
    return decode_wic_file(file, 0, pw, ph, NULL, NULL);
}

HBITMAP image_load_quick(const wchar_t *path, int maxDim, int *pw, int *ph)
{
    IWICImagingFactory *fac = wic_factory();
    IWICBitmapDecoder *dec = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapSource *thumb = NULL;
    HBITMAP bmp = NULL;
    int w = 0, h = 0;
    if (!fac || !path || !path[0]) return NULL;
    if (FAILED(IWICImagingFactory_CreateDecoderFromFilename(fac, path, NULL, GENERIC_READ,
              WICDecodeMetadataCacheOnDemand, &dec)) || !dec) return NULL;
    if (SUCCEEDED(IWICBitmapDecoder_GetFrame(dec, 0, &frame)) && frame) {
        if (SUCCEEDED(IWICBitmapFrameDecode_GetThumbnail(frame, &thumb)) && thumb) {
            if (FAILED(finish_source(fac, thumb, maxDim, &bmp, &w, &h))) bmp = NULL;
        }
        release_unk((IUnknown *)frame);
    }
    release_unk((IUnknown *)dec);
    if (bmp) {
        if (pw) *pw = w;
        if (ph) *ph = h;
    }
    return bmp;
}

void image_free(HBITMAP bmp)
{
    if (bmp) DeleteObject(bmp);
}

void image_init(void)
{
    if (!s_lockInit) {
        InitializeCriticalSection(&s_lock);
        s_lockInit = 1;
    }
    s_stop = 0;
    s_jobEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    s_stopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_head = s_tail = NULL;
    s_jobCount = 0;
    {
        int i;
        for (i = 0; i < THUMB_THREADS; i++) {
            s_threads[i] = CreateThread(NULL, 0, thumb_worker, NULL, 0, NULL);
        }
    }
    if (!s_pvLockInit) {
        InitializeCriticalSection(&s_pvLock);
        s_pvLockInit = TRUE;
    }
    s_pvStop = 0;
    s_pvHead = s_pvTail = NULL;
    s_pvCount = 0;
    s_pvEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    s_pvStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    {
        int i;
        for (i = 0; i < PREVIEW_THREADS; i++) {
            s_pvThreads[i] = CreateThread(NULL, 0, preview_worker, NULL, 0, NULL);
        }
    }
    memset(s_cache, 0, sizeof(s_cache));
    s_cacheCount = 0;
}

void image_shutdown(void)
{
    int i;
    BOOL allCreated = TRUE;
    DWORD wait = WAIT_FAILED;
    s_stop = 1;
    if (s_stopEvent) SetEvent(s_stopEvent);
    for (i = 0; i < THUMB_THREADS; i++) {
        if (!s_threads[i]) allCreated = FALSE;
    }
    if (allCreated) wait = WaitForMultipleObjects(THUMB_THREADS, s_threads, TRUE, 1200);
    for (i = 0; i < THUMB_THREADS; i++) {
        if (s_threads[i]) {
            CloseHandle(s_threads[i]);
            s_threads[i] = NULL;
        }
    }
    if (wait == WAIT_OBJECT_0) {
        if (s_jobEvent) { CloseHandle(s_jobEvent); s_jobEvent = NULL; }
        if (s_stopEvent) { CloseHandle(s_stopEvent); s_stopEvent = NULL; }
        EnterCriticalSection(&s_lock);
        while (s_head) {
            ThumbJob *j = s_head;
            s_head = j->next;
            free(j->path);
            free(j);
        }
        s_tail = NULL;
        s_jobCount = 0;
        LeaveCriticalSection(&s_lock);
    }
    {
        BOOL pvAll = TRUE;
        DWORD pvWait = WAIT_FAILED;
        s_pvStop = 1;
        if (s_pvStopEvent) SetEvent(s_pvStopEvent);
        for (i = 0; i < PREVIEW_THREADS; i++) if (!s_pvThreads[i]) pvAll = FALSE;
        if (pvAll) pvWait = WaitForMultipleObjects(PREVIEW_THREADS, s_pvThreads, TRUE, 800);
        for (i = 0; i < PREVIEW_THREADS; i++) {
            if (s_pvThreads[i]) {
                CloseHandle(s_pvThreads[i]);
                s_pvThreads[i] = NULL;
            }
        }
        if (pvWait == WAIT_OBJECT_0) {
            if (s_pvEvent) { CloseHandle(s_pvEvent); s_pvEvent = NULL; }
            if (s_pvStopEvent) { CloseHandle(s_pvStopEvent); s_pvStopEvent = NULL; }
            image_preview_cancel();
        }
    }
    image_clear_memory();
    if (t_wic) { release_unk((IUnknown *)t_wic); t_wic = NULL; }
}

BOOL image_decode_test(const wchar_t *path, int *w, int *h)
{
    int a = 0, b = 0;
    HBITMAP bmp = image_load_full(path, 2048, &a, &b);
    if (!bmp) return FALSE;
    DeleteObject(bmp);
    if (w) *w = a;
    if (h) *h = b;
    return a > 0 && b > 0;
}

BOOL image_encode_test(const wchar_t *path)
{
    void *bits = NULL;
    int x, y;
    HBITMAP bmp = make_dib(128, 96, &bits);
    BOOL ok;
    if (!bmp || !bits) return FALSE;
    for (y = 0; y < 96; y++) {
        unsigned char *row = (unsigned char *)bits + (size_t)y * 128 * 4;
        for (x = 0; x < 128; x++) {
            row[x * 4 + 0] = (unsigned char)(x * 2);
            row[x * 4 + 1] = (unsigned char)(y * 2);
            row[x * 4 + 2] = 120;
            row[x * 4 + 3] = 255;
        }
    }
    ok = save_png(bmp, path);
    DeleteObject(bmp);
    return ok;
}
