#pragma once
/*
  VDP.h - Processador de vídeo do MSX (equivalente ao VDP/VDPCmdEngine/SpriteChecker do
  openMSX, simplificado para o ESP32-S3).

  - TMS9918 (MSX1), V9938 (MSX2) e V9958 (MSX2+, modos YJK das SCREEN 10/11/12).
  - Todos os modos: TEXT1, TEXT2 (80 colunas, com piscar), MULTICOLOR, GRAPHIC1..7.
  - Sprites modo 1 e 2 (8 por linha, cor por linha, CC/IC), colisão e 5º/9º sprite.
  - Motor de comandos (HMMC, YMMM, HMMM, HMMV, LMMC, LMCM, LMMM, LMMV, LINE, SRCH, PSET,
    POINT) executado de uma vez (sem o tempo real do VDP).
  - Desenha linha a linha em um Quadro na resolução do MSX (256 ou 512 pixels por linha,
    até 212 linhas). A adaptação ao LCD de 480x320 é feita depois (Display.h).
*/
#include <stdint.h>

namespace msx {

class MSXMotherBoard;

enum class VersaoVDP : uint8_t { TMS9918, V9938, V9958 };

// Um quadro na resolução do MSX. Pixels em RGB565 com os bytes já trocados (formato que o
// LCD recebe).
struct Quadro {
  static constexpr int MAX_LINHAS = 212;
  static constexpr int MAX_LARGURA = 512;
  uint16_t pix[MAX_LINHAS][MAX_LARGURA];
  uint8_t largo[MAX_LINHAS];    // 1 = linha de 512 pixels, 0 = 256
  uint16_t linhas;              // 192 ou 212
  uint16_t borda;               // cor da borda (RGB565 trocado)
  bool texto80;                 // modo TEXT2: os 480 pixels do meio são o texto
};

class VDP {
 public:
  VDP(MSXMotherBoard& mb, VersaoVDP versao);
  ~VDP();
  bool ok() const { return vram_ != nullptr; }
  void reset();
  VersaoVDP versao() const { return versao_; }

  // Portas 0x98..0x9B
  uint8_t lerPorta(uint8_t porta);
  void escreverPorta(uint8_t porta, uint8_t v);

  // Temporização (chamado pela placa-mãe a cada linha)
  int linhasPorQuadro() const { return (regs_[9] & 0x02) ? 313 : 262; }
  int linhasAtivas() const { return (versao_ != VersaoVDP::TMS9918 && (regs_[9] & 0x80)) ? 212 : 192; }
  void iniciarQuadro(Quadro* q, bool desenhar);
  void linha(int l);            // desenha a linha l da área ativa (e confere a int. de linha)
  void inicioVblank();          // fim da área ativa: interrupção de VBLANK
  void fimQuadro();

 private:
  MSXMotherBoard& mb_;
  VersaoVDP versao_;
  uint8_t* vram_ = nullptr;
  uint32_t vramMask_;
  uint8_t regs_[64];
  uint8_t status_[10];
  uint16_t paleta_[16];         // 9 bits: GGG RRR BBB (0x0GRB)
  uint16_t rgbPaleta_[16];      // RGB565 trocado
  uint32_t endereco_ = 0;       // ponteiro da VRAM (17 bits)
  uint8_t latch_ = 0;
  bool segundoByte_ = false;
  uint8_t bufLeitura_ = 0;
  bool latchPaleta_ = false;
  uint8_t bytePaleta_ = 0;

  Quadro* quadro_ = nullptr;
  bool desenhar_ = true;
  int contPiscar_ = 0;
  bool piscarAceso_ = false;

  // Sprites da linha atual
  uint8_t sprCor_[256];          // 0 = sem sprite; senão cor + 1 (G5: cor crua + 1)
  bool sprLinha_ = false;

  void atualizarIRQ();
  void escreverRegistrador(int r, uint8_t v);
  void calcularPaleta(int i);
  int modo() const;              // ver enum em VDP.cpp
  bool modoBitmap() const;
  uint32_t enderecoCpu(uint32_t a) const;   // G6/G7: endereço intercalado
  uint8_t lerVram();
  void escreverVram(uint8_t v);

  // Desenho
  uint16_t corFundo() const;
  void desenharLinha(int l, uint16_t* out, bool& largo);
  void sprites(int l);
  void spritesModo1(int l);
  void spritesModo2(int l);
  uint16_t yjk(int y, int j, int k) const;

  // Motor de comandos (VDPCmd.cpp)
  struct Cmd {
    bool ativo = false;
    uint8_t op = 0, logop = 0;
    int sx, sy, dx, dy, nx, ny, x, y, cx, cy, n;
    int dix, diy;
    int largura, ppb;
  } cmd_;
  void iniciarComando(uint8_t v);
  void terminarComando();
  void cmdEscreverCor();         // CPU escreveu R44 (HMMC/LMMC)
  void cmdLerCor();              // CPU leu S7 (LMCM)
  uint32_t endPixel(int x, int y) const;
  uint8_t lerPixel(int x, int y) const;
  void escreverPixel(int x, int y, uint8_t c, uint8_t logop);
  uint8_t lerByte(int x, int y) const;
  void escreverByte(int x, int y, uint8_t v);
  void avancarBloco();           // próximo pixel/byte de HMMC/LMMC/LMCM

  friend class MSXMotherBoard;
};

}  // namespace msx
