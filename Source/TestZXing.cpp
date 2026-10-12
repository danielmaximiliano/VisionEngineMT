// ============================================================
// TestZXing.cpp -- smoke test de Lib\libZXing.a sin webcam.
//
// 1) Genera un QR con ZXing (MultiFormatWriter)
// 2) Lo releer con ReadBarcodes() (mismo camino que DecodeThread)
// 3) Verifica ademas un Code128 y un EAN13 generados/releidos
//
// Salida 0 = OK. Compilar/enlazar con Lib\libZXing.a
// (ver Source\BuildTestZXing.bat).
// ============================================================

#include <cstdio>
#include <string>
#include <vector>

#include "BitMatrix.h"
#include "MultiFormatWriter.h"
#include "ReadBarcode.h"

using namespace ZXing;

static int g_fail = 0;

static void Check(const char* name, const char* expected,
                  const Barcodes& results)
{
    if(results.empty())
    {
        printf("FAIL %-10s : sin resultados\n", name);
        g_fail++;
        return;
    }

    std::string text = results[0].text();
    std::string fmt  = ToString(results[0].format());

    if(text == expected)
        printf("OK   %-10s : [%s] \"%s\"\n", name, fmt.c_str(), text.c_str());
    else
    {
        printf("FAIL %-10s : [%s] \"%s\" (esperado \"%s\")\n",
               name, fmt.c_str(), text.c_str(), expected);
        g_fail++;
    }
}

static Barcodes Scan(const BitMatrix& matrix)
{
    int w = matrix.width();
    int h = matrix.height();

    std::vector<uint8_t> gray(w * h);
    for(int y = 0; y < h; y++)
        for(int x = 0; x < w; x++)
            gray[(size_t)y * w + x] = matrix.get(x, y) ? 0 : 255;

    ImageView img(gray.data(), w, h, ImageFormat::Lum, w);

    ReaderOptions opts;
    opts.setTryHarder(true)
        .setTryRotate(true)
        .setTextMode(TextMode::Plain);

    return ReadBarcodes(img, opts);
}

int main()
{
    // --- QR (como el demo via webcam) ---
    {
        MultiFormatWriter writer(BarcodeFormat::QRCode);
        writer.setEncoding(CharacterSet::UTF8);
        writer.setMargin(4);
        writer.setEccLevel(2);

        Check("QRCode", "HOLA-MODERNFLYOUT-ZXING-2026",
              Scan(writer.encode("HOLA-MODERNFLYOUT-ZXING-2026", 240, 240)));
    }

    // --- Code128 ---
    {
        MultiFormatWriter writer(BarcodeFormat::Code128);
        writer.setMargin(8);

        Check("Code128", "MODERN-12345",
              Scan(writer.encode("MODERN-12345", 400, 100)));
    }

    // --- EAN13 (12 digitos + checksum calculado por el encoder) ---
    {
        MultiFormatWriter writer(BarcodeFormat::EAN13);
        writer.setMargin(8);

        Check("EAN13", "5901234123457",
              Scan(writer.encode("5901234123457", 300, 100)));
    }

    if(g_fail == 0)
        printf("TODOS LOS TESTS OK\n");
    else
        printf("%d TEST(S) FALLARON\n", g_fail);

    return g_fail;
}
