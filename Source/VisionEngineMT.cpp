#include <windows.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <math.h>
#include <vector>
#include <string>

#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include "ReadBarcode.h"
#include "VisionEngineMT.h"

// stb_image: carga de imagenes para el modo archivo (unica unidad del proceso)
#define STB_IMAGE_IMPLEMENTATION
#include "../Include/stb_image.h"

#define VISION_STATE_STOPPED         0
#define VISION_STATE_RUNNING       1
#define VISION_STATE_NO_CAMERA  2

// ======================================================
// UTIL
// ======================================================
unsigned int __stdcall BeepThread(void*)
{
    Beep(1000, 120);
    return 0;
}

inline unsigned char clamp(int v)
{
    if(v < 0) return 0;
    if(v > 255) return 255;
    return (unsigned char)v;
}

// Guarda un BMP 24 bits top-down. `stride` es el tamano de fila en bytes
// (multiplo de 4, como exige BMP). Devuelve 1 si escribio el archivo.
static int SaveFrameBMP(const char* filename, const unsigned char* data,
                        int width, int height, int stride)
{
    if(!filename || !data || width <= 0 || height <= 0 || stride < width * 3)
        return 0;

    FILE* f = fopen(filename, "wb");
    if(!f) return 0;

    BITMAPFILEHEADER bfh;
    BITMAPINFOHEADER bih;

    const size_t size = (size_t)stride * (size_t)height;

    memset(&bfh, 0, sizeof(bfh));
    memset(&bih, 0, sizeof(bih));

    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = width;
    bih.biHeight = -height;
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = (DWORD)size;

    bfh.bfType = 0x4D42; // "BM"
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = (DWORD)(bfh.bfOffBits + size);

    int ok = 1;
    if(fwrite(&bfh, sizeof(bfh), 1, f) != 1) ok = 0;
    if(ok && fwrite(&bih, sizeof(bih), 1, f) != 1) ok = 0;
    if(ok && fwrite(data, 1, size, f) != size) ok = 0;

    fclose(f);
    return ok;
}

// beep sin fuga de handle
static void StartBeep(void)
{
    uintptr_t h = _beginthreadex(NULL, 0, BeepThread, NULL, 0, NULL);
    if(h) CloseHandle((HANDLE)h);
}

// ======================================================
// GLOBAL
// ======================================================
static int g_visionState = VISION_STATE_STOPPED;

static int g_debugMode = 0;
static int g_hasSnapshot = 0;

static float g_smoothX = 0;
static float g_smoothY = 0;
static float g_smoothW = 0;
static float g_smoothH = 0;

static int g_trackingActive = 0;
static DWORD g_lastScanTime = 0;
static char  g_lastScanCode[256] = {0};

static HDC g_hdc = NULL;

static char g_logBuffer[8192] = {0};

static IMFSourceReader* g_pReader = NULL;

static CRITICAL_SECTION g_csFrame;
static CRITICAL_SECTION g_csResult;

// Las secciones criticas viven todo el proceso: se inicializan UNA vez y
// Vision_Stop nunca las borra. Si el init fallo a mitad (sin camara), el
// app sigue llamando VISION_SETPREVIEWWINDOW / VISION_HASNEWQR / etc.
// desde el timer; tocar una CS borrada crashea ( ACCESS_VIOLATION).
static volatile LONG g_csReady = 0;

static void EnsureCS(void)
{
    // llamadores concurrentes no ocurren en la practica: Vision_Init la
    // ejecuta en el thread principal ANTES de arrancar los workers
    if(InterlockedCompareExchange(&g_csReady, 1, 0) == 0)
    {
        InitializeCriticalSection(&g_csFrame);
        InitializeCriticalSection(&g_csResult);
    }
}

static HWND g_hPreview = NULL;

// ---------- captura configurable (buffers dinamicos) ----------
// Limite de seguridad para ancho/alto. Todo tamano se valida con CalcSizes()
// ANTES de reservar memoria.
#define VISION_MAX_W 3840
#define VISION_MAX_H 2160

struct CaptureFormat
{
    UINT32 width;
    UINT32 height;
    UINT32 fpsNumerator;
    UINT32 fpsDenominator;
    GUID   subtype;
    char   subtypeName[16];
    LONG   stride;          // con signo: negativo = imagen bottom-up
};

struct FrameBuffer
{
    std::vector<unsigned char> gray;   // width*height, 8 bit (para ZXing)
    std::vector<unsigned char> rgb;    // BGR 24 bits, filas de rgbStride bytes
    UINT32 width;
    UINT32 height;
    UINT32 rgbStride;                  // multiplo de 4 (exigencia de DIB/BMP)
    LONG   stride;                     // stride de origen
};

struct NativeFmt
{
    UINT32 w, h, fpsN, fpsD;
    GUID   subtype;
};

// Todo lo siguiente se toca SOLO bajo g_csFrame.
static CaptureFormat g_captureFormat;          // formato EFECTIVO negociado
static FrameBuffer   g_latest;                 // ultimo frame publicado
static std::vector<NativeFmt> g_native;        // formatos nativos (cache de Init)
static std::string   g_formatsText;            // lo mismo en texto, separado por ';'

static volatile LONG g_frameReady = 0;

static int  g_hasNewCode = 0;
static char g_lastCode[256] = {0};
static char g_lastCodeType[32] = {0};

// Estado del debounce de la camara. A nivel de archivo (no static de funcion)
// para que Vision_Stop() pueda limpiarlo: como static de DecodeThread
// sobreviviria a un Stop/Init y dejaria un codigo ciego para siempre.
static char g_lastPublished[256] = {0};
static char g_candidateCode[256] = {0};
static int  g_candidateCount = 0;

// CONTADORES. Cada uno cuenta SOLO lo que dice su nombre; ver
// Vision_GetStats() abajo y Docs\Documentacion-Tecnica.md -> "Contadores".
static volatile LONG g_stFrames = 0;      // frames entregados al reader
static volatile LONG g_stReads = 0;       // frames con >=1 codigo valido
static volatile LONG g_stPublished = 0;   // publicaciones (cada una = 1 beep)
static volatile LONG g_stDupStreak = 0;   // rachas de 3 frames == ultimo publicado
static volatile LONG g_stOverwrite = 0;   // publico con el slot sin consumir
static volatile LONG g_stFileOk = 0;      // Vision_DecodeFile con codigo
static volatile LONG g_stFileEmpty = 0;   // Vision_DecodeFile sin codigo
static volatile LONG g_stFileFail = 0;    // Vision_DecodeFile no cargo la imagen

// OVERLAY STATE
static int g_boxX = 0;
static int g_boxY = 0;
static int g_boxW = 0;
static int g_boxH = 0;
static int g_hasBox = 0;
static int g_boxTTL = 0;
static int g_running = 0;

static HANDLE hFrameThread = NULL;
static HANDLE hDecodeThread = NULL;

// 1 solo si Vision_Init completo su inicializacion (COM/MF + secciones
// criticas). Vision_Stop no debe limpiar nada si nunca se inicializo.
static volatile LONG g_initialized = 0;

// ======================================================
// FORWARD
// ======================================================
void Log(const char* msg)
{
    FILE* f = fopen("vision.log", "a");
    if(f)
    {
        fprintf(f, "%s\n", msg);
        fclose(f);
    }

    size_t len = strlen(g_logBuffer);
    size_t add = strlen(msg);

    if(len < sizeof(g_logBuffer) - 2)
    {
        strncat(g_logBuffer, msg,
            sizeof(g_logBuffer) - len - 2);
        strncat(g_logBuffer, "\n",
            sizeof(g_logBuffer) - strlen(g_logBuffer) - 1);
    }
}

