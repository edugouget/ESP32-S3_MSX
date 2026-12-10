// cartao.cpp - pasta /openmsx no cartão SD (ver cartao.h)
#include "cartao.h"

#include <vector>

#include "cbios_embutido.h"
#include "config.h"
#include "debug.h"
#include "disco_sd.h"
#include "lcd.h"
#include "rom_teste_teclado.h"

namespace cartao {

namespace {

const char* const ARQ_AJUSTES = "/openmsx/emulador.cfg";
const char* const ARQ_TOQUE = "/openmsx/toque.cal";
const char* const ARQ_LEIAME = "/openmsx/LEIA-ME.txt";

const char LEIAME[] =
    "Emulador MSX para ESP32-S3 - pasta do emulador no cartao SD\r\n"
    "\r\n"
    "bios/cbios/   C-BIOS (BIOS livre). Gravado pelo emulador se faltar.\r\n"
    "bios/         BIOS originais (opcional, para ter o MSX-BASIC):\r\n"
    "                MSX2:  msx2.rom + msx2ext.rom\r\n"
    "                MSX2+: msx2p.rom + msx2pext.rom\r\n"
    "                MSX1:  msx.rom\r\n"
    "                disk.rom = ROM de disco estilo Philips (opcional)\r\n"
    "roms/         cartuchos (.rom .mx1 .mx2). Subpastas podem ser usadas.\r\n"
    "              Mapper errado? Ponha no nome: [KONAMI] [SCC] [ASCII8] [ASCII16]\r\n"
    "discos/       imagens de disquete .dsk (360 ou 720 KB)\r\n"
    "emulador.cfg  preferencias (pode apagar para voltar ao padrao)\r\n"
    "toque.cal     calibracao do touch (apague para calibrar de novo)\r\n"
    "\r\n"
    "Nada fora desta pasta e alterado pelo emulador.\r\n";

struct Ajuste {
  String chave, valor;
};
std::vector<Ajuste> ajustes;
bool ajustesMudaram = false;

fs::FS& fsd() { return discosd::sistema(); }

bool ehPasta(const char* p) {
  fs::File f = fsd().open(p, "r");
  const bool r = f && f.isDirectory();
  if (f) f.close();
  return r;
}

bool criarPasta(const char* p) {
  if (fsd().exists(p)) {
    if (ehPasta(p)) return true;
    fs::File f = fsd().open(p, "r");
    uint8_t ini[16] = {};
    const size_t tam = f ? f.size() : 0;
    const size_t n = f ? f.read(ini, sizeof(ini)) : 0;
    if (f) f.close();
    if (tam != 0) {
      // Arquivo com conteúdo no lugar da pasta: não é apagado (os arquivos do cartão são mantidos)
      DBG(DBG_SYS, "SD: %s existe mas NAO e pasta (arquivo de %u bytes) - mantido", p, (unsigned)tam);
      if (n) DBG_HEX(DBG_SYS, "SD: inicio do arquivo", ini, n);
      return false;
    }
    // Arquivo VAZIO (0 bytes) com o nome de uma pasta do emulador: sobra de uma cópia
    // interrompida. Não há nada a perder: troca pela pasta.
    const bool ok = fsd().remove(p) && fsd().mkdir(p) && ehPasta(p);
    DBG(DBG_SYS, "SD: %s era um arquivo vazio -> trocado por pasta: %s", p, ok ? "ok" : "FALHOU");
    return ok;
  }
  const bool ok = fsd().mkdir(p) && ehPasta(p);
  DBG(DBG_SYS, "SD: criar pasta %s: %s", p, ok ? "ok" : "FALHOU");
  return ok;
}

// Grava um arquivo inteiro com segurança: primeiro em .tmp, depois renomeia
bool gravarArquivo(const String& caminho, const uint8_t* dados, size_t tam) {
  const String tmp = caminho + ".tmp";
  if (fsd().exists(tmp)) fsd().remove(tmp);   // sobra de uma gravação interrompida (só nossa)
  fs::File f = fsd().open(tmp, "w");
  if (!f) return false;
  size_t feito = 0;
  while (feito < tam) {
    const size_t n = f.write(dados + feito, tam - feito > 4096 ? 4096 : tam - feito);
    if (!n) break;
    feito += n;
  }
  f.close();
  if (feito != tam) {
    fsd().remove(tmp);
    return false;
  }
  if (fsd().exists(caminho)) fsd().remove(caminho);
  return fsd().rename(tmp, caminho);
}

}  // namespace

bool preparar() {
  if (!discosd::montado()) return false;
  TravaLcd trava;
  bool ok = criarPasta("/openmsx") && criarPasta(PASTA_BIOS) && criarPasta(PASTA_ROMS) &&
            criarPasta(PASTA_DISCOS);
  const String pastaCbios = String(PASTA_BIOS) + "/cbios";
  ok = ok && criarPasta(pastaCbios.c_str());
  if (!ok) return false;

  // C-BIOS: grava só os arquivos que faltam (os que existem ficam como estão)
  int gravados = 0;
  for (const auto& a : cbios::ARQUIVOS) {
    const String c = pastaCbios + "/" + a.nome;
    if (fsd().exists(c)) continue;
    if (!gravarArquivo(c, a.dados, a.tam)) {
      DBG(DBG_SYS, "SD: falhou gravar %s", c.c_str());
      return false;
    }
    gravados++;
  }
  // Cartucho de teste de teclado (código próprio): grava só se faltar
  const String teste = String(PASTA_ROMS) + "/" + rom_teste::NOME;
  if (!fsd().exists(teste)) {
    uint8_t* img = (uint8_t*)calloc(1, rom_teste::TAM_ROM);
    if (img) {
      memcpy(img, rom_teste::INICIO, sizeof(rom_teste::INICIO));
      if (gravarArquivo(teste, img, rom_teste::TAM_ROM)) gravados++;
      free(img);
    }
  }
  if (!fsd().exists(ARQ_LEIAME)) gravarArquivo(ARQ_LEIAME, (const uint8_t*)LEIAME, sizeof(LEIAME) - 1);
  DBG(DBG_SYS, "SD: /openmsx pronta (%d arquivo(s) gravado(s))", gravados);
  return true;
}

// ---------------------------------------------------------------- ajustes
void carregarAjustes() {
  ajustes.clear();
  ajustesMudaram = false;
  if (!discosd::montado()) return;
  TravaLcd trava;
  fs::File f = fsd().open(ARQ_AJUSTES, "r");
  if (!f) return;
  String linha;
  auto processar = [&]() {
    linha.trim();
    const int eq = linha.indexOf('=');
    if (eq > 0 && linha[0] != '#') {
      String k = linha.substring(0, eq), v = linha.substring(eq + 1);
      k.trim();
      v.trim();
      ajustes.push_back({k, v});
    }
    linha = "";
  };
  while (f.available()) {
    const char c = f.read();
    if (c == '\n') processar();
    else if (c != '\r') linha += c;
  }
  processar();
  f.close();
}

String ajuste(const char* chave, const char* padrao) {
  for (const auto& a : ajustes)
    if (a.chave == chave) return a.valor;
  return padrao;
}

int ajusteInt(const char* chave, int padrao) {
  const String v = ajuste(chave, "");
  return v.length() ? v.toInt() : padrao;
}

void definirAjuste(const char* chave, const String& valor) {
  for (auto& a : ajustes) {
    if (a.chave == chave) {
      if (a.valor != valor) { a.valor = valor; ajustesMudaram = true; }
      return;
    }
  }
  ajustes.push_back({chave, valor});
  ajustesMudaram = true;
}

bool salvarAjustes() {
  if (!ajustesMudaram || !discosd::montado()) return false;
  String txt = "# Emulador MSX ESP32-S3 - preferencias (apague o arquivo para voltar ao padrao)\r\n";
  for (const auto& a : ajustes) txt += a.chave + "=" + a.valor + "\r\n";
  TravaLcd trava;
  const bool ok = gravarArquivo(ARQ_AJUSTES, (const uint8_t*)txt.c_str(), txt.length());
  if (ok) ajustesMudaram = false;
  return ok;
}

// ---------------------------------------------------------------- touch
bool lerCalibracao(uint16_t cal[5]) {
  if (!discosd::montado()) return false;
  TravaLcd trava;
  fs::File f = fsd().open(ARQ_TOQUE, "r");
  if (!f) return false;
  String s = f.readString();
  f.close();
  int n = 0, ini = 0;
  for (int i = 0; i <= (int)s.length() && n < 5; i++) {
    if (i == (int)s.length() || s[i] == ' ' || s[i] == ',' || s[i] == '\n' || s[i] == '\r') {
      if (i > ini) cal[n++] = (uint16_t)s.substring(ini, i).toInt();
      ini = i + 1;
    }
  }
  return n == 5;
}

bool gravarCalibracao(const uint16_t cal[5]) {
  if (!discosd::montado()) return false;
  char txt[64];
  const int n = snprintf(txt, sizeof(txt), "%u %u %u %u %u\r\n", cal[0], cal[1], cal[2], cal[3], cal[4]);
  TravaLcd trava;
  return gravarArquivo(ARQ_TOQUE, (const uint8_t*)txt, n);
}

}  // namespace cartao
