#include <windows.h>
#include "VisionEngineMT.h"
#include <hbapi.h>

// ============================
// HARBOUR EXPORTS
// ============================

HB_FUNC(VISION_SAVESNAPSHOT)
{
    hb_retni(Vision_SaveSnapshot(hb_parc(1)));
}

HB_FUNC(VISION_SETDEBUG)
{
    Vision_SetDebug(hb_parni(1));
}

HB_FUNC(VISION_INIT)
{
    hb_retni(Vision_Init(hb_parni(1)));
}

HB_FUNC(VISION_STOP)
{
    Vision_Stop();
}

HB_FUNC(VISION_HASNEWQR)
{
    hb_retni(Vision_HasNewQR());
}

HB_FUNC(VISION_GETSTATS)
{
    hb_retc(Vision_GetStats());
}

HB_FUNC(VISION_GETQR)
{
    hb_retc(Vision_GetQR());
}

HB_FUNC( VISION_GETTYPE )
{
    hb_retc( Vision_GetType() );
}

HB_FUNC(VISION_GETLOG)
{
    hb_retc(Vision_GetLog());
}

HB_FUNC(VISION_DECODEFILE)
{
    hb_retni(Vision_DecodeFile(hb_parc(1)));
}

HB_FUNC(VISION_COUNTDEVICES)
{
    hb_retni(Vision_CountDevices());
}

HB_FUNC(VISION_GETDEVICENAME)
{
    hb_retc(Vision_GetDeviceName(hb_parni(1)));
}

HB_FUNC(VISION_SETFRAME)
{
    Vision_SetFrame((unsigned char*)hb_parptr(1), hb_parni(2));
}

HB_FUNC(VISION_SETPREVIEWWINDOW)
{
  Vision_SetPreviewWindow((HWND)(HB_PTRUINT)hb_parnll(1));
}

HB_FUNC(VISION_GETCAMERAINFO)
{
    hb_retc(Vision_GetCameraInfo());
}

HB_FUNC(VISION_GETCAMERAFORMATS)
{
    hb_retc(Vision_GetCameraFormats());
}

HB_FUNC(VISION_SETCAMERAFORMAT)
{
    hb_retni(Vision_SetCameraFormat(hb_parc(1)));
}
