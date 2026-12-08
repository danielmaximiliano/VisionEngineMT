#pragma once
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================
// SNAPSHOT
// ============================
int Vision_SaveSnapshot(const char* filename);

// ============================
// CORE ENGINE
// ============================
int  Vision_Init(int deviceIndex);
int  Vision_HasNewQR();
// Linea con los contadores del motor. Ver la funcion en el .cpp para el
// predicado exacto de cada numero.
const char* Vision_GetStats();
const char* Vision_GetType();
const char* Vision_GetQR();
const char* Vision_GetLog();
int  Vision_CountDevices();
const char* Vision_GetDeviceName(int);
// Decodifica un archivo de imagen (jpg/png/bmp/gif). Devuelve:
// 0 = no pudo cargar el archivo, 1 = barcode encontrado,
// 2 = imagen cargada pero sin barcode legible
int  Vision_DecodeFile(const char* path);
void Vision_Stop();

// ============================
// CAMERA FORMAT
// ============================
// Formato efectivo: "ANCHOxALTO|FORMATO|FPS|STRIDE" ("NO CAMERA" si no hay)
const char* Vision_GetCameraInfo();
// Formatos nativos separados por ';' (cada uno sirve para SetCameraFormat)
const char* Vision_GetCameraFormats();
// 1 ok, 0 sin camara, -1 descriptor invalido, -2 no existe en la camara,
// -3 la camara lo rechazo (se restauro el anterior), -4 threads no pararon
int  Vision_SetCameraFormat(const char* descriptor);

// ============================
// INPUT / OUTPUT
// ============================
void Vision_SetFrame(unsigned char*, int);
void Vision_SetPreviewWindow(HWND);

// ============================
// DEBUG CONTROL
// ============================
void Vision_SetDebug(int);

#ifdef __cplusplus
}
#endif