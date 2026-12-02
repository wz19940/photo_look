#include "app.h"
#include <propkey.h>
#include <propvarutil.h>

static const PROPERTYKEY kDateTaken = INIT_PKEY_Photo_DateTaken;
static const PROPERTYKEY kDateEncoded = INIT_PKEY_Media_DateEncoded;
static const PROPERTYKEY kCameraMake = INIT_PKEY_Photo_CameraManufacturer;
static const PROPERTYKEY kCameraModel = INIT_PKEY_Photo_CameraModel;
static const PROPERTYKEY kLens = INIT_PKEY_Photo_LensModel;
static const PROPERTYKEY kFNumber = INIT_PKEY_Photo_FNumber;
static const PROPERTYKEY kExposure = INIT_PKEY_Photo_ExposureTime;
static const PROPERTYKEY kIso = INIT_PKEY_Photo_ISOSpeed;
static const PROPERTYKEY kFocal = INIT_PKEY_Photo_FocalLength;
static const PROPERTYKEY kDuration = INIT_PKEY_Media_Duration;
static const PROPERTYKEY kVideoW = INIT_PKEY_Video_FrameWidth;
static const PROPERTYKEY kVideoH = INIT_PKEY_Video_FrameHeight;

typedef struct {
    wchar_t path[PB_MAX_PATH];
    MediaInfo info;
    unsigned use;
} MIEntry;

#define MI_CACHE 48
static MIEntry s_mi[MI_CACHE];
static int s_miCount = 0;
static unsigned s_miTick = 0;

static BOOL prop_string(IPropertyStore *store, const PROPERTYKEY *key,
                        wchar_t *out, int cap)
{
    PROPVARIANT v;
    BOOL ok = FALSE;
    if (!store || !key || !out || cap <= 0) return FALSE;
    out[0] = 0;
    memset(&v, 0, sizeof(v));
    if (FAILED(IPropertyStore_GetValue(store, key, &v))) return FALSE;
    if (v.vt == VT_LPWSTR && v.pwszVal) {
        str_copy(out, cap, v.pwszVal);
        ok = out[0] != 0;
    } else if (v.vt == VT_BSTR && v.bstrVal) {
        str_copy(out, cap, v.bstrVal);
        ok = out[0] != 0;
    } else if (v.vt != VT_EMPTY) {
        if (SUCCEEDED(PropVariantToString(&v, out, (UINT)cap))) ok = out[0] != 0;
    }
    PropVariantClear(&v);
    return ok;
}

static BOOL prop_double(IPropertyStore *store, const PROPERTYKEY *key, double *out)
{
    PROPVARIANT v;
    double d = 0.0;
    BOOL ok = FALSE;
    if (!store || !key || !out) return FALSE;
    memset(&v, 0, sizeof(v));
    if (FAILED(IPropertyStore_GetValue(store, key, &v))) return FALSE;
    if (v.vt == VT_R8) { d = v.dblVal; ok = TRUE; }
    else if (v.vt == VT_UI4) { d = (double)v.ulVal; ok = TRUE; }
    else if (v.vt == VT_I4) { d = (double)v.lVal; ok = TRUE; }
    else if (v.vt == VT_UI8) { d = (double)v.uhVal.QuadPart; ok = TRUE; }
    else if (SUCCEEDED(PropVariantToDouble(&v, &d))) ok = TRUE;
    PropVariantClear(&v);
    if (ok) *out = d;
    return ok;
}

static BOOL prop_u32(IPropertyStore *store, const PROPERTYKEY *key, unsigned *out)
{
    PROPVARIANT v;
    unsigned n = 0;
    BOOL ok = FALSE;
    if (!store || !key || !out) return FALSE;
    memset(&v, 0, sizeof(v));
    if (FAILED(IPropertyStore_GetValue(store, key, &v))) return FALSE;
    if (v.vt == VT_UI4) { n = v.ulVal; ok = TRUE; }
    else if (v.vt == VT_UI2) { n = v.uiVal; ok = TRUE; }
    else if (v.vt == VT_I4 && v.lVal > 0) { n = (unsigned)v.lVal; ok = TRUE; }
    else if (SUCCEEDED(PropVariantToUInt32(&v, &n))) ok = TRUE;
    PropVariantClear(&v);
    if (ok) *out = n;
    return ok;
}

