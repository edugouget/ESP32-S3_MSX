// Display.cpp - adaptação dos quadros do MSX ao LCD de 480x320 (ver Display.h)
#include "Display.h"

#include <esp_heap_caps.h>
#include <string.h>

#include "config.h"
#include "debug.h"
#include "lcd.h"

namespace display {

namespace {

constexpr int LOTE_LINHAS = 24;   // linhas do LCD por envio (24 x 480 x 2 = 23 KB)

msx::Quadro* q_[3] = {};
msx::Quadro* anterior_ = nullptr;     // o que está no LCD agora (resolução do MSX)
volatile int pendente_ = -1, emUso_ = -1, desenho_ = -1;
portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t tarefa_ = nullptr;
volatile bool pausado_ = false;
volatile bool forcar_ = true;
volatile Escala escala_ = Escala::AMPLIADA;
uint16_t* lote_ = nullptr;
uint16_t linhaTmp_[LCD_LARGURA];
volatile uint32_t fps_ = 0;
uint32_t contFps_ = 0, inicioFps_ = 0;

// Estado do último envio (mudou = redesenha tudo)
uint16_t bordaAnt_ = 0;
uint16_t linhasAnt_ = 0;
bool texto80Ant_ = false;
Escala escalaAnt_ = Escala::AMPLIADA;

inline uint16_t troca(uint16_t c) { return (uint16_t)((c << 8) | (c >> 8)); }
inline uint16_t media(uint16_t a, uint16_t b) {   // média de duas cores (bytes trocados)
  const uint16_t x = troca(a), y = troca(b);
  return troca((uint16_t)(((x & 0xF7DE) >> 1) + ((y & 0xF7DE) >> 1)));
}

// Geometria horizontal de uma linha do MSX no LCD
struct Geo {
  int x0, w;   // área no LCD
};
Geo geometria(bool largo, bool texto80, Escala e) {
  if (largo) return {0, 480};
  return e == Escala::AMPLIADA ? Geo{48, 384} : Geo{112, 256};
}

// Converte uma linha do MSX em uma linha do LCD (480 pixels, com as bordas)
void converterLinha(const uint16_t* src, bool largo, bool texto80, Escala e, uint16_t borda, uint16_t* dst) {
  if (largo) {
    if (texto80 || e == Escala::NITIDA) {
      memcpy(dst, src + 16, 480 * sizeof(uint16_t));   // corta 16 pixels de cada lado
    } else {
      // 512 -> 480: cada 16 pixels viram 15 (os do meio são misturados)
      for (int b = 0; b < 32; b++) {
        const uint16_t* s = src + b * 16;
        uint16_t* d = dst + b * 15;
        for (int i = 0; i < 7; i++) d[i] = s[i];
        d[7] = media(s[7], s[8]);
        for (int i = 8; i < 15; i++) d[i] = s[i + 1];
      }
    }
    return;
  }
  const Geo g = geometria(false, texto80, e);
  for (int i = 0; i < g.x0; i++) dst[i] = borda;
  for (int i = g.x0 + g.w; i < 480; i++) dst[i] = borda;
  uint16_t* d = dst + g.x0;
  if (e == Escala::NITIDA) {
    memcpy(d, src, 256 * sizeof(uint16_t));
  } else {
    for (int i = 0; i < 128; i++) {   // 2 pixels -> 3
      d[0] = src[0];
      d[1] = src[0];
      d[2] = src[1];
      d += 3;
      src += 2;
    }
  }
}

// Faixa do LCD (x) afetada pelos pixels [a, b] de uma linha do MSX
void faixaLcd(int a, int b, bool largo, bool texto80, Escala e, int& x0, int& x1) {
  if (largo) {
    if (texto80 || e == Escala::NITIDA) { x0 = a - 16; x1 = b - 16; }
    else { x0 = a * 15 / 16 - 1; x1 = b * 15 / 16 + 1; }
  } else {
    const Geo g = geometria(false, texto80, e);
    if (e == Escala::NITIDA) { x0 = g.x0 + a; x1 = g.x0 + b; }
    else { x0 = g.x0 + a * 3 / 2; x1 = g.x0 + b * 3 / 2 + 1; }
  }
  if (x0 < 0) x0 = 0;
  if (x1 > 479) x1 = 479;
}

// Linhas do LCD de uma linha do MSX: [y, y + n)
inline void linhasLcd(int l, int linhas, Escala e, int& y, int& n) {
  if (e == Escala::NITIDA) {
    y = (LCD_ALTURA - linhas) / 2 + l;
    n = 1;
  } else {
    const int topo = (LCD_ALTURA - linhas * 3 / 2) / 2;
    y = topo + (l * 3) / 2;
    n = ((l + 1) * 3) / 2 - (l * 3) / 2;
  }
}

void enviar(const msx::Quadro* q) {
  const Escala e = escala_;
  const int linhas = q->linhas;
  bool tudo = forcar_ || q->borda != bordaAnt_ || linhas != linhasAnt_ || q->texto80 != texto80Ant_ ||
              e != escalaAnt_;
  forcar_ = false;

  if (tudo) {
    // Margens de cima e de baixo com a cor da borda
    int yTopo, n;
    linhasLcd(0, linhas, e, yTopo, n);
    int yFim, nFim;
    linhasLcd(linhas - 1, linhas, e, yFim, nFim);
    yFim += nFim;
    const uint16_t borda = troca(q->borda);
    if (yTopo > 0) lcdPreencher(0, 0, LCD_LARGURA, yTopo, borda);
    if (yFim < LCD_ALTURA) lcdPreencher(0, yFim, LCD_LARGURA, LCD_ALTURA - yFim, borda);
    bordaAnt_ = q->borda;
    linhasAnt_ = linhas;
    texto80Ant_ = q->texto80;
    escalaAnt_ = e;
  }

  // Agrupa linhas seguidas que mudaram e manda cada grupo de uma vez
  int l = 0;
  while (l < linhas) {
    int gx0 = 480, gx1 = -1, gIni = l, gLinhasLcd = 0;
    int nGrupo = 0;
    while (l < linhas) {
      const uint16_t* a = q->pix[l];
      const uint16_t* b = anterior_->pix[l];
      const bool largo = q->largo[l];
      const int largura = largo ? 512 : 256;
      int p = 0, u = -1;
      if (tudo || largo != anterior_->largo[l]) {
        p = 0;
        u = largura - 1;
      } else {
        while (p < largura && a[p] == b[p]) p++;
        if (p < largura) {
          u = largura - 1;
          while (a[u] == b[u]) u--;
        }
      }
      if (u < 0) break;   // linha igual: fecha o grupo
      int x0, x1;
      if (tudo || largo != anterior_->largo[l]) { x0 = 0; x1 = 479; }
      else faixaLcd(p, u, largo, q->texto80, e, x0, x1);
      int y, n;
      linhasLcd(l, linhas, e, y, n);
      if (gLinhasLcd + n > LOTE_LINHAS) break;
      if (x0 < gx0) gx0 = x0;
      if (x1 > gx1) gx1 = x1;
      gLinhasLcd += n;
      nGrupo++;
      l++;
    }
    if (nGrupo == 0) {   // linha l não mudou
      l++;
      continue;
    }
    // Monta o retângulo [gx0, gx1] x (linhas do grupo) e envia
    const int w = gx1 - gx0 + 1;
    int yIni, nTmp;
    linhasLcd(gIni, linhas, e, yIni, nTmp);
    int linhaLote = 0;
    for (int i = 0; i < nGrupo; i++) {
      const int ln = gIni + i;
      converterLinha(q->pix[ln], q->largo[ln], q->texto80, e, q->borda, linhaTmp_);
      int y, n;
      linhasLcd(ln, linhas, e, y, n);
      for (int k = 0; k < n; k++) memcpy(lote_ + (size_t)(linhaLote++) * w, linhaTmp_ + gx0, w * sizeof(uint16_t));
      // guarda o que foi enviado
      memcpy(anterior_->pix[ln], q->pix[ln], (q->largo[ln] ? 512 : 256) * sizeof(uint16_t));
      anterior_->largo[ln] = q->largo[ln];
    }
    lcdEnviar(gx0, yIni, w, linhaLote, lote_, w);
  }

  contFps_++;
  const uint32_t agora = millis();
  if (agora - inicioFps_ >= 1000) {
    fps_ = contFps_;
    contFps_ = 0;
    inicioFps_ = agora;
  }
}

void tarefa(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (pausado_) continue;
    portENTER_CRITICAL(&mux_);
    const int idx = pendente_;
    pendente_ = -1;
    emUso_ = idx;
    portEXIT_CRITICAL(&mux_);
    if (idx >= 0) enviar(q_[idx]);
    portENTER_CRITICAL(&mux_);
    emUso_ = -1;
    portEXIT_CRITICAL(&mux_);
  }
}

}  // namespace