unsigned int __stdcall FrameThread(void*);

unsigned int __stdcall DecodeThread(void*);

// ======================================================
// FORMAT HELPERS
// ======================================================

static void LogHR(const char* step, HRESULT hr);

static bool CalcSizes(UINT32 w, UINT32 h, size_t* pixels, size_t* rgbBytes)
{
    if(w == 0 || h == 0 || w > VISION_MAX_W || h > VISION_MAX_H)
        return false;

    const size_t px = (size_t)w * (size_t)h;
    if(px > SIZE_MAX / 4)               // holgura para stride*3 + padding
        return false;

    const size_t rowBytes = (((size_t)w * 3) + 3) & ~(size_t)3;
    if(rowBytes > SIZE_MAX / h)
        return false;

    if(pixels)   *pixels   = px;
    if(rgbBytes) *rgbBytes = rowBytes * (size_t)h;
    return true;
}

static void SubtypeName(const GUID& g, char* out, size_t cap)
{
    if(IsEqualGUID(g, MFVideoFormat_YUY2))       snprintf(out, cap, "YUY2");
    else if(IsEqualGUID(g, MFVideoFormat_NV12))  snprintf(out, cap, "NV12");
    else if(IsEqualGUID(g, MFVideoFormat_MJPG))  snprintf(out, cap, "MJPG");
    else if(IsEqualGUID(g, MFVideoFormat_RGB24)) snprintf(out, cap, "RGB24");
    else if(IsEqualGUID(g, MFVideoFormat_RGB32)) snprintf(out, cap, "RGB32");
    else
    {
        // FOURCC si es imprimible, si no el Data1 en hex
        char c[5];
        c[0] = (char)( g.Data1        & 0xFF);
        c[1] = (char)((g.Data1 >> 8)  & 0xFF);
        c[2] = (char)((g.Data1 >> 16) & 0xFF);
        c[3] = (char)((g.Data1 >> 24) & 0xFF);
        c[4] = 0;
        bool ok = true;
        for(int i = 0; i < 4; i++)
            if(c[i] < 32 || c[i] > 126 || c[i] == '|' || c[i] == ';') ok = false;
        if(ok) snprintf(out, cap, "%s", c);
        else   snprintf(out, cap, "F%08lX", (unsigned long)g.Data1);
    }
}

static double FpsOf(UINT32 n, UINT32 d)
{
    return d ? (double)n / (double)d : 0.0;
}

static void FormatDesc(char* out, size_t cap, UINT32 w, UINT32 h,
                       const char* name, UINT32 fn, UINT32 fd, LONG stride)
{
    snprintf(out, cap, "%ux%u|%s|%.2f|%ld",
             (unsigned)w, (unsigned)h, name, FpsOf(fn, fd), (long)stride);
}

// Lee el tipo de medio ACTUAL del reader (el efectivo, no el pedido).
static bool ReadEffectiveFormat(IMFSourceReader* reader, CaptureFormat* out)
{
    if(!reader || !out) return false;

    IMFMediaType* t = NULL;
    HRESULT hr = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &t);
    if(FAILED(hr) || !t)
    {
        LogHR("GetCurrentMediaType", hr);
        return false;
    }

    CaptureFormat f;
    ZeroMemory(&f, sizeof(f));

    UINT64 sz = 0, fr = 0;
    bool ok = SUCCEEDED(t->GetGUID(MF_MT_SUBTYPE, &f.subtype)) &&
              SUCCEEDED(t->GetUINT64(MF_MT_FRAME_SIZE, &sz));

    if(ok)
    {
        f.width  = (UINT32)(sz >> 32);
        f.height = (UINT32)(sz & 0xFFFFFFFFu);

        if(SUCCEEDED(t->GetUINT64(MF_MT_FRAME_RATE, &fr)))
        {
            f.fpsNumerator   = (UINT32)(fr >> 32);
            f.fpsDenominator = (UINT32)(fr & 0xFFFFFFFFu);
        }

        UINT32 s = 0;
        if(SUCCEEDED(t->GetUINT32(MF_MT_DEFAULT_STRIDE, &s)))
            f.stride = (LONG)s;
        else if(IsEqualGUID(f.subtype, MFVideoFormat_YUY2))
            f.stride = (LONG)(f.width * 2);
        else if(IsEqualGUID(f.subtype, MFVideoFormat_NV12))
            f.stride = (LONG)f.width;
        else
            f.stride = 0;

        SubtypeName(f.subtype, f.subtypeName, sizeof(f.subtypeName));
    }

    t->Release();

    if(!ok || !CalcSizes(f.width, f.height, NULL, NULL))
    {
        Log("Formato efectivo invalido o fuera de limite (max 3840x2160)");
        return false;
    }

    *out = f;
    return true;
}

// Enumera los tipos nativos del dispositivo. Se llama ANTES de arrancar los
// threads (en InitCamera), asi no corre en paralelo con ReadSample.
static void BuildNativeCache(IMFSourceReader* reader)
{
    std::vector<NativeFmt> list;
    std::string text;

    for(DWORD i = 0; i < 512; i++)
    {
        IMFMediaType* t = NULL;
        HRESULT hr = reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &t);
        if(hr == MF_E_NO_MORE_TYPES || FAILED(hr) || !t)
            break;

        NativeFmt n;
        ZeroMemory(&n, sizeof(n));
        UINT64 sz = 0, fr = 0;

        if(SUCCEEDED(t->GetGUID(MF_MT_SUBTYPE, &n.subtype)) &&
           SUCCEEDED(t->GetUINT64(MF_MT_FRAME_SIZE, &sz)))
        {
            n.w = (UINT32)(sz >> 32);
            n.h = (UINT32)(sz & 0xFFFFFFFFu);
            if(SUCCEEDED(t->GetUINT64(MF_MT_FRAME_RATE, &fr)))
            {
                n.fpsN = (UINT32)(fr >> 32);
                n.fpsD = (UINT32)(fr & 0xFFFFFFFFu);
            }

            if(CalcSizes(n.w, n.h, NULL, NULL))
            {
                bool dup = false;
                for(size_t k = 0; k < list.size(); k++)
                {
                    const NativeFmt& o = list[k];
                    if(o.w == n.w && o.h == n.h && IsEqualGUID(o.subtype, n.subtype) &&
                       fabs(FpsOf(o.fpsN, o.fpsD) - FpsOf(n.fpsN, n.fpsD)) < 0.01)
                    { dup = true; break; }
                }

                if(!dup)
                {
                    list.push_back(n);

                    char name[16], one[80];
                    SubtypeName(n.subtype, name, sizeof(name));
                    FormatDesc(one, sizeof(one), n.w, n.h, name, n.fpsN, n.fpsD, 0);
                    if(!text.empty()) text += ";";
                    text += one;
                }
            }
        }

        t->Release();
    }

    EnterCriticalSection(&g_csFrame);
    g_native.swap(list);
    g_formatsText.swap(text);
    LeaveCriticalSection(&g_csFrame);
}

// ======================================================
// FRAME CONVERSION (YUY2 / NV12 / MJPG) -> gray + BGR
// ======================================================

static inline void PutBGR(unsigned char* o, int y, int rv, int guv, int bu)
{
    o[0] = clamp(y + bu);
    o[1] = clamp(y - guv);
    o[2] = clamp(y + rv);
}

