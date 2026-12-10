// Gera a imagem 480x320 que o Display.cpp mandaria ao LCD (escala ampliada e nítida)
#include <stdio.h>
#include <stdlib.h>
#include "../../src/Display.h"
#include "../../src/lcd.h"
static uint16_t tela[320][480];
void lcdEnviar(int x, int y, int w, int h, const uint16_t* p, int stride) {
  for (int r = 0; r < h; r++) for (int i = 0; i < w; i++) tela[y + r][x + i] = p[r * stride + i];
}
void lcdPreencher(int x, int y, int w, int h, uint16_t c) {
  c = (c << 8) | (c >> 8);
  for (int r = 0; r < h; r++) for (int i = 0; i < w; i++) tela[y + r][x + i] = c;
}
static void salvar(const char* n) {
  FILE* f = fopen(n, "wb"); fprintf(f, "P6 480 320 255\n");
  for (int y = 0; y < 320; y++) for (int x = 0; x < 480; x++) {
    uint16_t c = tela[y][x]; c = (c << 8) | (c >> 8);
    uint8_t rgb[3] = {(uint8_t)((c >> 11) << 3), (uint8_t)(((c >> 5) & 63) << 2), (uint8_t)((c & 31) << 3)};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
}
int main(int argc, char** argv) {
  // argv[1] = quadro PPM 512xN gerado pelo teste_host; argv[2] = 1 se as linhas são de 512
  FILE* f = fopen(argv[1], "rb"); int w, h; fscanf(f, "P6 %d %d 255", &w, &h); fgetc(f);
  msx::Quadro* q = (msx::Quadro*)calloc(1, sizeof(msx::Quadro));
  const bool largo = atoi(argv[2]);
  q->linhas = h; q->texto80 = argc > 4 && atoi(argv[4]);
  for (int y = 0; y < h; y++) {
    q->largo[y] = largo;
    for (int x = 0; x < 512; x++) {
      uint8_t p[3]; fread(p, 1, 3, f);
      uint16_t c = ((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3); c = (c << 8) | (c >> 8);
      if (largo) q->pix[y][x] = c; else if (!(x & 1)) q->pix[y][x / 2] = c;
      if (x == 0 && y == 0) q->borda = c;
    }
  }
  display::iniciar();
  display::definirEscala(display::Escala::AMPLIADA); display::enviarAgora(q);
  char n[256]; snprintf(n, sizeof n, "%s_ampliada.ppm", argv[3]); salvar(n);
  display::definirEscala(display::Escala::NITIDA); display::enviarAgora(q);
  snprintf(n, sizeof n, "%s_nitida.ppm", argv[3]); salvar(n);
  return 0;
}
