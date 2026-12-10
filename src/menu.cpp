// menu.cpp - menu do emulador (ver menu.h)
#include "menu.h"

#include <TFT_eSPI.h>

#include <algorithm>
#include <vector>

#include "Display.h"
#include "config.h"
#include "disco_sd.h"
#include "emulador.h"
#include "lcd.h"
#include "teclado_msx.h"
#include "usb_keyboard.h"

namespace menu {

namespace {

// Cores (RGB565)
constexpr uint16_t COR_FUNDO = 0x0010;      // azul escuro (tela do MSX)
constexpr uint16_t COR_TITULO = 0x2A7F;
constexpr uint16_t COR_TEXTO = TFT_WHITE;
constexpr uint16_t COR_SEL = 0x05FF;
constexpr uint16_t COR_TEXTO_SEL = TFT_BLACK;
constexpr uint16_t COR_DICA = 0xBDF7;
constexpr uint16_t COR_BOTAO = 0x18E3;

constexpr int TOPO = 40;
constexpr int ALT_ITEM = 30;
constexpr int N_VISIVEIS = 8;
constexpr int RODAPE_Y = TOPO + ALT_ITEM * N_VISIVEIS + 4;   // 284

enum Tecla { NADA, CIMA, BAIXO, OK, VOLTAR, PAG_CIMA, PAG_BAIXO, TOQUE, NUMERO };
struct Entrada {
  Tecla t = NADA;
  int x = 0, y = 0;
  int num = 0;   // NUMERO: 1..8 = linha visível
};

bool toqueAnterior = true;   // o toque que abriu o menu só vale depois de soltar

Entrada lerEntrada() {
  Entrada e;
  KeyEvent ev;
  while (UsbKeyboard::poll(ev)) {
    if (!ev.pressed) continue;
    switch (ev.keycode) {
      // Setas, ou W/S, K/J e Tab (teclados compactos como o Corne têm as setas numa camada)
      case 0x52: case 0x1A: case 0x0E: e.t = CIMA; return e;          // cima, W, K
      case 0x51: case 0x16: case 0x0D: case 0x2B: e.t = BAIXO; return e;  // baixo, S, J, Tab
      case 0x1E: case 0x1F: case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25:
        e.t = NUMERO;                                                  // 1..8: escolhe a linha
        e.num = ev.keycode - 0x1E + 1;
        return e;
      case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F: case 0x60:
        e.t = NUMERO;                                                  // 1..8 do teclado numérico
        e.num = ev.keycode - 0x59 + 1;
        return e;
      case 0x28: case 0x58: case 0x2C: e.t = OK; return e;           // Enter, Enter numérico, espaço
      case 0x29: case 0x45: case 0x2A: e.t = VOLTAR; return e;       // Esc, F12, Backspace
      case 0x4B: case 0x50: e.t = PAG_CIMA; return e;                // PgUp, esquerda
      case 0x4E: case 0x4F: e.t = PAG_BAIXO; return e;               // PgDn, direita
      default: break;
    }
  }
  int x, y;
  const bool t = lcdToque(x, y);
  if (t && !toqueAnterior) {
    e.t = TOQUE;
    e.x = x;
    e.y = y;
  }
  toqueAnterior = t;
  return e;
}

Entrada esperarEntrada() {
  for (;;) {
    const Entrada e = lerEntrada();
    if (e.t != NADA) return e;
    delay(20);
  }
}

String cortar(TFT_eSPI& tft, const String& s, int largura, int fonte) {
  if (tft.textWidth(s, fonte) <= largura) return s;
  String r = s;
  while (r.length() > 1 && tft.textWidth(r + "...", fonte) > largura) r.remove(r.length() - 1);
  return r + "...";
}

void desenharTitulo(const char* titulo) {
  TFT_eSPI& tft = lcdTft();
  tft.fillRect(0, 0, LCD_LARGURA, TOPO - 4, COR_TITULO);
  tft.setTextColor(COR_TEXTO, COR_TITULO);
  tft.setTextDatum(ML_DATUM);
  tft.drawString(cortar(tft, titulo, LCD_LARGURA - 20, 4), 10, (TOPO - 4) / 2, 4);
}

void desenharRodape(const char* esq, const char* meio, const char* dir) {
  TFT_eSPI& tft = lcdTft();
  tft.fillRect(0, RODAPE_Y, LCD_LARGURA, LCD_ALTURA - RODAPE_Y, COR_FUNDO);
  const char* rot[3] = {esq, meio, dir};
  for (int i = 0; i < 3; i++) {
    if (!rot[i]) continue;
    const int x = 4 + i * 159;
    tft.fillRoundRect(x, RODAPE_Y + 2, 152, LCD_ALTURA - RODAPE_Y - 4, 6, COR_BOTAO);
    tft.setTextColor(COR_TEXTO, COR_BOTAO);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(rot[i], x + 76, RODAPE_Y + (LCD_ALTURA - RODAPE_Y) / 2, 2);
  }
}

void desenharItem(const String& texto, int linha, bool selecionado) {
  TFT_eSPI& tft = lcdTft();
  const int y = TOPO + linha * ALT_ITEM;
  const uint16_t fundo = selecionado ? COR_SEL : COR_FUNDO;
  tft.fillRect(0, y, LCD_LARGURA, ALT_ITEM, fundo);
  tft.setTextDatum(ML_DATUM);
  // Número da linha: apertar o número no teclado escolhe o item
  tft.setTextColor(selecionado ? COR_TEXTO_SEL : COR_DICA, fundo);
  tft.drawString(String(linha + 1), 10, y + ALT_ITEM / 2, 2);
  tft.setTextColor(selecionado ? COR_TEXTO_SEL : COR_TEXTO, fundo);
  tft.drawString(cortar(tft, texto, LCD_LARGURA - 50, 2), 34, y + ALT_ITEM / 2, 2);
}

// Lista com seleção. Devolve o índice escolhido ou -1 (voltar).
int lista(const char* titulo, const std::vector<String>& itens, int sel) {
  TFT_eSPI& tft = lcdTft();
  const int n = itens.size();
  if (sel < 0 || sel >= n) sel = 0;
  int inicio = -1;
  bool redesenhar = true;
  for (;;) {
    int novoInicio = inicio;
    if (sel < novoInicio || novoInicio < 0) novoInicio = sel;
    if (sel >= novoInicio + N_VISIVEIS) novoInicio = sel - N_VISIVEIS + 1;
    if (redesenhar || novoInicio != inicio) {
      TravaLcd trava;
      inicio = novoInicio;
      tft.fillScreen(COR_FUNDO);
      desenharTitulo(titulo);
      for (int i = 0; i < N_VISIVEIS && inicio + i < n; i++) desenharItem(itens[inicio + i], i, inicio + i == sel);
      if (n > N_VISIVEIS) {
        // barra de rolagem
        const int h = ALT_ITEM * N_VISIVEIS;
        const int bh = h * N_VISIVEIS / n;
        const int by = TOPO + (h - bh) * inicio / (n - N_VISIVEIS);
        tft.fillRect(LCD_LARGURA - 6, TOPO, 6, h, COR_BOTAO);
        tft.fillRect(LCD_LARGURA - 6, by, 6, bh, COR_DICA);
      }
      desenharRodape(n > N_VISIVEIS ? "Pag. acima" : nullptr, "Voltar", n > N_VISIVEIS ? "Pag. abaixo" : nullptr);
      redesenhar = false;
    }
    const Entrada e = esperarEntrada();
    int novo = sel;
    switch (e.t) {
      case CIMA: novo = sel > 0 ? sel - 1 : n - 1; break;
      case BAIXO: novo = sel < n - 1 ? sel + 1 : 0; break;
      case PAG_CIMA: novo = sel - N_VISIVEIS < 0 ? 0 : sel - N_VISIVEIS; break;
      case PAG_BAIXO: novo = sel + N_VISIVEIS >= n ? n - 1 : sel + N_VISIVEIS; break;
      case OK: return sel;
      case VOLTAR: return -1;
      case NUMERO: {
        const int i = inicio + e.num - 1;
        if (i < n) {
          TravaLcd trava;
          if (sel >= inicio && sel < inicio + N_VISIVEIS) desenharItem(itens[sel], sel - inicio, false);
          desenharItem(itens[i], i - inicio, true);
          delay(120);
          return i;
        }
        break;
      }
      case TOQUE:
        if (e.y >= RODAPE_Y) {
          const int b = e.x / 160;
          if (b == 1) return -1;
          if (n > N_VISIVEIS) {
            if (b == 0) novo = sel - N_VISIVEIS < 0 ? 0 : sel - N_VISIVEIS;
            else novo = sel + N_VISIVEIS >= n ? n - 1 : sel + N_VISIVEIS;
          }
        } else if (e.y >= TOPO) {
          const int i = inicio + (e.y - TOPO) / ALT_ITEM;
          if (i < n) {
            if (i != sel) {   // mostra a seleção antes de executar
              TravaLcd trava;
              if (sel >= inicio && sel < inicio + N_VISIVEIS) desenharItem(itens[sel], sel - inicio, false);
              desenharItem(itens[i], i - inicio, true);
            }
            delay(120);
            return i;
          }
        }
        break;
      default: break;
    }
    if (novo != sel) {
      if (novo >= inicio && novo < inicio + N_VISIVEIS) {
        TravaLcd trava;
        desenharItem(itens[sel], sel - inicio, false);
        desenharItem(itens[novo], novo - inicio, true);
      }
      sel = novo;
    }
  }
}

bool temExtensao(const String& nome, const char* const* exts) {
  String n = nome;
  n.toLowerCase();
  for (int i = 0; exts[i]; i++)
    if (n.endsWith(exts[i])) return true;
  return false;
}

// Navegador de arquivos. Devolve o caminho escolhido ou "" se voltou.
String escolherArquivo(const char* titulo, const char* pastaInicial, const char* const* exts) {
  if (!discosd::montado()) {
    mensagem("Sem cartao SD", "Coloque o cartao SD (pasta /openmsx).", true);
    return "";
  }
  String pasta = pastaInicial;
  {
    TravaLcd trava;
    if (!discosd::sistema().exists(pasta)) pasta = "/";
  }
  for (;;) {
    std::vector<String> pastas, arquivos;
    {
      TravaLcd trava;
      fs::File dir = discosd::sistema().open(pasta, "r");
      if (dir && dir.isDirectory()) {
        bool ehPasta = false;
        for (int cont = 0; cont < 1000; cont++) {
          String c = dir.getNextFileName(&ehPasta);
          if (!c.length()) break;
          const int b = c.lastIndexOf('/');
          String nome = b >= 0 ? c.substring(b + 1) : c;
          if (!nome.length() || nome[0] == '.') continue;
          if (ehPasta) pastas.push_back(nome);
          else if (temExtensao(nome, exts)) arquivos.push_back(nome);
        }
        dir.close();
      }
    }
    auto ordem = [](const String& a, const String& b) { return strcasecmp(a.c_str(), b.c_str()) < 0; };
    std::sort(pastas.begin(), pastas.end(), ordem);
    std::sort(arquivos.begin(), arquivos.end(), ordem);
    std::vector<String> itens;
    if (pasta != "/") itens.push_back("[..] (pasta acima)");
    for (auto& p : pastas) itens.push_back("[" + p + "]");
    for (auto& a : arquivos) itens.push_back(a);
    if (itens.empty()) itens.push_back("(nenhum arquivo aqui)");

    const String t = String(titulo) + ": " + pasta;
    const int i = lista(t.c_str(), itens, pasta != "/" && itens.size() > 1 ? 1 : 0);
    if (i < 0) return "";
    const String& it = itens[i];
    if (it.startsWith("(nenhum")) continue;
    if (it.startsWith("[..]")) {
      const int b = pasta.lastIndexOf('/');
      pasta = b > 0 ? pasta.substring(0, b) : "/";
      continue;
    }
    if (it.startsWith("[")) {
      pasta = (pasta == "/" ? "" : pasta) + "/" + it.substring(1, it.length() - 1);
      continue;
    }
    return (pasta == "/" ? "" : pasta) + "/" + it;
  }
}

const char* const EXT_ROM[] = {".rom", ".mx1", ".mx2", ".bin", ".ri", nullptr};
const char* const EXT_DSK[] = {".dsk", ".di1", ".di2", nullptr};

void menuCartucho(int n) {
  std::vector<String> op = {"Escolher ROM no cartao SD", "Ejetar cartucho"};
  const String t = String("Cartucho ") + (n + 1);
  const int r = lista(t.c_str(), op, 0);
  if (r == 0) {
    const String c = escolherArquivo(t.c_str(), PASTA_ROMS, EXT_ROM);
    if (!c.length()) return;
    mensagem("Carregando...", c.c_str(), false);
    String erro;
    if (emulador::carregarCartucho(n, c.c_str(), erro)) emulador::reset();
    else mensagem("Erro", erro.c_str(), true);
  } else if (r == 1) {
    emulador::ejetarCartucho(n);
    emulador::reset();
  }
}

void menuDisco(int d) {
  if (!emulador::temInterfaceDisco()) {
    mensagem("Sem drive de disco", "Esta maquina nao tem a ROM da interface de disco em /openmsx/bios.", true);
    return;
  }
  std::vector<String> op = {"Escolher imagem .DSK", "Ejetar disco"};
  const String t = String("Disco ") + (char)('A' + d) + ":";
  const int r = lista(t.c_str(), op, 0);
  if (r == 0) {
    const String c = escolherArquivo(t.c_str(), PASTA_DISCOS, EXT_DSK);
    if (c.length() && !emulador::inserirDisco(d, c.c_str())) mensagem("Erro", "Nao foi possivel abrir o disco.", true);
  } else if (r == 1) {
    emulador::ejetarDisco(d);
  }
}

void menuMaquina() {
  std::vector<String> itens;
  for (int i = 0; i < emulador::numMaquinas(); i++) {
    String s = emulador::maquina(i).nome;
    if (i == emulador::maquinaAtual()) s += "  (atual)";
    if (!emulador::maquinaDisponivel(i)) s += "  - faltam arquivos";
    itens.push_back(s);
  }
  const int r = lista("Maquina", itens, emulador::maquinaAtual());
  if (r < 0) return;
  mensagem("Carregando...", emulador::maquina(r).nome, false);
  String erro;
  if (!emulador::trocarMaquina(r, erro)) mensagem("Erro", erro.c_str(), true);
}

}  // namespace

void mensagem(const char* titulo, const char* texto, bool esperar) {
  TFT_eSPI& tft = lcdTft();
  {
    TravaLcd trava;
    tft.fillScreen(COR_FUNDO);
    desenharTitulo(titulo);
    // Quebra o texto em linhas
    tft.setTextColor(COR_TEXTO, COR_FUNDO);
    tft.setTextDatum(TL_DATUM);
    String resto = texto;
    int y = TOPO + 16;
    while (resto.length() && y < RODAPE_Y - 20) {
      int corte = resto.length();
      while (corte > 0 && tft.textWidth(resto.substring(0, corte), 2) > LCD_LARGURA - 24) {
        const int esp = resto.lastIndexOf(' ', corte - 1);
        corte = esp > 0 ? esp : corte - 1;
      }
      tft.drawString(resto.substring(0, corte), 12, y, 2);
      resto = resto.substring(corte);
      resto.trim();
      y += 22;
    }
    if (esperar) desenharRodape(nullptr, "OK", nullptr);
  }
  if (esperar) {
    toqueAnterior = true;
    for (;;) {
      const Entrada e = esperarEntrada();
      if (e.t == OK || e.t == VOLTAR || e.t == TOQUE) break;
    }
  }
}

void abrir() {
  display::pausar(true);
  toqueAnterior = true;
  {
    KeyEvent ev;
    while (UsbKeyboard::poll(ev)) {}
  }
  int sel = 1;   // começa em "Cartucho 1" (Enter logo de cara não fecha o menu)
  for (bool sair = false; !sair;) {
    std::vector<String> itens;
    itens.push_back("Voltar ao MSX");
    String c1 = emulador::nomeCartucho(0), c2 = emulador::nomeCartucho(1);
    itens.push_back("Cartucho 1: " + (c1.length() ? c1 : String("(vazio)")));
    itens.push_back("Cartucho 2: " + (c2.length() ? c2 : String("(vazio)")));
    String da = emulador::nomeDisco(0), db = emulador::nomeDisco(1);
    itens.push_back("Disco A: " + (da.length() ? da : String("(vazio)")));
    itens.push_back("Disco B: " + (db.length() ? db : String("(vazio)")));
    itens.push_back(String("Maquina: ") + emulador::maquina(emulador::maquinaAtual()).nome);
    itens.push_back(String("Tela: ") + (display::escala() == display::Escala::AMPLIADA
                                            ? "ampliada 1,5x (480x320)" : "nitida 1:1"));
    itens.push_back(String("Setas como joystick: ") + (teclado_msx::joystick() ? "sim" : "nao"));
    itens.push_back("Reiniciar o MSX (reset)");
    itens.push_back("Calibrar o touch");

    const int r = lista("Emulador MSX - ESP32-S3", itens, sel);
    if (r >= 0) sel = r;
    switch (r) {
      case -1: case 0: sair = true; break;
      case 1: menuCartucho(0); break;
      case 2: menuCartucho(1); break;
      case 3: menuDisco(0); break;
      case 4: menuDisco(1); break;
      case 5: menuMaquina(); break;
      case 6:
        display::definirEscala(display::escala() == display::Escala::AMPLIADA ? display::Escala::NITIDA
                                                                              : display::Escala::AMPLIADA);
        emulador::salvarPreferencias();
        break;
      case 7:
        teclado_msx::definirJoystick(!teclado_msx::joystick());
        emulador::salvarPreferencias();
        break;
      case 8: emulador::reset(); sair = true; break;
      case 9: lcdCalibrarToque(); break;
      default: break;
    }
  }
  {
    TravaLcd trava;
    lcdTft().fillScreen(TFT_BLACK);
  }
  // Espera soltar a tela, para o toque não reabrir o menu
  int x, y;
  while (lcdToque(x, y)) delay(20);
  display::pausar(false);
}

}  // namespace menu