// Devuelve false si el buffer no alcanza o el formato no se soporta.
// gray/rgb se redimensionan a las dimensiones de `f` (o a las del JPEG).
static bool ConvertFrame(const BYTE* src, size_t len, const CaptureFormat& f,
                         std::vector<unsigned char>& gray,
                         std::vector<unsigned char>& rgb,
                         UINT32* outW, UINT32* outH, UINT32* outRgbStride)
{
    UINT32 w = f.width, h = f.height;
    size_t px = 0, rgbBytes = 0;
    if(!src || !CalcSizes(w, h, &px, &rgbBytes))
        return false;

    const bool isYUY2 = IsEqualGUID(f.subtype, MFVideoFormat_YUY2) != 0;
    const bool isNV12 = IsEqualGUID(f.subtype, MFVideoFormat_NV12) != 0;
    const bool isMJPG = IsEqualGUID(f.subtype, MFVideoFormat_MJPG) != 0;

    if(isMJPG)
    {
        // Solo si el reader entrego JPEG sin decodificar (fallback).
        int jw = 0, jh = 0, jn = 0;
        unsigned char* img = stbi_load_from_memory(src, (int)len, &jw, &jh, &jn, 3);
        if(!img) return false;

        bool ok = (jw > 0 && jh > 0 && CalcSizes((UINT32)jw, (UINT32)jh, &px, &rgbBytes));
        if(ok)
        {
            w = (UINT32)jw; h = (UINT32)jh;
            const size_t rs = (((size_t)w * 3) + 3) & ~(size_t)3;
            gray.resize(px);
            rgb.assign(rgbBytes, 0);
            for(UINT32 r = 0; r < h; r++)
            {
                const unsigned char* s = img + (size_t)r * w * 3;
                unsigned char* o = &rgb[(size_t)r * rs];
                unsigned char* g = &gray[(size_t)r * w];
                for(UINT32 c = 0; c < w; c++, s += 3, o += 3)
                {
                    o[0] = s[2]; o[1] = s[1]; o[2] = s[0];
                    g[c] = (unsigned char)((s[0] * 77 + s[1] * 150 + s[2] * 29) >> 8);
                }
            }
            *outW = w; *outH = h; *outRgbStride = (UINT32)rs;
        }
        stbi_image_free(img);
        return ok;
    }

    if(!isYUY2 && !isNV12) return false;
    if((w & 1) || (h & 1)) return false;

    size_t absStride = (f.stride < 0) ? (size_t)(-(long long)f.stride) : (size_t)f.stride;
    const size_t minStride = isYUY2 ? (size_t)w * 2 : (size_t)w;
    if(absStride < minStride) absStride = minStride;
    const bool flip = f.stride < 0;

    size_t need = isYUY2 ? absStride * h
                         : absStride * h + absStride * (h / 2);
    if(len < need) return false;

    const size_t rs = (((size_t)w * 3) + 3) & ~(size_t)3;
    gray.resize(px);
    rgb.resize(rgbBytes);

    for(UINT32 r = 0; r < h; r++)
    {
        const UINT32 sr = flip ? (h - 1 - r) : r;
        unsigned char* g = &gray[(size_t)r * w];
        unsigned char* o = &rgb[(size_t)r * rs];

        if(isYUY2)
        {
            const BYTE* row = src + (size_t)sr * absStride;
            for(UINT32 c = 0; c < w; c += 2)
            {
                const int y0 = row[c * 2];
                const int u  = row[c * 2 + 1] - 128;
                const int y1 = row[c * 2 + 2];
                const int v  = row[c * 2 + 3] - 128;
                const int rv = (1436 * v) >> 10;
                const int gu = (352 * u + 731 * v) >> 10;
                const int bu = (1814 * u) >> 10;
                g[c] = (unsigned char)y0;
                g[c + 1] = (unsigned char)y1;
                PutBGR(o + c * 3,     y0, rv, gu, bu);
                PutBGR(o + c * 3 + 3, y1, rv, gu, bu);
            }
        }
        else // NV12
        {
            const BYTE* yrow = src + (size_t)sr * absStride;
            const BYTE* uv   = src + absStride * h + (size_t)(sr / 2) * absStride;
            for(UINT32 c = 0; c < w; c++)
            {
                const int y = yrow[c];
                const int u = uv[c & ~1u] - 128;
                const int v = uv[(c & ~1u) + 1] - 128;
                g[c] = (unsigned char)y;
                PutBGR(o + c * 3, y, (1436 * v) >> 10,
                       (352 * u + 731 * v) >> 10, (1814 * u) >> 10);
            }
        }
    }

    *outW = w; *outH = h; *outRgbStride = (UINT32)rs;
    return true;
}

// ======================================================
// CAMERA
// ======================================================


static void LogHR(const char* step, HRESULT hr)
{
    char msg[160];
    snprintf(msg, sizeof(msg), "%s failed hr=0x%08lX", step, (unsigned long)hr);
    Log(msg);
}

