#include "gui.ch"

FUNCTION Main()

   LOCAL i, nCams, aCams := {}
   PUBLIC aGridData := {}
   PUBLIC nCamCount := 0
   PUBLIC nVisionPanelHandle := 0
   PUBLIC lDebugMode := .F.

   IF FILE("vision.log")
      FERASE("vision.log")
   ENDIF

   nCams := VISION_COUNTDEVICES()
   nCamCount := nCams

   IF nCams == 0
      aCams := {"SIN HARDWARE DETECTADO"}
   ELSE
      FOR i := 0 TO nCams - 1
         AADD(aCams, VISION_GETDEVICENAME(i))
      NEXT
   ENDIF

   DEFINE WINDOW Form_1 ;
      AT 0,0 WIDTH 700 HEIGHT 740 ;
      TITLE "VisionEngine Multithreading with ZXing-C++" MAIN ;
	  ICON 'VisionEngine';
      BACKCOLOR { 245, 247, 250 } ;
      ON INIT StartInit() ;
      ON RELEASE VISION_STOP()

      @ 5,15 IMAGE Panel_1 PICTURE "" ;
         WIDTH 640 HEIGHT 480 ;
         STRETCH

      @ 492,15 COMBOBOX Combo_Cam ITEMS aCams VALUE 1 WIDTH 250
	  
      @ 488,575 BUTTON Btn_Config ;
         CAPTION NIL;
         PICTURE "Settings" ;
         TOOLTIP "Camera format, resolution and debug settings" ;
         ACTION OpenCameraConfig() ;
		   WIDTH 100 HEIGHT 32

      @ 674,15 LABEL Lbl_Stats ;
         WIDTH 650 HEIGHT 20 ;
         VALUE "sin lecturas todavia" ;
         TOOLTIP "camara: frames = los que fueron al reader; lecturas = frames con al menos un codigo valido; repetidas = rachas de 3 frames con el ultimo codigo ya publicado.  publicadas = beeps (camara y archivo).  pisadas = publicaciones que llegaron antes de que la UI consumiera la anterior (slot unico => se pierde una fila).  archivo: ok / sin-codigo / no-cargo" ;
         BACKCOLOR { 245, 247, 250 }

      @ 488,265 BUTTON Button_1 ;
         CAPTION "Save Snapshot" ;
         PICTURE "Save" ;
         LEFT ;
         TOOLTIP "Save current camera frame to debug_frame.bmp" ;
         ACTION SaveFrame() ;
         WIDTH 155 HEIGHT 32

      @ 488,420 BUTTON Btn_Image ;
         CAPTION "Decode Image" ;
         PICTURE "Decode" ;
         LEFT ;
         TOOLTIP "Open an image file and decode its barcode (QR, DataMatrix, Aztec, PDF417, EAN-13, EAN-8, UPC-A, UPC-E, Code 128, Code 39, Code 93, Codabar, ITF)" ;
         ACTION DecodeImageFile() ;
         WIDTH 155 HEIGHT 32

      @ 528,15 GRID Grid_Scans ;
         WIDTH 650 HEIGHT 140 ;
         HEADERS { "Tipo", hb_UTF8ToStr( "Código" ), "Time" };
        WIDTHS {60,500,80} 
		
		
      DEFINE TIMER Timer_UI OF Form_1 ;
         INTERVAL 100 ;
         ACTION UpdateQR()

   END WINDOW

   /* Initialize static UI while the definition context is still current.
      HMG 3.6 exposes the same controls during ON INIT, but the Workspace
      compatibility callback can run in an isolated Harbour context. */
   IF File( GetStartUpFolder() + "\Image\ZXing.png" )
      Form_1.Panel_1.Picture := GetStartUpFolder() + "\Image\ZXing.png"
   ENDIF
   IF nCamCount == 0
      Form_1.Grid_Scans.AddItem( { "INFO", "Sin camara: use 'Decodificar Imagen...' o conecte un dispositivo", TIME() } )
   ENDIF
   nVisionPanelHandle := GetControlHandle( "Panel_1", "Form_1" )

   CENTER WINDOW Form_1
   ACTIVATE WINDOW Form_1

RETURN NIL


FUNCTION StartInit()

   LOCAL cWelcome

   cWelcome := GetStartUpFolder() + "\Image\ZXing.png"
   DEFINE TIMER Timer_Start OF Form_1 ;
      INTERVAL 100 ;
      ACTION StartApp()

RETURN NIL


FUNCTION StartApp()

   LOCAL hWnd

   IF IsControlDefined("Timer_Start","Form_1")
      Form_1.Timer_Start.Release
   ENDIF

   hWnd := nVisionPanelHandle
   IF Empty( hWnd ) .OR. hWnd == 0
      hWnd := GetControlHandle("Panel_1","Form_1")
   ENDIF
   IF Empty(hWnd) .OR. hWnd == 0
      RETURN NIL
   ENDIF

   // preview y decodificacion por archivo funcionan sin camara
   VISION_SETPREVIEWWINDOW(hWnd)
   VISION_SETDEBUG(0)

   IF nCamCount == 0
      RETURN NIL
   ENDIF

   IF Form_1.Combo_Cam.Value > 0
      VISION_INIT(Form_1.Combo_Cam.Value - 1)
   ENDIF

RETURN NIL