bool iniciar() {
  for (auto& q : q_) {
    q = (msx::Quadro*)heap_caps_calloc(1, sizeof(msx::Quadro), MALLOC_CAP_SPIRAM);
    if (!q) return false;
  }
  anterior_ = (msx::Quadro*)heap_caps_calloc(1, sizeof(msx::Quadro), MALLOC_CAP_SPIRAM);
  lote_ = (uint16_t*)heap_caps_malloc(LCD_LARGURA * LOTE_LINHAS * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
  if (!anterior_ || !lote_) return false;
  return xTaskCreatePinnedToCore(tarefa, "lcd", 6144, nullptr, 3, &tarefa_, 0) == pdPASS;
}

msx::Quadro* quadroParaDesenhar() {
  msx::Quadro* q = nullptr;
  portENTER_CRITICAL(&mux_);
  // Só desenha se o LCD já pegou o quadro anterior (senão o trabalho seria jogado fora)
  if (pendente_ < 0 && !pausado_) {
    for (int i = 0; i < 3; i++) {
      if (i != emUso_ && i != pendente_) {
        desenho_ = i;
        q = q_[i];
        break;
      }
    }
  }
  portEXIT_CRITICAL(&mux_);
  return q;
}

void quadroPronto(msx::Quadro* q) {
  if (!q) return;
  portENTER_CRITICAL(&mux_);
  pendente_ = desenho_;
  desenho_ = -1;
  portEXIT_CRITICAL(&mux_);
  xTaskNotifyGive(tarefa_);
}

void pausar(bool pausa) {
  if (pausa) {
    pausado_ = true;
    for (;;) {
      portENTER_CRITICAL(&mux_);
      const bool livre = emUso_ < 0;
      pendente_ = -1;
      portEXIT_CRITICAL(&mux_);
      if (livre) break;
      delay(2);
    }
  } else {
    forcar_ = true;
    pausado_ = false;
  }
}

void redesenharTudo() { forcar_ = true; }
void definirEscala(Escala e) { escala_ = e; forcar_ = true; }
Escala escala() { return escala_; }
uint32_t quadrosPorSegundoLcd() { return fps_; }

#ifdef TESTE_HOST
void enviarAgora(const msx::Quadro* q) { enviar(q); }
#endif

}  // namespace display