HRESULT InitCamera(int deviceIndex)
{
    IMFAttributes* pAttr = NULL;
    IMFActivate** ppDevices = NULL;
    UINT32 count = 0;
    IMFMediaSource* pSource = NULL;
    IMFMediaType* pType = NULL;

    HRESULT hr = S_OK;

    // FIX: limpiar reader previo si existiera
    if(g_pReader)
    {
        g_pReader->Release();
        g_pReader = NULL;
    }

    hr = MFCreateAttributes(&pAttr, 1);
    if(FAILED(hr))
    {
        LogHR("MFCreateAttributes", hr);
        g_visionState = VISION_STATE_NO_CAMERA;
        goto cleanup;
    }

    hr = pAttr->SetGUID(
        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID
    );
    if(FAILED(hr))
    {
        LogHR("SetGUID(VIDCAP)", hr);
        g_visionState = VISION_STATE_NO_CAMERA;
        goto cleanup;
    }

    hr = MFEnumDeviceSources(pAttr, &ppDevices, &count);
    if(FAILED(hr) || count == 0)
    {
        // count==0 con hr=S_OK no dejaria rastro en el log: marcar falla
        if(SUCCEEDED(hr))
        {
            hr = E_FAIL;
            Log("No video capture devices found");
        }
        else
        {
            LogHR("MFEnumDeviceSources", hr);
        }

        g_visionState = VISION_STATE_NO_CAMERA;
        goto cleanup;
    }

    {
        char msg[64];
        snprintf(msg, sizeof(msg), "Devices found: %u", count);
        Log(msg);
    }

    if(deviceIndex < 0 || deviceIndex >= (int)count)
        deviceIndex = 0;

    hr = ppDevices[deviceIndex]->ActivateObject(IID_PPV_ARGS(&pSource));
    if(FAILED(hr))
    {
        LogHR("ActivateObject", hr);
        g_visionState = VISION_STATE_NO_CAMERA;
        goto cleanup;
    }

    hr = MFCreateSourceReaderFromMediaSource(pSource, NULL, &g_pReader);
    if(FAILED(hr))
    {
        LogHR("MFCreateSourceReader", hr);
        g_visionState = VISION_STATE_NO_CAMERA;
        goto cleanup;
    }

    /* Formato por defecto: YUY2 primero, luego NV12/MJPG; si nada se puede
       fijar, queda el nativo del dispositivo. El tamano/fps lo elige el
       reader; despues se LEE el formato efectivo (ya no se asume 640x480). */
    {
        static const GUID formats[] =
        {
            MFVideoFormat_YUY2,
            MFVideoFormat_NV12,
            MFVideoFormat_MJPG
        };
        BOOL set = FALSE;

        for(int i = 0; i < 3 && !set; i++)
        {
            hr = MFCreateMediaType(&pType);
            if(FAILED(hr))
            {
                LogHR("MFCreateMediaType", hr);
                g_visionState = VISION_STATE_NO_CAMERA;
                goto cleanup;
            }

            pType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            pType->SetGUID(MF_MT_SUBTYPE, formats[i]);

            hr = g_pReader->SetCurrentMediaType(
                MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                NULL,
                pType
            );

            pType->Release();
            pType = NULL;

            if(SUCCEEDED(hr))
                set = TRUE;
        }

        if(!set)
            Log("SetCurrentMediaType: usando formato nativo del dispositivo");

        hr = S_OK;

        CaptureFormat eff;
        if(!ReadEffectiveFormat(g_pReader, &eff))
        {
            hr = E_FAIL;
            g_visionState = VISION_STATE_NO_CAMERA;
            goto cleanup;
        }

        if(!IsEqualGUID(eff.subtype, MFVideoFormat_YUY2) &&
           !IsEqualGUID(eff.subtype, MFVideoFormat_NV12) &&
           !IsEqualGUID(eff.subtype, MFVideoFormat_MJPG))
        {
            Log("Formato de camara no soportado (se esperaba YUY2/NV12/MJPG)");
            hr = MF_E_INVALIDMEDIATYPE;
            g_visionState = VISION_STATE_NO_CAMERA;
            goto cleanup;
        }

        EnterCriticalSection(&g_csFrame);
        g_captureFormat = eff;
        g_latest.gray.clear();
        g_latest.rgb.clear();
        g_latest.width = g_latest.height = g_latest.rgbStride = 0;
        LeaveCriticalSection(&g_csFrame);

        BuildNativeCache(g_pReader);

        char msg[96];
        FormatDesc(msg, sizeof(msg), eff.width, eff.height, eff.subtypeName,
                   eff.fpsNumerator, eff.fpsDenominator, eff.stride);
        char full[160];
        snprintf(full, sizeof(full), "Formato efectivo: %s", msg);
        Log(full);
    }

    Log("Camera OK");
    g_visionState = VISION_STATE_RUNNING;

cleanup:

    if(pType) pType->Release();

    if(ppDevices)
    {
        for(UINT32 i = 0; i < count; i++)
        {
            if(ppDevices[i])
                ppDevices[i]->Release();
        }
        CoTaskMemFree(ppDevices);
    }

    if(pAttr)   pAttr->Release();
    if(pSource) pSource->Release();

    // FIX: asegurar limpieza si algo falló después de crear reader
    if(FAILED(hr))
    {
        if(g_pReader)
        {
            g_pReader->Release();
            g_pReader = NULL;
        }

        Log("Camera INIT FAILED");

        if(g_visionState != VISION_STATE_NO_CAMERA)
            g_visionState = VISION_STATE_NO_CAMERA;
    }

    return hr;
}

// ======================================================
// WORKER THREADS (start / stop)
// ======================================================

// (Re)crea los threads que falten y deja g_running = 1.
static bool ResumeWorkers(void)
{
    // un handle ya terminado se recicla
    if(hFrameThread && WaitForSingleObject(hFrameThread, 0) == WAIT_OBJECT_0)
    { CloseHandle(hFrameThread); hFrameThread = NULL; }
    if(hDecodeThread && WaitForSingleObject(hDecodeThread, 0) == WAIT_OBJECT_0)
    { CloseHandle(hDecodeThread); hDecodeThread = NULL; }

    g_running = 1;

    if(!hFrameThread)
    {
        hFrameThread = (HANDLE)_beginthreadex(NULL, 0, FrameThread, NULL, 0, NULL);
        if(!hFrameThread) return false;
    }
    if(!hDecodeThread)
    {
        hDecodeThread = (HANDLE)_beginthreadex(NULL, 0, DecodeThread, NULL, 0, NULL);
        if(!hDecodeThread) return false;
    }
    return true;
}

// Pide parada y ESPERA a los dos threads. true = ambos terminaron (sus
// handles quedan en NULL). false = alguno sigue vivo tras el timeout.
static bool StopWorkers(DWORD timeoutMs)
{
    g_running = 0;
    bool ok = true;

    if(hFrameThread)
    {
        if(WaitForSingleObject(hFrameThread, timeoutMs) == WAIT_OBJECT_0)
        { CloseHandle(hFrameThread); hFrameThread = NULL; }
        else ok = false;
    }
    if(hDecodeThread)
    {
        if(WaitForSingleObject(hDecodeThread, timeoutMs) == WAIT_OBJECT_0)
        { CloseHandle(hDecodeThread); hDecodeThread = NULL; }
        else ok = false;
    }
    return ok;
}

// ======================================================
// INIT
// ======================================================

int Vision_Init(int deviceIndex)
{
    Log("=== VisionEngineMT START ===");

    if(g_initialized)
        return 1;

    g_running = 0;
    g_visionState = VISION_STATE_STOPPED;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    if(FAILED(MFStartup(MF_VERSION)))
    {
        CoUninitialize();
        return 0;
    }

    EnsureCS();

    // a partir de aqui cualquier falla se limpia via Vision_Stop()
    g_initialized = 1;

    if(FAILED(InitCamera(deviceIndex)))
    {
        Vision_Stop();
        return 0;
    }

    g_running = 1;

    // limpiar estado previo
    g_frameReady = 0;

    g_hasNewCode = 0;
    g_hasBox = 0;
    g_boxTTL = 0;

    if(!ResumeWorkers())
    {
        g_running = 0;
        Vision_Stop();
        return 0;
    }

    g_visionState = VISION_STATE_RUNNING;

    return 1;
}

// ======================================================
// DEVICE NAME
// ======================================================

extern "C" __declspec(dllexport)
const char* Vision_GetDeviceName(int index)
{
    static char name[256] = {0};

    IMFAttributes* pAttr = NULL;
    IMFActivate** ppDevices = NULL;
    UINT32 count = 0;

    //MFStartup(MF_VERSION);

    if(FAILED(MFCreateAttributes(&pAttr, 1)))
        return "ERROR";

    pAttr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                   MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

    if(FAILED(MFEnumDeviceSources(pAttr, &ppDevices, &count)))
        return "ERROR";

    if(count == 0)
        return "NO DEVICE";

    if(index >= (int)count)
        index = 0;

    WCHAR* wname = NULL;
    UINT32 cch = 0;

    ppDevices[index]->GetAllocatedString(
        MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,
        &wname,
        &cch
    );

    WideCharToMultiByte(CP_ACP,0,wname,-1,name,sizeof(name),NULL,NULL);

    CoTaskMemFree(wname);

    for(UINT32 i=0;i<count;i++)
        ppDevices[i]->Release();

    CoTaskMemFree(ppDevices);

    if(pAttr) pAttr->Release();

    return name;
}

// ======================================================
// LOG
// ======================================================

extern "C" __declspec(dllexport)
const char* Vision_GetLog()
{
    return g_logBuffer;
}

// ======================================================
// Vision_Stop()
// ======================================================

