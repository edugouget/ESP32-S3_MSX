// emulador.cpp - ver emulador.h
#include "emulador.h"

#include <esp_heap_caps.h>
#include <esp_timer.h>

#include "Display.h"
#include "audio.h"
#include "cartao.h"
#include "config.h"
#include "debug.h"
#include "disco_sd.h"
#include "lcd.h"
#include "menu.h"
#include "teclado_msx.h"

namespace emulador {

namespace {

using namespace msx;

// Máquinas (arquivos em /openmsx/bios). O C-BIOS é livre e o firmware o grava no cartão
// (cartao.cpp); as BIOS originais precisam ser copiadas pelo usuário (ver README).
const DefMaquina MAQUINAS[] = {
    {"MSX2+ (C-BIOS)", Modelo::MSX2P, "cbios/cbios_main_msx2+.rom", "cbios/cbios_logo_msx2+.rom",
     "cbios/cbios_sub.rom", "cbios/cbios_disk.rom", EstiloFDC::NATIONAL},
    {"MSX2 (C-BIOS)", Modelo::MSX2, "cbios/cbios_main_msx2.rom", "cbios/cbios_logo_msx2.rom",
     "cbios/cbios_sub.rom", "cbios/cbios_disk.rom", EstiloFDC::NATIONAL},
    {"MSX1 (C-BIOS)", Modelo::MSX1, "cbios/cbios_main_msx1.rom", "cbios/cbios_logo_msx1.rom", nullptr,
     "cbios/cbios_disk.rom", EstiloFDC::NATIONAL},
    {"MSX2+ (BIOS original)", Modelo::MSX2P, "msx2p.rom", nullptr, "msx2pext.rom", "disk.rom", EstiloFDC::PHILIPS},
    {"MSX2 (BIOS original)", Modelo::MSX2, "msx2.rom", nullptr, "msx2ext.rom", "disk.rom", EstiloFDC::PHILIPS},
    {"MSX1 (BIOS original)", Modelo::MSX1, "msx.rom", nullptr, nullptr, "disk.rom", EstiloFDC::PHILIPS},
};
constexpr int N_MAQUINAS = sizeof(MAQUINAS) / sizeof(MAQUINAS[0]);

MSXMotherBoard* mb = nullptr;
int maquinaAtual_ = 0;
String caminhoCart_[2];
String caminhoDisco_[2];

teclado_msx::Estado teclas;
int16_t* bufAudio = nullptr;
int amostrasPorQuadro = 0;
int64_t proximoQuadro = 0;
uint32_t contQuadros = 0, contDesenhados = 0, inicioSeg = 0;
int contToque = 0;

String caminhoBios(const char* nome) { return String(PASTA_BIOS) + "/" + nome; }

bool existe(const String& caminho) {
  if (!discosd::montado()) return false;
  TravaLcd trava;
  return discosd::sistema().exists(caminho);
}

// Lê um arquivo inteiro para a PSRAM
bool carregarArquivo(const String& caminho, ImagemRom& rom, uint32_t maximo, String& erro) {
  rom = ImagemRom();
  if (!discosd::montado()) { erro = "Sem cartao SD"; return false; }
  TravaLcd trava;
  fs::File f = discosd::sistema().open(caminho, "r");
  if (!f || f.isDirectory()) { erro = "Arquivo nao encontrado: " + caminho; return false; }
  const size_t tam = f.size();
  if (tam == 0 || tam > maximo) { erro = "Tamanho invalido: " + caminho; f.close(); return false; }
  // Tamanho arredondado para 8 KB (os mappers trocam bancos de 8 KB)
  const size_t alocado = (tam + 0x1FFF) & ~0x1FFF;
  uint8_t* d = (uint8_t*)heap_caps_malloc(alocado, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!d) { erro = "Sem memoria para " + caminho; f.close(); return false; }
  memset(d, 0xFF, alocado);
  const size_t lido = f.read(d, tam);
  f.close();
  if (lido != tam) { heap_caps_free(d); erro = "Erro lendo " + caminho; return false; }
  rom.dados = d;
  rom.tam = tam;
  DBG(DBG_SYS, "Carregado %s (%u bytes)", caminho.c_str(), (unsigned)tam);
  return true;
}

// Preferências em /openmsx/emulador.cfg (nada na flash interna)
void salvarPrefs() {
  cartao::definirAjuste("maquina", String(maquinaAtual_));
  cartao::definirAjuste("cartucho1", caminhoCart_[0]);
  cartao::definirAjuste("cartucho2", caminhoCart_[1]);
  cartao::definirAjuste("discoA", caminhoDisco_[0]);
  cartao::definirAjuste("discoB", caminhoDisco_[1]);
  cartao::definirAjuste("tela", display::escala() == display::Escala::NITIDA ? "nitida" : "ampliada");
  cartao::definirAjuste("joystick", teclado_msx::joystick() ? "1" : "0");
  cartao::salvarAjustes();
}

String nomeDoCaminho(const String& c) {
  const int i = c.lastIndexOf('/');
  return i >= 0 ? c.substring(i + 1) : c;
}

void telaErro(const String& titulo, const String& msg) {
  menu::mensagem(titulo.c_str(), msg.c_str(), true);
}

}  // namespace

int numMaquinas() { return N_MAQUINAS; }
const DefMaquina& maquina(int i) { return MAQUINAS[i]; }
int maquinaAtual() { return maquinaAtual_; }

bool maquinaDisponivel(int i) {
  const DefMaquina& m = MAQUINAS[i];
  if (!existe(caminhoBios(m.principal))) return false;
  if (m.sub && !existe(caminhoBios(m.sub))) return false;
  return true;
}

bool trocarMaquina(int i, String& erro) {
  if (i < 0 || i >= N_MAQUINAS) return false;
  const DefMaquina& def = MAQUINAS[i];
  ConfigMaquina cfg;
  cfg.modelo = def.modelo;
  cfg.ramKb = RAM_MAPPER_KB;
  cfg.estiloFdc = def.fdc;
  if (!carregarArquivo(caminhoBios(def.principal), cfg.principal, 0x10000, erro)) return false;
  String e2;
  if (def.logo) carregarArquivo(caminhoBios(def.logo), cfg.logo, 0x4000, e2);
  if (def.sub && !carregarArquivo(caminhoBios(def.sub), cfg.sub, 0x10000, erro)) {
    liberarRom(cfg.principal);
    liberarRom(cfg.logo);
    return false;
  }
  if (def.disco && !carregarArquivo(caminhoBios(def.disco), cfg.disco, 0x4000, e2))
    DBG(DBG_SYS, "Sem interface de disco: %s", e2.c_str());

  delete mb;
  mb = new MSXMotherBoard(cfg);
  liberarRom(cfg.principal);   // (a placa já pegou o que usa; sobras são liberadas)
  liberarRom(cfg.logo);
  liberarRom(cfg.sub);
  liberarRom(cfg.disco);
  if (!mb->ok()) {
    erro = "Sem memoria para a maquina";
    delete mb;
    mb = nullptr;
    return false;
  }
  maquinaAtual_ = i;
  DBG(DBG_SYS, "Maquina: %s (heap interna livre %u, PSRAM livre %u)", def.nome,
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

  // Recoloca cartuchos e discos
  for (int n = 0; n < 2; n++) {
    if (caminhoCart_[n].length()) {
      String e;
      if (!carregarCartucho(n, caminhoCart_[n].c_str(), e)) caminhoCart_[n] = "";
    }
    if (caminhoDisco_[n].length() && !inserirDisco(n, caminhoDisco_[n].c_str())) caminhoDisco_[n] = "";
  }
  mb->reset();
  salvarPrefs();
  return true;
}

bool carregarCartucho(int n, const char* caminho, String& erro) {
  if (!mb) return false;
  ImagemRom rom;
  if (!carregarArquivo(caminho, rom, 4 * 1024 * 1024, erro)) return false;
  const TipoRom tipo = tipoPeloNome(caminho);
  mb->inserirCartucho(n, rom, tipo);
  caminhoCart_[n] = caminho;
  DBG(DBG_SYS, "Cartucho %d: %s (mapper %s)", n + 1, caminho, nomeTipoRom(mb->cartucho(n)->tipo()));
  salvarPrefs();
  return true;
}

void ejetarCartucho(int n) {
  if (mb) mb->ejetarCartucho(n);
  caminhoCart_[n] = "";
  salvarPrefs();
}

String nomeCartucho(int n) {
  if (!mb || !mb->cartucho(n)) return "";
  return nomeDoCaminho(caminhoCart_[n]) + " (" + nomeTipoRom(mb->cartucho(n)->tipo()) + ")";
}

bool temInterfaceDisco() { return mb && mb->temInterfaceDisco(); }

bool inserirDisco(int drive, const char* caminho) {
  if (!mb || !mb->inserirDisco(drive, caminho)) return false;
  caminhoDisco_[drive] = caminho;
  salvarPrefs();
  return true;
}

void ejetarDisco(int drive) {
  if (mb) mb->ejetarDisco(drive);
  caminhoDisco_[drive] = "";
  salvarPrefs();
}

String nomeDisco(int drive) { return mb ? String(mb->nomeDisco(drive)) : String(); }

void reset() {
  if (mb) mb->reset();
}

void salvarPreferencias() { salvarPrefs(); }

bool iniciar() {
  cartao::carregarAjustes();
  int m = cartao::ajusteInt("maquina", 0);
  caminhoCart_[0] = cartao::ajuste("cartucho1");
  caminhoCart_[1] = cartao::ajuste("cartucho2");
  caminhoDisco_[0] = cartao::ajuste("discoA");
  caminhoDisco_[1] = cartao::ajuste("discoB");
  display::definirEscala(cartao::ajuste("tela") == "nitida" ? display::Escala::NITIDA : display::Escala::AMPLIADA);
  teclado_msx::definirJoystick(cartao::ajusteInt("joystick", 0) != 0);

  amostrasPorQuadro = AUDIO_TAXA / 60 + 1;
  bufAudio = (int16_t*)heap_caps_malloc((AUDIO_TAXA / 50 + 8) * sizeof(int16_t), MALLOC_CAP_INTERNAL);

  if (!discosd::montado()) {
    telaErro("Sem cartao SD", String("O emulador guarda tudo no cartao, na pasta /openmsx (criada "
                                     "automaticamente). Coloque um cartao FAT32/exFAT e reinicie. ") +
                                  discosd::erro());
  }
  // Tenta a máquina salva; se faltar arquivo, a primeira disponível
  String erro;
  if (m >= N_MAQUINAS) m = 0;
  if (!trocarMaquina(m, erro)) {
    DBG(DBG_SYS, "Maquina %d: %s", m, erro.c_str());
    bool ok = false;
    for (int i = 0; i < N_MAQUINAS && !ok; i++) {
      if (i != m && maquinaDisponivel(i)) ok = trocarMaquina(i, erro);
    }
    if (!ok) {
      telaErro("BIOS do MSX nao encontrada",
               "O C-BIOS deveria estar em /openmsx/bios/cbios no cartao SD. Verifique se o "
               "cartao aceita gravacao e reinicie.");
      return false;
    }
  }
  proximoQuadro = esp_timer_get_time();
  inicioSeg = millis();
  return true;
}

void passo() {
  if (!mb) {
    // Sem máquina: só o menu
    menu::abrir();
    return;
  }
  // Teclado e joystick
  const bool pedirMenu = teclado_msx::atualizar(teclas);
  mb->definirMatriz(teclas.matriz);
  mb->definirJoystick(0, teclas.joy[0]);
  mb->definirJoystick(1, teclas.joy[1]);

  // Toque na tela abre o menu (lido a cada 6 quadros: o touch divide o SPI com o LCD)
  bool toque = false;
  if (++contToque >= 6) {
    contToque = 0;
    int x, y;
    toque = lcdToque(x, y);
  }
  if (pedirMenu || toque) {
    menu::abrir();
    teclado_msx::soltarTudo();
    proximoQuadro = esp_timer_get_time();
    return;
  }

  // Um quadro (desenhado só se o LCD já levou o anterior)
  msx::Quadro* q = display::quadroParaDesenhar();
  const bool comSom = audio::ativo() && bufAudio;
  const int amostras = mb->pal() ? AUDIO_TAXA / 50 : AUDIO_TAXA / 60;
  mb->executarQuadro(q, q != nullptr, comSom ? bufAudio : nullptr, amostras, AUDIO_TAXA);
  if (q) {
    display::quadroPronto(q);
    contDesenhados++;
  }
  contQuadros++;

  // Tempo real: o I2S bloqueia quando o buffer enche; sem som, espera pelo relógio
  if (comSom) {
    audio::enviar(bufAudio, amostras);
  } else {
    const int64_t periodo = mb->pal() ? 20000 : 16683;
    proximoQuadro += periodo;
    const int64_t agora = esp_timer_get_time();
    const int64_t falta = proximoQuadro - agora;
    if (falta > 0) {
      if (falta > 2000) vTaskDelay(pdMS_TO_TICKS((falta - 1000) / 1000));
      while (esp_timer_get_time() < proximoQuadro) {}
    } else if (falta < -100000) {
      proximoQuadro = agora;   // atrasou demais: não tenta recuperar
    }
  }

  const uint32_t agoraMs = millis();
  if (agoraMs - inicioSeg >= 5000) {
    DBG(DBG_SYS, "Emulacao: %lu quadros/s, desenhados %lu/s, LCD %lu/s",
        (unsigned long)(contQuadros * 1000 / (agoraMs - inicioSeg)),
        (unsigned long)(contDesenhados * 1000 / (agoraMs - inicioSeg)),
        (unsigned long)display::quadrosPorSegundoLcd());
    contQuadros = contDesenhados = 0;
    inicioSeg = agoraMs;
  }
}

}  // namespace emulador