FUNCTION DecodeImageFile()

   LOCAL cFile, nRet, cDir

   // pickup siempre en <carpeta del exe>\Image
   cDir := GetStartUpFolder() + "\Image"


   cFile := GetFile( { { "Imagenes", "*.jpg;*.jpeg;*.png;*.bmp;*.gif" } }, ;
                      "Seleccionar imagen con codigo", ;
                      cDir, , .T. )

   IF Empty(cFile)
      RETURN NIL
   ENDIF

   // el control IMAGE (con STRETCH) escala la imagen al area del panel
   Form_1.Panel_1.Picture := cFile

   nRet := VISION_DECODEFILE(cFile)

   IF nRet == 0
      MSGSTOP( "No se pudo cargar la imagen:" + CRLF + cFile + CRLF + ;
               "Formatos soportados: jpg, png, bmp, gif", "VisionEngine MT" )
   ELSEIF nRet == 2
      MSGINFO( "Imagen cargada pero no se detecto ningun codigo." + CRLF + ;
               "Formatos leibles: QR, DataMatrix, Aztec, PDF417, EAN-13, EAN-8, UPC-A, UPC-E, Code 128, Code 39, Code 93, Codabar, ITF", "VisionEngine MT" )
   ENDIF
   // nRet == 1: el timer UI toma VISION_HASNEWQR() y agrega la fila a la grilla

RETURN NIL


FUNCTION SaveFrame()

   IF VISION_SAVESNAPSHOT("debug_frame.bmp") == 1
      MSGINFO("Snapshot guardado")
   ELSE
      MSGSTOP("No hay frame disponible")
   ENDIF

RETURN NIL


FUNCTION ToggleDebug()

   lDebugMode := GetProperty( "CameraConfig", "chkDebug", "VALUE" )
   IF lDebugMode
      VISION_SETDEBUG(1)
   ELSE
      VISION_SETDEBUG(0)
   ENDIF

RETURN NIL


FUNCTION OpenCameraConfig()

   LOCAL cInfo := VISION_GETCAMERAINFO()
   LOCAL cFormats := VISION_GETCAMERAFORMATS()
   LOCAL aFormats := {}

   IF ! Empty( cFormats ) .AND. cFormats != "NONE" .AND. cFormats != "NO CAMERA"
      aFormats := hb_ATokens( cFormats, ";" )
   ELSE
      AAdd( aFormats, "No camera formats available" )
   ENDIF

   IF IsWindowDefined( CameraConfig )
      RELEASE WINDOW CameraConfig
   ENDIF

   DEFINE WINDOW CameraConfig ;
      AT 0,0 WIDTH 560 HEIGHT 330 ;
      TITLE "Camera configuration" ;
      MODAL ;
      BACKCOLOR { 245, 247, 250 }

      @ 18,18 LABEL Lbl_Current ;
         VALUE "Current: " + cInfo ;
         WIDTH 510 HEIGHT 22

      @ 48,18 LABEL Lbl_Available ;
         VALUE "Available capture formats (Width x Height | Format | FPS | Stride)" ;
         WIDTH 510 HEIGHT 22

      @ 75,18 LISTBOX Lst_Formats ;
         ITEMS aFormats ;
         WIDTH 510 HEIGHT 135 ;
         VALUE 1

      @ 225,18 CHECKBOX chkDebug ;
         CAPTION "Debug (save the latest frame automatically)" ;
         VALUE lDebugMode ;
         WIDTH 360 HEIGHT 28 ;
         ON CHANGE ToggleDebug()

      @ 270,420 BUTTON Btn_Close ;
         CAPTION "Close" ;
         WIDTH 108 HEIGHT 30 ;
         ACTION CloseCameraConfig()

   END WINDOW

   CENTER WINDOW CameraConfig
   ACTIVATE WINDOW CameraConfig

RETURN NIL


FUNCTION CloseCameraConfig()
   IF IsWindowDefined( CameraConfig )
      RELEASE WINDOW CameraConfig
   ENDIF
RETURN NIL


FUNCTION UpdateQR()

   LOCAL cQR, cType, aRow

   // los contadores del motor se refrescan siempre, haya o no codigo nuevo
   Form_1.Lbl_Stats.Value := VISION_GETSTATS()

   IF VISION_HASNEWQR() == 1

      cQR   := VISION_GETQR()
      cType := ALLTRIM( STRTRAN( VISION_GETTYPE(), CHR(0), "" ) )

      IF Len(cType) == 0
         cType := "UNKNOWN"
      ENDIF

      IF !EMPTY(cQR)

         aRow := { cType, cQR, TIME() }

         Form_1.Grid_Scans.AddItem(aRow)

         IF Form_1.Grid_Scans.ItemCount > 100
            Form_1.Grid_Scans.DeleteItem(1)
         ENDIF

         Form_1.Grid_Scans.Value := Form_1.Grid_Scans.ItemCount

      ENDIF

   ENDIF

RETURN NIL

PROCEDURE MostrarConfigCamara()
   LOCAL cInfo, aP, cFmts, aFmts, c, cTxt

   cInfo := VISION_GETCAMERAINFO()      // "640x480|YUY2|30.00|1280"
   IF cInfo == "NO CAMERA" .OR. cInfo == "ERROR"
      MsgStop( "Camara no inicializada: " + cInfo )
      RETURN
   ENDIF

   aP := hb_ATokens( cInfo, "|" )       // {ancho x alto, formato, fps, stride}
   cTxt := "Actual: " + aP[1] + "  formato " + aP[2] + "  " + aP[3] + " fps" + hb_eol() + hb_eol()
   cTxt += "Nativos:" + hb_eol()

   cFmts := VISION_GETCAMERAFORMATS()
   IF ! ( cFmts == "NONE" .OR. cFmts == "NO CAMERA" )
      aFmts := hb_ATokens( cFmts, ";" )
      FOR EACH c IN aFmts
         cTxt += "  " + StrTran( c, "|", "  " ) + hb_eol()
      NEXT
   ENDIF

   MsgInfo( cTxt, "Config camara" )
RETURN