void Vision_Stop()
{
    // no inicializado (o ya detenido): nada que liberar. Sin este guard,
    // llamar VISION_STOP desde ON RELEASE sin VISION_INIT previo crashea
    // (secciones criticas sin inicializar + MFShutdown/CoUninitialize sin par).
    if(!g_initialized)
        return;

    Log("=== VisionEngineMT STOP ===");

    g_initialized = 0;

    g_visionState = VISION_STATE_STOPPED;

    // 1+2) detener y ESPERAR ambos threads antes de liberar nada compartido
    bool joined = StopWorkers(5000);

    if(!joined)
    {
        // un thread no termino (camara colgada en ReadSample): liberar el
        // reader o apagar MF con la lectura en vuelo seria use-after-free.
        // Se pierde el reader a proposito (fuga acotada) y se deja rastro.
        Log("STOP: un thread no termino en 5 s; reader y MF no se liberan");
        if(hFrameThread)  { CloseHandle(hFrameThread);  hFrameThread = NULL; }
        if(hDecodeThread) { CloseHandle(hDecodeThread); hDecodeThread = NULL; }
    }

    // 3) liberar preview (GDI) de forma segura
    EnterCriticalSection(&g_csFrame);

    if(g_hdc)
    {
        if(g_hPreview)
            ReleaseDC(g_hPreview, g_hdc);

        g_hdc = NULL;
    }

    g_hPreview = NULL;

    // 4) reader + buffers dinamicos (ya sin threads activos)
    if(g_pReader)
    {
        if(joined) g_pReader->Release();
        g_pReader = NULL;
    }

    g_latest.gray.clear();  g_latest.gray.shrink_to_fit();
    g_latest.rgb.clear();   g_latest.rgb.shrink_to_fit();
    g_latest.width = g_latest.height = g_latest.rgbStride = 0;
    g_native.clear();
    g_formatsText.clear();
    ZeroMemory(&g_captureFormat, sizeof(g_captureFormat));

    LeaveCriticalSection(&g_csFrame);

    // 5) reset estado de detección y frames
    EnterCriticalSection(&g_csResult);

    g_hasNewCode = 0;
    g_hasBox = 0;
    g_boxTTL = 0;

    g_frameReady = 0;

    g_lastCode[0] = 0;
    g_lastCodeType[0] = 0;

    // el debounce vive aparte del slot: sin esto, despues de Stop/Init el
    // ultimo codigo leido quedaria bloqueado para siempre
    g_lastPublished[0] = 0;
    g_candidateCode[0] = 0;
    g_candidateCount = 0;

    LeaveCriticalSection(&g_csResult);

    // 6) shutdown Media Foundation + COM
    if(joined)
    {
        MFShutdown();
        CoUninitialize();
    }

    // las secciones criticas NO se borran: siguen vivas para llamadas
    // posteriores (timer del app) aunque el engine quede detenido

    Log("Engine stopped cleanly");
}
// ======================================================
// PREVIEW
// ======================================================

void Vision_SetPreviewWindow(HWND hWnd)
{
    EnsureCS();

    EnterCriticalSection(&g_csFrame);

    // liberar DC anterior SOLO si era válido
    if(g_hdc && g_hPreview && IsWindow(g_hPreview))
    {
        ReleaseDC(g_hPreview, g_hdc);
    }

    g_hdc = NULL;
    g_hPreview = NULL;

    // validar HWND antes de usarlo
    if(hWnd && IsWindow(hWnd))
    {
        g_hPreview = hWnd;
        g_hdc = GetDC(g_hPreview);
    }

    LeaveCriticalSection(&g_csFrame);

    // El BITMAPINFO ya no es global: FrameThread lo arma por frame con las
    // dimensiones reales, asi un cambio de formato no deja datos viejos.
}
// ======================================================
// GET QR
// ======================================================

extern "C" __declspec(dllexport)
const char* Vision_GetQR()
{
    static char out[256];

    EnsureCS();

    EnterCriticalSection(&g_csResult);

    if(g_hasNewCode)
    {
        strncpy(out,g_lastCode,255);
        out[255]=0;
        g_hasNewCode=0;
    }
    else out[0]=0;

    LeaveCriticalSection(&g_csResult);

    return out;
}
// ======================================================
// SNAPSHOT 
// ======================================================
extern "C" __declspec(dllexport)
int Vision_SaveSnapshot(const char* filename)
{
    if(!filename) return 0;

    EnsureCS();

    // copiar el frame BAJO el lock, escribir el BMP FUERA del lock
    std::vector<unsigned char> copy;
    UINT32 w = 0, h = 0, rs = 0;

    EnterCriticalSection(&g_csFrame);
    if(!g_latest.rgb.empty() && g_latest.width && g_latest.height)
    {
        copy = g_latest.rgb;
        w = g_latest.width;
        h = g_latest.height;
        rs = g_latest.rgbStride;
    }
    LeaveCriticalSection(&g_csFrame);

    if(copy.empty())
        return 0;                       // todavia no llego ningun frame

    return SaveFrameBMP(filename, &copy[0], (int)w, (int)h, (int)rs);
}


// ======================================================
// FRAME THREAD
// ======================================================

