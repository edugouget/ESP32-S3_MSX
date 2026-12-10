// Teste do núcleo do emulador no PC: dá boot numa máquina C-BIOS e grava a tela em PPM.
// Uso: teste_host <maquina 0..2> <quadros> <saida.ppm> [rom] [disco.dsk] [texto para digitar]
#include <stdio.h>
#include <stdlib.h>
#include <vector>
#include "../../src/msx/MSXMotherBoard.h"
using namespace msx;
static ImagemRom ler(const char* c) {
  ImagemRom r; FILE* f = fopen(c, "rb"); if (!f) { printf("faltou %s\n", c); return r; }
  fseek(f, 0, SEEK_END); r.tam = ftell(f); fseek(f, 0, SEEK_SET);
  r.dados = (uint8_t*)malloc((r.tam + 0x1FFF) & ~0x1FFF); memset(r.dados, 0xFF, (r.tam + 0x1FFF) & ~0x1FFF);
  fread(r.dados, 1, r.tam, f); fclose(f); return r;
}
int main(int argc, char** argv) {
  const char* B = "../../sd_exemplo/openmsx/bios/cbios/";
  int m = argc > 1 ? atoi(argv[1]) : 1, quadros = argc > 2 ? atoi(argv[2]) : 300;
  const char* saida = argc > 3 ? argv[3] : "tela.ppm";
  ConfigMaquina cfg; std::string b = B;
  const char* nomes[3][3] = {{"cbios_main_msx2+.rom", "cbios_logo_msx2+.rom", "cbios_sub.rom"},
                             {"cbios_main_msx2.rom", "cbios_logo_msx2.rom", "cbios_sub.rom"},
                             {"cbios_main_msx1.rom", "cbios_logo_msx1.rom", nullptr}};
  cfg.modelo = m == 0 ? Modelo::MSX2P : m == 1 ? Modelo::MSX2 : Modelo::MSX1;
  cfg.principal = ler((b + nomes[m][0]).c_str());
  cfg.logo = ler((b + nomes[m][1]).c_str());
  if (nomes[m][2]) cfg.sub = ler((b + nomes[m][2]).c_str());
  cfg.disco = ler((b + "cbios_disk.rom").c_str()); cfg.estiloFdc = EstiloFDC::NATIONAL;
  MSXMotherBoard mb(cfg);
  if (!mb.ok()) { printf("placa nao ok\n"); return 1; }
  if (argc > 4 && argv[4][0] && strcmp(argv[4], "-")) mb.inserirCartucho(0, ler(argv[4]), TipoRom::AUTO);
  if (argc > 5 && argv[5][0] && strcmp(argv[5], "-")) printf("disco: %d\n", mb.inserirDisco(0, argv[5]));
  mb.reset();
  Quadro* q = (Quadro*)calloc(1, sizeof(Quadro));
  int16_t audio[400];
  uint8_t mat[11]; memset(mat, 0xFF, 11);
  const char* texto = argc > 6 ? argv[6] : "";
  auto tecla = [](char c, int& l, int& b) {
    if (c >= '0' && c <= '7') { l = 0; b = c - '0'; } else if (c == '8' || c == '9') { l = 1; b = c - '8'; }
    else if (c == '-') { l = 1; b = 2; } else if (c == '\n') { l = 7; b = 7; } else if (c == ' ') { l = 8; b = 0; }
    else if (c >= 'a' && c <= 'z') { int i = c - 'a' + 6; l = 2 + i / 8; b = i % 8; } else l = -1;
  };
  size_t pos = 0;
  for (int i = 0; i < quadros; i++) {
    memset(mat, 0xFF, 11);
    if (i >= quadros / 2 && pos < strlen(texto)) {
      int fase = (i - quadros / 2) % 6, l, b;
      tecla(texto[pos], l, b);
      if (fase < 3 && l >= 0) mat[l] &= ~(1 << b);
      if (fase == 5) pos++;
    }
    mb.definirMatriz(mat); mb.executarQuadro(q, true, audio, 367, 22050);
  }
  FILE* f = fopen(saida, "wb");
  fprintf(f, "P6 512 %d 255\n", q->linhas);
  for (int y = 0; y < q->linhas; y++) for (int x = 0; x < 512; x++) {
    uint16_t c = q->largo[y] ? q->pix[y][x] : q->pix[y][x / 2]; c = (c << 8) | (c >> 8);
    uint8_t rgb[3] = {(uint8_t)((c >> 11) << 3), (uint8_t)(((c >> 5) & 63) << 2), (uint8_t)((c & 31) << 3)};
    fwrite(rgb, 1, 3, f);
  }
  fclose(f);
  printf("st: ok %d linhas, borda %04X, pc=%04X\n", q->linhas, q->borda, 0);
  return 0;
}
