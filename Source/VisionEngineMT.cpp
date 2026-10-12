#include <windows.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>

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

void SaveFrameBMP(const char* filename, unsigned char* data, int width, int height)
{
    FILE* f = fopen(filename, "wb");
    if(!f) return;

    BITMAPFILEHEADER bfh;
    BITMAPINFOHEADER bih;

    int size = width * height * 3;

    memset(&bfh, 0, sizeof(bfh));
    memset(&bih, 0, sizeof(bih));

    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = width;
    bih.biHeight = -height;
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = size;

    bfh.bfType = 0x4D42; // "BM"
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = bfh.bfOffBits + size;

    fwrite(&bfh, sizeof(bfh), 1, f);
    fwrite(&bih, sizeof(bih), 1, f);
    fwrite(data, size, 1, f);

    fclose(f);
}

// ======================================================
// GLOBAL
// ======================================================
static volatile LONG g_frameIndex = 0;

static int g_visionState = VISION_STATE_STOPPED;

static int g_debugMode = 0;
static unsigned char g_lastFrameRGB[640 * 480 * 3];
static int g_hasSnapshot = 0;

static float g_smoothX = 0;
static float g_smoothY = 0;
static float g_smoothW = 0;
static float g_smoothH = 0;

static int g_trackingActive = 0;
static DWORD g_lastScanTime = 0;
static char  g_lastScanCode[256] = {0};

static HDC g_hdc = NULL;
static BITMAPINFO g_bmi;

static unsigned char g_rgbBuffer[640 * 480 * 3];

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

static unsigned char g_frameA[640 * 480];
static unsigned char g_frameB[640 * 480];

static int g_useA = 1;
static volatile LONG g_frameReady = 0;

static int g_frameSize = 640 * 480;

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

    /* Fallback de formato: YUY2 primero (lo que convierte el FrameThread),
       luego NV12/MJPG, y si nada se puede fijar, dejar el formato nativo
       del dispositivo (el reader elige). */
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
    g_useA = 1;

    g_hasNewCode = 0;
    g_hasBox = 0;
    g_boxTTL = 0;

    hFrameThread = (HANDLE)_beginthreadex(NULL, 0, FrameThread, NULL, 0, NULL);
    if(!hFrameThread)
    {
        g_running = 0;
        Vision_Stop();
        return 0;
    }

    hDecodeThread = (HANDLE)_beginthreadex(NULL, 0, DecodeThread, NULL, 0, NULL);
    if(!hDecodeThread)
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

    // 1) detener ejecución global
    g_running = 0;
    g_visionState = VISION_STATE_STOPPED;

    // 2) esperar threads ANTES de liberar recursos compartidos
    if(hFrameThread)
    {
        WaitForSingleObject(hFrameThread, 2000);
        CloseHandle(hFrameThread);
        hFrameThread = NULL;
    }

    if(hDecodeThread)
    {
        WaitForSingleObject(hDecodeThread, 2000);
        CloseHandle(hDecodeThread);
        hDecodeThread = NULL;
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

    LeaveCriticalSection(&g_csFrame);

    // 4) liberar Media Foundation reader (ya sin threads activos)
    EnterCriticalSection(&g_csFrame);

    if(g_pReader)
    {
        g_pReader->Release();
        g_pReader = NULL;
    }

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
    MFShutdown();
    CoUninitialize();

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

    // configurar bitmap solo si hay ventana válida
    if(g_hPreview)
    {
        ZeroMemory(&g_bmi, sizeof(g_bmi));

        g_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        g_bmi.bmiHeader.biWidth = 640;
        g_bmi.bmiHeader.biHeight = -480;
        g_bmi.bmiHeader.biPlanes = 1;
        g_bmi.bmiHeader.biBitCount = 24;
        g_bmi.bmiHeader.biCompression = BI_RGB;
    }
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

    FILE* f = fopen(filename, "wb");
    if(!f) return 0;

    const int w = 640;
    const int h = 480;
    const int size = w * h * 3;

    unsigned char* buffer = (unsigned char*)malloc(size);
    if(!buffer)
    {
        fclose(f);
        return 0;
    }

    memcpy(buffer, g_rgbBuffer, size);

    BITMAPFILEHEADER bfh;
    BITMAPINFOHEADER bih;

    ZeroMemory(&bfh, sizeof(bfh));
    ZeroMemory(&bih, sizeof(bih));

    bfh.bfType = 0x4D42;
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = bfh.bfOffBits + size;

    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = w;
    bih.biHeight = -h;
    bih.biPlanes = 1;
    bih.biBitCount = 24;
    bih.biCompression = BI_RGB;

    fwrite(&bfh, sizeof(bfh), 1, f);
    fwrite(&bih, sizeof(bih), 1, f);
    fwrite(buffer, size, 1, f);

    fclose(f);
    free(buffer);

    return 1;
}