unsigned int __stdcall FrameThread(void*)
{
    DWORD lastSnapTime = 0;
    DWORD lastDropLog  = 0;

    // buffers de trabajo propios del thread (nadie mas los lee)
    std::vector<unsigned char> gray, rgb;

    // cache de pintado del preview
    int lastCw = -1, lastCh = -1;
    UINT32 lastW = 0, lastH = 0;

    EnsureCS();

    while(g_running)
    {
        IMFSourceReader* reader;
        HDC hdc;
        HWND hwnd;
        CaptureFormat fmt;

        EnterCriticalSection(&g_csFrame);
        reader = g_pReader;
        hdc    = g_hdc;
        hwnd   = g_hPreview;
        fmt    = g_captureFormat;
        LeaveCriticalSection(&g_csFrame);

        if(!reader)
        {
            Sleep(2);
            continue;
        }

        IMFSample* pSample = NULL;
        DWORD streamIndex = 0, flags = 0;
        LONGLONG ts = 0;

        HRESULT hr = reader->ReadSample(
            MF_SOURCE_READER_FIRST_VIDEO_STREAM,
            0,
            &streamIndex,
            &flags,
            &ts,
            &pSample
        );

        if(SUCCEEDED(hr) && (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED))
        {
            // el reader cambio el formato en caliente: releer el efectivo
            CaptureFormat eff;
            if(ReadEffectiveFormat(reader, &eff))
            {
                EnterCriticalSection(&g_csFrame);
                g_captureFormat = eff;
                LeaveCriticalSection(&g_csFrame);
                fmt = eff;
                Log("Formato de camara cambio en caliente");
            }
        }

        if(FAILED(hr) || !pSample)
        {
            if(pSample) pSample->Release();
            Sleep(1);
            continue;
        }

        IMFMediaBuffer* pBuffer = NULL;

        if(SUCCEEDED(pSample->ConvertToContiguousBuffer(&pBuffer)))
        {
            BYTE* pData = NULL;
            DWORD maxLen = 0, curLen = 0;

            if(SUCCEEDED(pBuffer->Lock(&pData, &maxLen, &curLen)))
            {
                UINT32 fw = 0, fh = 0, rowStride = 0;

                if(ConvertFrame(pData, curLen, fmt, gray, rgb, &fw, &fh, &rowStride))
                {
                    // ===== publicar (copia bajo lock) =====
                    EnterCriticalSection(&g_csFrame);

                    g_latest.gray = gray;
                    g_latest.rgb = rgb;
                    g_latest.width = fw;
                    g_latest.height = fh;
                    g_latest.rgbStride = rowStride;
                    g_latest.stride = fmt.stride;

                    InterlockedExchange(&g_frameReady, 1);

                    LeaveCriticalSection(&g_csFrame);

                    // ===== preview (aspect ratio conservado) =====
                    if(hdc && hwnd && IsWindow(hwnd))
                    {
                        RECT rc;
                        GetClientRect(hwnd, &rc);
                        const int cw = rc.right - rc.left;
                        const int ch = rc.bottom - rc.top;

                        if(cw > 0 && ch > 0)
                        {
                            double sc = (double)cw / fw;
                            const double sch = (double)ch / fh;
                            if(sch < sc) sc = sch;

                            int dw = (int)(fw * sc);
                            int dh = (int)(fh * sc);
                            if(dw < 1) dw = 1;
                            if(dh < 1) dh = 1;
                            const int dx = (cw - dw) / 2;
                            const int dy = (ch - dh) / 2;

                            if(cw != lastCw || ch != lastCh || fw != lastW || fh != lastH)
                            {
                                PatBlt(hdc, 0, 0, cw, ch, BLACKNESS);
                                lastCw = cw; lastCh = ch; lastW = fw; lastH = fh;
                            }

                            BITMAPINFO bmi;
                            ZeroMemory(&bmi, sizeof(bmi));
                            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                            bmi.bmiHeader.biWidth = (LONG)fw;
                            bmi.bmiHeader.biHeight = -(LONG)fh;
                            bmi.bmiHeader.biPlanes = 1;
                            bmi.bmiHeader.biBitCount = 24;
                            bmi.bmiHeader.biCompression = BI_RGB;

                            SetStretchBltMode(hdc, (dw < (int)fw) ? HALFTONE : COLORONCOLOR);
                            SetBrushOrgEx(hdc, 0, 0, NULL);

                            StretchDIBits(
                                hdc,
                                dx, dy, dw, dh,
                                0, 0, (int)fw, (int)fh,
                                &rgb[0],
                                &bmi,
                                DIB_RGB_COLORS,
                                SRCCOPY
                            );

                            EnterCriticalSection(&g_csResult);

                            int hasBox = g_hasBox;
                            int x=g_boxX,y=g_boxY,w=g_boxW,h=g_boxH;

                            if(g_boxTTL>0) g_boxTTL--;
                            else g_hasBox=0;

                            LeaveCriticalSection(&g_csResult);

                            if(hasBox)
                            {
                                // coordenadas del frame -> coordenadas del preview
                                const int rx = dx + (int)((double)x * dw / fw);
                                const int ry = dy + (int)((double)y * dh / fh);
                                const int rw = (int)((double)w * dw / fw);
                                const int rh = (int)((double)h * dh / fh);

                                HPEN pen = CreatePen(PS_SOLID,3,RGB(0,255,0));
                                HGDIOBJ oldPen = SelectObject(hdc,pen);
                                HGDIOBJ oldBrush = SelectObject(hdc,GetStockObject(NULL_BRUSH));

                                Rectangle(hdc,rx,ry,rx+rw,ry+rh);

                                SelectObject(hdc,oldBrush);
                                SelectObject(hdc,oldPen);
                                DeleteObject(pen);
                            }
                        }
                    }

                    if(g_debugMode)
                    {
                        DWORD now = GetTickCount();
                        if(now-lastSnapTime>1000)
                        {
                            Vision_SaveSnapshot("debug_frame.bmp");
                            lastSnapTime=now;
                        }
                    }
                }
                else
                {
                    // antes se descartaba en silencio: ahora queda en el log
                    // (como mucho una linea cada 5 s)
                    DWORD now = GetTickCount();
                    if(now - lastDropLog > 5000)
                    {
                        char msg[200];
                        snprintf(msg, sizeof(msg),
                                 "Frame descartado: %ux%u %s stride=%ld len=%lu",
                                 (unsigned)fmt.width, (unsigned)fmt.height,
                                 fmt.subtypeName, (long)fmt.stride,
                                 (unsigned long)curLen);
                        Log(msg);
                        lastDropLog = now;
                    }
                }

                pBuffer->Unlock();
            }

            pBuffer->Release();
        }

        pSample->Release();
    }

    return 0;
}


// ======================================================
// DECODE THREAD (ZXing)
// ======================================================

// Una sola definicion de opciones para los dos caminos de decode
// (DecodeThread en vivo y Vision_DecodeFile por archivo): si se separan,
// la camara y el boton "Decode Image" leen conjuntos distintos de
// simbologias y el resultado deja de ser reproducible.
static ZXing::ReaderOptions MakeReaderOptions()
{
    ZXing::ReaderOptions opts;

    opts.setFormats(ZXing::BarcodeFormat::QRCode |
                    ZXing::BarcodeFormat::DataMatrix |
                    ZXing::BarcodeFormat::Aztec |
                    ZXing::BarcodeFormat::PDF417 |
                    ZXing::BarcodeFormat::EAN13 |
                    ZXing::BarcodeFormat::EAN8 |
                    ZXing::BarcodeFormat::UPCE |
                    ZXing::BarcodeFormat::Code128 |
                    ZXing::BarcodeFormat::Code39 |
                    ZXing::BarcodeFormat::Code93 |
                    ZXing::BarcodeFormat::Codabar |
                    ZXing::BarcodeFormat::ITF)
        .setTryHarder(true)
        .setTryRotate(true)
        .setTextMode(ZXing::TextMode::Plain);

    return opts;
}

// zxing no distingue UPC-A mientras EAN13 este en la mascara: el reader
// comun de EAN/UPC solo reclasifica el simbolo a UPCA si EAN13 esta
// EXCLUIDO (ODMultiUPCEANReader.cpp:292-294), y como EAN13 tiene que seguir
// dentro (es otra simbologia pedida), un UPC-A llega etiquetado "EAN-13".
// Aplicamos aca la misma regla que usa zxing: 13 digitos con '0' adelante.
// El texto se deja en 13 digitos, que es lo que dice ISO/IEC 15420 para "]E0"
// (y lo que espera el ground truth de Image\upca.txt).
static std::string DisplayType(const ZXing::Barcode& bc)
{
    if(bc.format() == ZXing::BarcodeFormat::EAN13)
    {
        std::string t = bc.text();
        if(t.size() == 13 && t[0] == '0')
            return "UPC-A";
    }
    return ZXing::ToString(bc.format());
}