static BOOL prop_u64(IPropertyStore *store, const PROPERTYKEY *key, unsigned __int64 *out)
{
    PROPVARIANT v;
    unsigned __int64 n = 0;
    BOOL ok = FALSE;
    if (!store || !key || !out) return FALSE;
    memset(&v, 0, sizeof(v));
    if (FAILED(IPropertyStore_GetValue(store, key, &v))) return FALSE;
    if (v.vt == VT_UI8) { n = v.uhVal.QuadPart; ok = TRUE; }
    else if (v.vt == VT_I8 && v.hVal.QuadPart > 0) { n = (unsigned __int64)v.hVal.QuadPart; ok = TRUE; }
    else if (SUCCEEDED(PropVariantToUInt64(&v, &n))) ok = TRUE;
    PropVariantClear(&v);
    if (ok) *out = n;
    return ok;
}

static BOOL prop_time(IPropertyStore *store, const PROPERTYKEY *key, FILETIME *out)
{
    PROPVARIANT v;
    FILETIME ft;
    BOOL ok = FALSE;
    if (!store || !key || !out) return FALSE;
    memset(&v, 0, sizeof(v));
    memset(&ft, 0, sizeof(ft));
    if (FAILED(IPropertyStore_GetValue(store, key, &v))) return FALSE;
    if (v.vt == VT_FILETIME) {
        ft = v.filetime;
        ok = (ft.dwLowDateTime || ft.dwHighDateTime);
    } else if (v.vt != VT_EMPTY && SUCCEEDED(PropVariantToFileTime(&v, PSTF_UTC, &ft))) {
        ok = (ft.dwLowDateTime || ft.dwHighDateTime);
    }
    PropVariantClear(&v);
    if (ok) *out = ft;
    return ok;
}

static void fill_info(const wchar_t *path, MediaInfo *info)
{
    IPropertyStore *store = NULL;
    wchar_t make[96] = { 0 }, model[96] = { 0 };
    unsigned n = 0;
    unsigned __int64 u64 = 0;
    double d = 0.0;

    if (FAILED(SHGetPropertyStoreFromParsingName(path, NULL, GPS_DEFAULT,
              &IID_IPropertyStore, (void **)&store)) || !store) {
        return;
    }
    if (prop_time(store, &kDateTaken, &info->taken)) info->hasTaken = 1;
    else if (prop_time(store, &kDateEncoded, &info->taken)) info->hasTaken = 1;

    prop_string(store, &kCameraMake, make, 96);
    prop_string(store, &kCameraModel, model, 96);
    if (make[0] && model[0]) {
        if (_wcsnicmp(model, make, lstrlenW(make)) == 0) str_copy(info->camera, 160, model);
        else StringCchPrintfW(info->camera, 160, L"%s %s", make, model);
    } else if (model[0]) {
        str_copy(info->camera, 160, model);
    } else if (make[0]) {
        str_copy(info->camera, 160, make);
    }
    prop_string(store, &kLens, info->lens, 96);

    if (prop_double(store, &kFNumber, &d) && d > 0.0) {
        info->hasFNumber = 1;
        info->fNumber = d;
    }
    if (prop_double(store, &kExposure, &d) && d > 0.0) {
        info->hasExposure = 1;
        info->exposure = d;
    }
    if (prop_u32(store, &kIso, &n) && n > 0) {
        info->hasIso = 1;
        info->iso = n;
    }
    if (prop_double(store, &kFocal, &d) && d > 0.0) {
        info->hasFocal = 1;
        info->focal = d;
    }
    if (prop_u64(store, &kDuration, &u64) && u64 > 0) {
        info->hasDuration = 1;
        info->duration = (LONGLONG)u64;
    }
    {
        unsigned vw = 0, vh = 0;
        if (prop_u32(store, &kVideoW, &vw) && prop_u32(store, &kVideoH, &vh) &&
            vw > 0 && vh > 0) {
            info->hasVideoSize = 1;
            info->videoW = (int)vw;
            info->videoH = (int)vh;
        }
    }
    IPropertyStore_Release(store);
}

const MediaInfo *media_info_get(const wchar_t *path)
{
    int i, slot = -1;
    unsigned best = 0xFFFFFFFFu;
    if (!path || !path[0]) return NULL;
    for (i = 0; i < s_miCount; i++) {
        if (_wcsicmp(s_mi[i].path, path) == 0) {
            s_mi[i].use = ++s_miTick;
            return &s_mi[i].info;
        }
    }
    if (s_miCount < MI_CACHE) {
        slot = s_miCount++;
    } else {
        for (i = 0; i < s_miCount; i++) {
            if (s_mi[i].use < best) { best = s_mi[i].use; slot = i; }
        }
    }
    if (slot < 0) return NULL;
    memset(&s_mi[slot], 0, sizeof(s_mi[slot]));
    str_copy(s_mi[slot].path, PB_MAX_PATH, path);
    s_mi[slot].use = ++s_miTick;
    fill_info(path, &s_mi[slot].info);
    return &s_mi[slot].info;
}
