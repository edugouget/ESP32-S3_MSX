#include "disco_sd.h"

#include <FSImpl.h>
#include <SPI.h>
#include <time.h>

#include <SdFat.h>   // flags (SDFAT_FILE_TYPE=3, UTF-8, ...) no platformio.ini

#include "debug.h"

namespace discosd {
namespace {

SdFs sd;
SemaphoreHandle_t mutexSd = nullptr;
bool sdMontado = false;
uint64_t total = 0;
volatile uint64_t usadoCache = 0;
TaskHandle_t tarefaDona = nullptr;
char textoErro[72] = "";
uint32_t frequenciaUsada = 0;
// Para reiniciar o cartão depois (erro de comunicação, cartão tirado e posto de volta)
uint8_t csSalvo = 0xFF;
SPIClass* spiSalvo = nullptr;
uint32_t freqPedida = 0;
cid_t cidAtual;                    // identidade do cartão montado (detecta troca de cartão)

const char* descricaoErro(uint8_t codigo) {
  switch (codigo) {
    case SD_CARD_ERROR_CMD8:  return "CMD8 interface";
    case SD_CARD_ERROR_CMD9:  return "CMD9 leitura do CSD";
    case SD_CARD_ERROR_CMD17: return "CMD17 leitura de bloco";
    case SD_CARD_ERROR_CMD18: return "CMD18 leitura de varios blocos";
    case SD_CARD_ERROR_CMD58: return "CMD58 leitura do OCR";
    case SD_CARD_ERROR_ACMD41: return "ACMD41 inicializacao";
    default:                  return "ver SdCardInfo.h da SdFat";
  }
}

struct Trava {
  Trava() { if (mutexSd) xSemaphoreTakeRecursive(mutexSd, portMAX_DELAY); }
  ~Trava() { if (mutexSd) xSemaphoreGiveRecursive(mutexSd); }
};

bool reiniciarCartao();

// Falhou uma operação: registra o código de erro da SdFat. Se foi erro de comunicação com o
// cartão (código != 0), reinicia o cartão e devolve true para a operação ser repetida.
bool falhou(const char* op, const char* caminho) {
  const uint8_t codigo = sd.sdErrorCode();
  // Arquivo que não existe (abrir para ler, exists) é normal: só registra erro de verdade
  if (codigo || (strcmp(op, "abrir") != 0 && strcmp(op, "exists") != 0))
    DBG(DBG_SYS, "SD: %s %s falhou (erro 0x%02X, dado 0x%02X)", op, caminho ? caminho : "",
        codigo, (unsigned)sd.sdErrorData());
  if (!codigo) return false;        // erro do sistema de arquivos, não do cartão
  return reiniciarCartao();
}

// Repete uma operação uma vez depois de reiniciar o cartão, se o erro foi de comunicação
template <typename F>
bool comRecuperacao(const char* op, const char* caminho, F f) {
  if (f()) return true;
  return falhou(op, caminho) && f();
}

// Modo do fopen ("r", "w", "a", "r+", "w+", "a+"; o "b" é ignorado) -> flags da SdFat
oflag_t flagsDoModo(const char* modo) {
  const bool mais = strchr(modo, '+') != nullptr;
  switch (modo[0]) {
    case 'w': return (mais ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
    case 'a': return (mais ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
    default:  return mais ? O_RDWR : O_RDONLY;
  }
}

String juntarCaminho(const String& pasta, const char* nome) {
  String c = pasta;
  if (!c.endsWith("/")) c += '/';
  c += nome;
  return c;
}

// ---------------- Arquivo ----------------
class ArquivoSd : public fs::FileImpl {
 public:
  explicit ArquivoSd(const String& caminho) : _caminho(caminho) {}
  // Cada objeto abre o seu próprio arquivo (sem copiar FsFile entre objetos)
  bool abrir(oflag_t flags) {
    return comRecuperacao(flags & (O_WRONLY | O_RDWR) ? "gravar" : "abrir", _caminho.c_str(),
                          [&] { return _f.open(&sd, _caminho.c_str(), flags); });
  }
  bool abrirProximo(FsFile& pasta) {
    if (!_f.openNext(&pasta, O_RDONLY)) return false;
    char nome[256];
    _f.getName(nome, sizeof(nome));
    _caminho = juntarCaminho(_caminho, nome);
    return true;
  }
  ~ArquivoSd() override { close(); }

  size_t write(const uint8_t* buf, size_t n) override {
    Trava t;
    if (!_f.isOpen()) return 0;
    const size_t gravados = _f.write(buf, n);
    if (gravados != n) falhou("escrita em", _caminho.c_str());
    return gravados;
  }
  size_t read(uint8_t* buf, size_t n) override {
    Trava t;
    if (!_f.isOpen()) return 0;
    const int lidos = _f.read(buf, n);
    return lidos < 0 ? 0 : (size_t)lidos;
  }
  void flush() override {
    Trava t;
    if (_f.isOpen() && !_f.sync()) falhou("sync de", _caminho.c_str());
  }
  bool seek(uint32_t pos, fs::SeekMode modo) override {
    Trava t;
    if (!_f.isOpen()) return false;
    switch (modo) {
      case fs::SeekCur: return _f.seekCur((int32_t)pos);
      case fs::SeekEnd: return _f.seekEnd((int32_t)pos);
      default:          return _f.seekSet(pos);
    }
  }
  size_t position() const override { return (size_t)_f.curPosition(); }
  size_t size() const override { return (size_t)_f.fileSize(); }
  bool setBufferSize(size_t) override { return true; }
  void close() override {
    Trava t;
    if (_f.isOpen() && !_f.close()) falhou("fechar", _caminho.c_str());
  }
  time_t getLastWrite() override {
    Trava t;
    uint16_t data = 0, hora = 0;
    if (!_f.isOpen() || !_f.getModifyDateTime(&data, &hora)) return 0;
    struct tm tm = {};
    tm.tm_year = FS_YEAR(data) - 1900;
    tm.tm_mon = FS_MONTH(data) - 1;
    tm.tm_mday = FS_DAY(data);
    tm.tm_hour = FS_HOUR(hora);
    tm.tm_min = FS_MINUTE(hora);
    tm.tm_sec = FS_SECOND(hora);
    return mktime(&tm);
  }
  const char* path() const override { return _caminho.c_str(); }
  const char* name() const override {
    const int barra = _caminho.lastIndexOf('/');
    return _caminho.c_str() + (barra >= 0 ? barra + 1 : 0);
  }
  boolean isDirectory() override { return _f.isDir(); }

  fs::FileImplPtr openNextFile(const char*) override {
    Trava t;
    if (!_f.isDir()) return fs::FileImplPtr();
    auto filho = std::make_shared<ArquivoSd>(_caminho);   // abrirProximo() completa o caminho
    if (!filho->abrirProximo(_f)) return fs::FileImplPtr();
    return filho;
  }
  boolean seekDir(long pos) override {
    Trava t;
    return _f.isDir() && _f.seekSet((uint64_t)pos);
  }
  String getNextFileName() override { return getNextFileName(nullptr); }
  String getNextFileName(bool* ehPasta) override {
    Trava t;
    if (!_f.isDir()) return String();
    ArquivoSd filho(_caminho);
    if (!filho.abrirProximo(_f)) return String();
    if (ehPasta) *ehPasta = filho.isDirectory();
    return String(filho.path());   // o destrutor fecha o filho
  }
  void rewindDirectory() override {
    Trava t;
    if (_f.isDir()) _f.rewind();
  }
  operator bool() override { return _f.isOpen(); }

 private:
  FsFile _f;
  String _caminho;
};

// ---------------- Sistema de arquivos ----------------
class SistemaSd : public fs::FSImpl {
 public:
  fs::FileImplPtr open(const char* caminho, const char* modo, const bool) override {
    Trava t;
    if (!sdMontado || !caminho || !modo) return fs::FileImplPtr();
    auto f = std::make_shared<ArquivoSd>(String(caminho));
    if (!f->abrir(flagsDoModo(modo))) return fs::FileImplPtr();
    return f;
  }
  bool exists(const char* caminho) override {
    Trava t;
    return sdMontado && comRecuperacao("exists", caminho, [&] { return sd.exists(caminho); });
  }
  bool rename(const char* de, const char* para) override {
    Trava t;
    return sdMontado && comRecuperacao("rename", de, [&] { return sd.rename(de, para); });
  }
  bool remove(const char* caminho) override {
    Trava t;
    return sdMontado && comRecuperacao("remove", caminho, [&] { return sd.remove(caminho); });
  }
  bool mkdir(const char* caminho) override {
    Trava t;
    return sdMontado && comRecuperacao("mkdir", caminho, [&] { return sd.mkdir(caminho, true); });
  }
  bool rmdir(const char* caminho) override {
    Trava t;
    return sdMontado && comRecuperacao("rmdir", caminho, [&] { return sd.rmdir(caminho); });
  }
};

fs::FS sistemaSd(std::make_shared<SistemaSd>());

void calcularUsado() {
  Trava t;
  const int32_t livres = sd.freeClusterCount();
  if (livres < 0) return;
  const uint64_t livresB = (uint64_t)livres * sd.bytesPerCluster();
  usadoCache = total > livresB ? total - livresB : 0;
}

// Há um cartão no leitor? Manda um CMD0 (reset) a 400 kHz e espera a resposta 0x01, em
// menos de 1 ms. Sem cartão a SdFat insiste no CMD0 por 2 s (SD_INIT_TIMEOUT) com o SPI
// preso, travando o LCD e o touch: por isso este teste vem antes de qualquer sd.begin().
bool cartaoResponde() {
  if (!spiSalvo) return false;
  pinMode(csSalvo, OUTPUT);
  spiSalvo->beginTransaction(SPISettings(400000, MSBFIRST, SPI_MODE0));
  digitalWrite(csSalvo, HIGH);
  for (int i = 0; i < 10; i++) spiSalvo->transfer(0xFF);   // >= 74 clocks com CS alto
  digitalWrite(csSalvo, LOW);
  const uint8_t cmd0[] = {0x40, 0, 0, 0, 0, 0x95};
  for (uint8_t b : cmd0) spiSalvo->transfer(b);
  uint8_t r = 0xFF;
  for (int i = 0; i < 10 && r == 0xFF; i++) r = spiSalvo->transfer(0xFF);
  digitalWrite(csSalvo, HIGH);
  spiSalvo->transfer(0xFF);
  spiSalvo->endTransaction();
  return r == 0x01;
}

// Reinicia o cartão e o volume (mesmo CS, SPI e velocidade). false = cartão sumiu.
bool reiniciarCartao() {
  Trava t;
  if (!spiSalvo) return false;
  const bool ok = cartaoResponde() && sd.begin(SdSpiConfig(csSalvo, SHARED_SPI, frequenciaUsada ? frequenciaUsada : freqPedida, spiSalvo));
  DBG(DBG_SYS, "SD: reiniciando o cartao... %s", ok ? "ok" : "FALHOU (cartao fora?)");
  sdMontado = ok;
  if (ok) sd.card()->readCID(&cidAtual);
  return ok;
}

}  // namespace

bool montar(uint8_t pinoCs, SPIClass& spi, uint32_t frequenciaHz) {
  if (!mutexSd) mutexSd = xSemaphoreCreateRecursiveMutex();
  Trava t;
  csSalvo = pinoCs;
  spiSalvo = &spi;
  freqPedida = frequenciaHz;
  sdMontado = false;
  if (!cartaoResponde()) {
    snprintf(textoErro, sizeof(textoErro), "sem cartao (nao respondeu ao reset)");
    return false;
  }
  // Fios compartilhados com o LCD podem não aguentar a velocidade pedida: tenta de novo
  // mais devagar antes de desistir
  const uint32_t tentativas[] = {frequenciaHz, 10000000, 4000000};
  for (size_t i = 0; i < sizeof(tentativas) / sizeof(tentativas[0]); i++) {
    const uint32_t hz = tentativas[i];
    if (hz > frequenciaHz || (i > 0 && hz == frequenciaHz)) continue;   // sem repetir a pedida
    if (sd.begin(SdSpiConfig(pinoCs, SHARED_SPI, hz, &spi))) {
      sdMontado = true;
      frequenciaUsada = hz;
      break;
    }
    // NÃO chamar sd.end() na falha: ele faz SPI.end() e desliga o barramento do LCD e do touch
    const uint8_t codigo = sd.card() ? sd.card()->errorCode() : 0;
    if (codigo == SD_CARD_ERROR_CMD0) {   // respondeu ao teste e parou: mal encaixado, não adianta insistir
      snprintf(textoErro, sizeof(textoErro), "cartao parou de responder ao reset");
      return false;
    }
    if (codigo) snprintf(textoErro, sizeof(textoErro), "erro 0x%02X (%s) a %lu MHz", codigo,
                         descricaoErro(codigo), (unsigned long)(hz / 1000000));
    else snprintf(textoErro, sizeof(textoErro), "sem particao FAT16/FAT32/exFAT");
  }
  if (!sdMontado) return false;
  tarefaDona = xTaskGetCurrentTaskHandle();
  sd.card()->readCID(&cidAtual);
  total = (uint64_t)sd.clusterCount() * sd.bytesPerCluster();
  calcularUsado();
  textoErro[0] = 0;
  return true;
}

int verificar() {
  if (!spiSalvo) return 0;
  Trava t;
  if (sdMontado) {
    cid_t cid;
    if (sd.card()->readCID(&cid)) {
      if (memcmp(&cid, &cidAtual, sizeof(cid)) == 0) return 0;   // o mesmo cartão, ok
      DBG(DBG_SYS, "SD: outro cartao no leitor, remontando");
      return montar(csSalvo, *spiSalvo, freqPedida) ? 1 : -1;
    }
    if (reiniciarCartao()) return 0;   // só um erro de comunicação: voltou
    DBG(DBG_SYS, "SD: cartao removido");
    sdMontado = false;
    return -1;
  }
  // Cartão que responde ao reset mas não monta (mal encaixado, com defeito, sem formatação)
  // custa até 2 s por tentativa com o SPI preso: depois de uma falha, espera 15 s
  static uint32_t falhaEm = 0;
  if (falhaEm && millis() - falhaEm < 15000) return 0;
  if (!montar(csSalvo, *spiSalvo, freqPedida)) {
    falhaEm = textoErro[0] && strncmp(textoErro, "sem cartao", 10) != 0 ? millis() : 0;
    if (falhaEm) DBG(DBG_SYS, "SD: cartao no leitor nao montou (%s); nova tentativa em 15 s", textoErro);
    return 0;
  }
  falhaEm = 0;
  return 1;
}

uint32_t frequencia() { return sdMontado ? frequenciaUsada : 0; }

bool montado() { return sdMontado; }
fs::FS& sistema() { return sistemaSd; }
const char* erro() { return textoErro; }

const char* formato() {
  switch (sd.fatType()) {
    case FAT_TYPE_FAT16:  return "FAT16";
    case FAT_TYPE_FAT32:  return "FAT32";
    case FAT_TYPE_EXFAT:  return "exFAT";
    default:              return "?";
  }
}

uint64_t totalBytes() { return sdMontado ? total : 0; }

uint64_t usadoBytes() {
  if (!sdMontado) return 0;
  if (xTaskGetCurrentTaskHandle() == tarefaDona) calcularUsado();
  return usadoCache;
}

}  // namespace discosd