unsigned int __stdcall DecodeThread(void*)
{
    ZXing::ReaderOptions opts = MakeReaderOptions();

    // copia privada del frame: se lee fuera del lock sin que FrameThread
    // (ni un cambio de formato) la pise o la libere
    std::vector<unsigned char> local;
    int width = 0, height = 0;

    EnsureCS();

    while(g_running)
    {

        // lectura atómica correcta
        if(InterlockedCompareExchange(&g_frameReady, 0, 0) == 0)
        {
            Sleep(2);
            continue;
        }

        EnterCriticalSection(&g_csFrame);

        bool have = false;
        if(g_latest.width && g_latest.height &&
           g_latest.gray.size() == (size_t)g_latest.width * g_latest.height)
        {
            local = g_latest.gray;
            width = (int)g_latest.width;
            height = (int)g_latest.height;
            have = true;
        }

        // consumir frame
        InterlockedExchange(&g_frameReady, 0);

        LeaveCriticalSection(&g_csFrame);

        if(!have)
        {
            Sleep(2);
            continue;
        }

        InterlockedIncrement(&g_stFrames);

        int bx=0, by=0, bw=0, bh=0;
        char bdata[256] = {0};
        char btype[32]  = {0};

        try
        {
            // el FrameThread deja solo los bytes Y (8 bit) en el buffer
            ZXing::ImageView img(&local[0], width, height,
                                 ZXing::ImageFormat::Lum, width);

            ZXing::Barcodes results = ZXing::ReadBarcodes(img, opts);

            int bestScore = -1;

            for(const ZXing::Barcode& bc : results)
            {
                if(!bc.isValid())
                    continue;

                std::string text = bc.text();
                if(text.empty())
                    continue;

                int minX=99999, minY=99999, maxX=0, maxY=0;

                const ZXing::Position& pos = bc.position();
                for(int i=0;i<4;i++)
                {
                    int x = pos[i].x;
                    int y = pos[i].y;

                    if(x < minX) minX = x;
                    if(y < minY) minY = y;
                    if(x > maxX) maxX = x;
                    if(y > maxY) maxY = y;
                }

                int w = maxX - minX;
                int h = maxY - minY;
                int score = w * h;

                if(score > bestScore)
                {
                    bestScore = score;
                    bx=minX; by=minY; bw=w; bh=h;

                    strncpy(bdata, text.c_str(), 255);
                    bdata[255]=0;

                    std::string fmt = DisplayType(bc);
                    strncpy(btype, fmt.c_str(), sizeof(btype)-1);
                    btype[sizeof(btype)-1] = 0;
                }
            }
        }
        catch(...)
        {
            // un frame corrupto no debe matar el thread
        }

        if(strlen(bdata) > 0)
        {
            InterlockedIncrement(&g_stReads);

            EnterCriticalSection(&g_csResult);

            if(strcmp(g_candidateCode, bdata) == 0)
                g_candidateCount++;
            else
            {
                strcpy(g_candidateCode, bdata);
                g_candidateCount = 1;
            }

            if(g_candidateCount >= 3)
            {
                if(strcmp(g_lastPublished, bdata) == 0)
                {
                    // Repetido del ultimo publicado. Se cuenta una vez cada 3
                    // frames, no uno por frame: si no, un codigo quieto frente
                    // a la camara inflaria el numero hasta inutilizarlo.
                    InterlockedIncrement(&g_stDupStreak);
                    g_candidateCount = 0;
                }
                else
                {
                    // El slot es unico: si la UI todavia no consumio el
                    // anterior, esa lectura se pierde. Es el "dos codigos
                    // dentro de los 100 ms del timer" que se veia como pip
                    // sin fila.
                    if(g_hasNewCode)
                        InterlockedIncrement(&g_stOverwrite);

                    strcpy(g_lastCode, bdata);
                    strcpy(g_lastCodeType, btype);
                    g_hasNewCode = 1;

                    strcpy(g_lastPublished, bdata);

                    InterlockedIncrement(&g_stPublished);
                    StartBeep();
                    g_candidateCount = 0;
                }
            }

            g_boxX = bx;
            g_boxY = by;
            g_boxW = bw;
            g_boxH = bh;
            g_hasBox = 1;
            g_boxTTL = 10;

            LeaveCriticalSection(&g_csResult);
        }

        Sleep(2);
    }

    return 0;
}


// ======================================================
// EXPORTS
// ======================================================

extern "C" __declspec(dllexport)
void Vision_SetDebug(int v)
{
    g_debugMode = v;
}

extern "C" __declspec(dllexport)
int Vision_HasNewQR(){ return g_hasNewCode?1:0; }

extern "C" __declspec(dllexport)
const char* Vision_GetStats()
{
    static char stats[256];

    // "archivo" son tres numeros: ok / sin-codigo / no-cargo
    snprintf(stats, sizeof(stats),
             "frames=%ld lecturas=%ld publicadas=%ld repetidas=%ld pisadas=%ld | archivo %ld/%ld/%ld",
             (long)g_stFrames, (long)g_stReads, (long)g_stPublished,
             (long)g_stDupStreak, (long)g_stOverwrite,
             (long)g_stFileOk, (long)g_stFileEmpty, (long)g_stFileFail);

    return stats;
}

extern "C" __declspec(dllexport)
const char* Vision_GetType(){ return g_lastCodeType; }

extern "C" __declspec(dllexport)
void Vision_SetFrame(unsigned char*,int){}

extern "C" __declspec(dllexport)
int Vision_DecodeFile(const char* path)
{
    int w = 0, h = 0, n = 0;

    unsigned char* rgb = stbi_load(path, &w, &h, &n, 3);
    if(!rgb || w <= 0 || h <= 0)
    {
        Log("stbi_load failed (archivo invalido o formato no soportado)");
        if(rgb) stbi_image_free(rgb);
        InterlockedIncrement(&g_stFileFail);
        return 0;
    }

    {
        char msg[300];
        snprintf(msg, sizeof(msg), "DecodeFile: %s (%dx%d)", path, w, h);
        Log(msg);
    }

    EnsureCS();

    // El preview de la imagen la hace la UI (control IMAGE con STRETCH);
    // aqui solo decodificamos.
    int ret = 2;

    unsigned char* lum = (unsigned char*)malloc((size_t)w * h);
    if(lum)
    {
        for(int i = 0, j = 0; j < w * h; i += 3, j++)
            lum[j] = (unsigned char)((rgb[i] * 77 +
                                      rgb[i + 1] * 150 +
                                      rgb[i + 2] * 29) >> 8);

        try
        {
            ZXing::ReaderOptions opts = MakeReaderOptions();

            ZXing::ImageView img(lum, w, h, ZXing::ImageFormat::Lum, w);
            ZXing::Barcodes results = ZXing::ReadBarcodes(img, opts);

            for(const ZXing::Barcode& bc : results)
            {
                if(!bc.isValid())
                    continue;

                std::string text = bc.text();
                if(text.empty())
                    continue;

                std::string fmt = DisplayType(bc);

                EnterCriticalSection(&g_csResult);
                if(g_hasNewCode)
                    InterlockedIncrement(&g_stOverwrite);
                strncpy(g_lastCode, text.c_str(), sizeof(g_lastCode) - 1);
                g_lastCode[sizeof(g_lastCode) - 1] = 0;
                strncpy(g_lastCodeType, fmt.c_str(), sizeof(g_lastCodeType) - 1);
                g_lastCodeType[sizeof(g_lastCodeType) - 1] = 0;
                g_hasNewCode = 1;
                InterlockedIncrement(&g_stPublished);
                LeaveCriticalSection(&g_csResult);

                StartBeep();

                ret = 1;
                break;
            }
        }
        catch(...)
        {
            Log("DecodeFile: excepcion ZXing");
            ret = 2;
        }

        free(lum);
    }
    else
    {
        Log("DecodeFile: sin memoria para luminancia");
    }

    stbi_image_free(rgb);

    if(ret == 1) InterlockedIncrement(&g_stFileOk);
    else         InterlockedIncrement(&g_stFileEmpty);

    return ret;
}

extern "C" __declspec(dllexport)
int Vision_CountDevices()
{
    IMFAttributes* pAttr=NULL;
    IMFActivate** ppDevices=NULL;
    UINT32 count=0;

    //MFStartup(MF_VERSION);

    if(FAILED(MFCreateAttributes(&pAttr,1)))
        return 0;

    pAttr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

    if(FAILED(MFEnumDeviceSources(pAttr,&ppDevices,&count)))
        return 0;

    for(UINT32 i=0;i<count;i++)
        ppDevices[i]->Release();

    CoTaskMemFree(ppDevices);
    if(pAttr) pAttr->Release();

    return (int)count;
}
//-----------------------------------------------------------------------
 // Vision_GetState()