// ======================================================
// FRAME THREAD
// ======================================================

unsigned int __stdcall FrameThread(void*)
{
    const int width = 640;
    const int height = 480;
    const int expectedSize = width * height * 2;

    DWORD lastSnapTime = 0;

    EnsureCS();

    while(g_running)
    {
        IMFSourceReader* reader;
        HDC hdc;
        HWND hwnd;

        EnterCriticalSection(&g_csFrame);
        reader = g_pReader;
        hdc    = g_hdc;
        hwnd   = g_hPreview;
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

        if(FAILED(hr) || !pSample)
        {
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
                if(curLen >= expectedSize)
                {
                    EnterCriticalSection(&g_csFrame);

                    unsigned char* dst = g_useA ? g_frameA : g_frameB;

                    for(int i=0,j=0;j<width*height;i+=2,j++)
                        dst[j] = pData[i];

                    MemoryBarrier();

                    g_useA = !g_useA;

                    // El consumidor lee g_frameIndex como 0=g_frameA / 1=g_frameB.
                    // Se publica ya hecho el flip: ese valor es justamente el
                    // buffer que se acabó de escribir. Publicado el valor previo
                    // (como estaba) el decoder leia el frame anterior y el write
                    // del ciclo siguiente caia sobre el buffer en decode.
                    InterlockedExchange(&g_frameIndex, g_useA);

                    // ✅ FIX CLAVE
                    InterlockedExchange(&g_frameReady, 1);

                    LeaveCriticalSection(&g_csFrame);

                    // ===== RGB =====
                    unsigned char* rgb = g_rgbBuffer;

                    for(int i=0,j=0;i+3<expectedSize;i+=4,j+=6)
                    {
                        int y0 = pData[i];
                        int u  = pData[i+1]-128;
                        int y1 = pData[i+2];
                        int v  = pData[i+3]-128;

                        rgb[j+2] = clamp(y0 + (int)(1.402*v));
                        rgb[j+1] = clamp(y0 - (int)(0.344*u + 0.714*v));
                        rgb[j]   = clamp(y0 + (int)(1.772*u));

                        rgb[j+5] = clamp(y1 + (int)(1.402*v));
                        rgb[j+4] = clamp(y1 - (int)(0.344*u + 0.714*v));
                        rgb[j+3] = clamp(y1 + (int)(1.772*u));
                    }

                    if(hdc && hwnd)
                    {
                        StretchDIBits(
                            hdc,
                            0,0,width,height,
                            0,0,width,height,
                            rgb,
                            &g_bmi,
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
                            HPEN pen = CreatePen(PS_SOLID,3,RGB(0,255,0));
                            HGDIOBJ oldPen = SelectObject(hdc,pen);
                            SelectObject(hdc,GetStockObject(NULL_BRUSH));

                            Rectangle(hdc,x,y,x+w,y+h);

                            SelectObject(hdc,oldPen);
                            DeleteObject(pen);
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

    const int width = 640;
    const int height = 480;

    EnsureCS();

    while(g_running)
    {
        unsigned char* frame = NULL;

        // lectura atómica correcta
        if(InterlockedCompareExchange(&g_frameReady, 0, 0) == 0)
        {
            Sleep(2);
            continue;
        }

        EnterCriticalSection(&g_csFrame);

        LONG idx = g_frameIndex;
        frame = (idx == 0) ? g_frameA : g_frameB;

        // consumir frame
        InterlockedExchange(&g_frameReady, 0);

        LeaveCriticalSection(&g_csFrame);

        if(!frame)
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
            ZXing::ImageView img(frame, width, height,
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
                    _beginthreadex(NULL,0,BeepThread,NULL,0,NULL);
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

                _beginthreadex(NULL, 0, BeepThread, NULL, 0, NULL);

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