// -----------------------------------------------------------------------
extern "C" __declspec(dllexport)
int Vision_GetState()
{
    if(g_visionState == VISION_STATE_NO_CAMERA)
        return VISION_STATE_NO_CAMERA;

    if(!g_pReader)
        return VISION_STATE_NO_CAMERA;

    if(!g_running)
        return VISION_STATE_STOPPED;

    return VISION_STATE_RUNNING;
}


// ======================================================
// CAMERA FORMAT API
// ======================================================

// Formato EFECTIVO actual: "ANCHOxALTO|FORMATO|FPS|STRIDE"
extern "C" __declspec(dllexport)
const char* Vision_GetCameraInfo()
{
    static char out[96];

    EnsureCS();

    EnterCriticalSection(&g_csFrame);

    if(!g_pReader || g_captureFormat.width == 0)
    {
        LeaveCriticalSection(&g_csFrame);
        return "NO CAMERA";
    }

    FormatDesc(out, sizeof(out), g_captureFormat.width, g_captureFormat.height,
               g_captureFormat.subtypeName, g_captureFormat.fpsNumerator,
               g_captureFormat.fpsDenominator, g_captureFormat.stride);

    LeaveCriticalSection(&g_csFrame);

    return out;
}

// Formatos NATIVOS de la camara, separados por ';' y sin repetidos.
// Cada entrada es un descriptor valido para Vision_SetCameraFormat().
extern "C" __declspec(dllexport)
const char* Vision_GetCameraFormats()
{
    static std::string out;

    EnsureCS();

    EnterCriticalSection(&g_csFrame);
    if(!g_pReader)
        out = "NO CAMERA";
    else if(g_formatsText.empty())
        out = "NONE";
    else
        out = g_formatsText;
    LeaveCriticalSection(&g_csFrame);

    return out.c_str();
}

// Aplica un formato de la lista de Vision_GetCameraFormats().
// Descriptor: "1280x720|MJPG|30.00|0" (el stride se ignora; el fps es
// opcional: "1280x720|MJPG" toma el primero que coincida).
// Retorna:  1 = aplicado (ver Vision_GetCameraInfo para el efectivo)
//           0 = motor sin camara iniciada
//          -1 = descriptor invalido
//          -2 = el formato no esta entre los nativos de la camara
//          -3 = la camara rechazo el cambio (se restauro el anterior)
//          -4 = los threads no se detuvieron a tiempo (no se cambio nada)
extern "C" __declspec(dllexport)
int Vision_SetCameraFormat(const char* descriptor)
{
    if(!descriptor) return -1;

    EnsureCS();

    // ---- 1) parsear y validar ----
    unsigned w = 0, h = 0;
    char name[16] = {0};
    double fps = 0.0;
    long strideIgnored = 0;

    int n = sscanf(descriptor, " %ux%u |%15[^|]|%lf|%ld",
                   &w, &h, name, &fps, &strideIgnored);
    if(n < 3 || !CalcSizes(w, h, NULL, NULL))
        return -1;
    if(n < 4) fps = 0.0;

    for(char* p = name; *p; ++p)
        if(*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);

    // ---- 2) buscar coincidencia real en los nativos (cache) ----
    NativeFmt match;
    bool found = false;

    EnterCriticalSection(&g_csFrame);
    bool hasReader = (g_pReader != NULL) && g_initialized;
    if(hasReader)
    {
        for(size_t i = 0; i < g_native.size() && !found; i++)
        {
            const NativeFmt& c = g_native[i];
            char cn[16];
            SubtypeName(c.subtype, cn, sizeof(cn));
            if(c.w != w || c.h != h || strcmp(cn, name) != 0) continue;
            if(fps > 0.0 && fabs(FpsOf(c.fpsN, c.fpsD) - fps) > 0.05) continue;
            match = c;
            found = true;
        }
    }
    LeaveCriticalSection(&g_csFrame);

    if(!hasReader) return 0;
    if(!found)     return -2;

    // ---- 3) parar threads (esperando) ----
    if(!StopWorkers(5000))
    {
        Log("SetCameraFormat: los threads no se detuvieron; sin cambios");
        ResumeWorkers();            // vuelve a levantar los que hayan salido
        return -4;
    }

    int result = -3;

    EnterCriticalSection(&g_csFrame);

    IMFSourceReader* reader = g_pReader;

    if(reader)
    {
        // guardar el tipo actual para poder restaurarlo
        IMFMediaType* prev = NULL;
        if(FAILED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &prev)))
            prev = NULL;

        // El descriptor elegido debe respetar también el subtipo solicitado.
        // En particular, no convertir silenciosamente una selección MJPG en
        // YUY2: la UI debe poder confirmar el formato efectivo al usuario.
        GUID tries[1];
        int nt = 1;
        tries[0] = match.subtype;

        CaptureFormat eff;
        bool applied = false;

        for(int i = 0; i < nt && !applied; i++)
        {
            IMFMediaType* t = NULL;
            if(FAILED(MFCreateMediaType(&t))) break;

            t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            t->SetGUID(MF_MT_SUBTYPE, tries[i]);
            t->SetUINT64(MF_MT_FRAME_SIZE, ((UINT64)match.w << 32) | match.h);
            if(match.fpsN && match.fpsD)
                t->SetUINT64(MF_MT_FRAME_RATE, ((UINT64)match.fpsN << 32) | match.fpsD);

            HRESULT hr = reader->SetCurrentMediaType(
                MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, t);
            t->Release();

            if(FAILED(hr))
            {
                LogHR("SetCurrentMediaType(formato pedido)", hr);
                continue;
            }

            // releer lo efectivamente aceptado
            if(ReadEffectiveFormat(reader, &eff))
                applied = true;
        }

        if(applied)
        {
            g_captureFormat = eff;
            result = 1;
        }
        else if(prev)
        {
            // restaurar la configuracion anterior
            HRESULT hr = reader->SetCurrentMediaType(
                MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, prev);
            if(FAILED(hr)) LogHR("SetCurrentMediaType(restaurar)", hr);

            CaptureFormat back;
            if(ReadEffectiveFormat(reader, &back))
                g_captureFormat = back;
        }

        if(prev) prev->Release();

        // buffers nuevos con las dimensiones del formato vigente: el frame
        // publicado era del formato viejo, se descarta
        g_latest.gray.clear();
        g_latest.rgb.clear();
        g_latest.width = g_latest.height = g_latest.rgbStride = 0;
    }

    LeaveCriticalSection(&g_csFrame);

    // estado de deteccion limpio para el formato nuevo
    EnterCriticalSection(&g_csResult);
    g_hasBox = 0;
    g_boxTTL = 0;
    g_candidateCode[0] = 0;
    g_candidateCount = 0;
    LeaveCriticalSection(&g_csResult);
    InterlockedExchange(&g_frameReady, 0);

    // ---- 4) reiniciar threads ----
    if(!ResumeWorkers())
    {
        Log("SetCameraFormat: no se pudieron reiniciar los threads");
        g_running = 0;
        return -3;
    }

    if(result == 1)
    {
        char msg[160];
        EnterCriticalSection(&g_csFrame);
        FormatDesc(msg, sizeof(msg) - 24, g_captureFormat.width, g_captureFormat.height,
                   g_captureFormat.subtypeName, g_captureFormat.fpsNumerator,
                   g_captureFormat.fpsDenominator, g_captureFormat.stride);
        LeaveCriticalSection(&g_csFrame);
        char full[200];
        snprintf(full, sizeof(full), "Formato aplicado: %s", msg);
        Log(full);
    }

    return result;
}
