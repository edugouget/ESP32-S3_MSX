#pragma once
/*
  Dispositivos.h - O que fica nos slots do MSX (equivalente aos MSXDevice do openMSX):
  ROM simples, RAM com memory mapper, cartuchos com mapper (Konami, Konami SCC, ASCII8,
  ASCII16...) e a interface de disco com o WD2793 (estilos Philips e National).

  Cada dispositivo entrega, para cada bloco de 8 KB (0..7), um ponteiro direto para leitura
  e/ou escrita (acesso rápido) ou nullptr, e então a CPU chama read()/write().
*/
#include <stdint.h>
#include <stddef.h>

#include <FS.h>

namespace msx {

class MSXMotherBoard;
class SCC;

class Dispositivo {
 public:
  virtual ~Dispositivo() = default;
  virtual void reset() {}
  virtual const uint8_t* blocoLeitura(int bloco) { (void)bloco; return nullptr; }
  virtual uint8_t* blocoEscrita(int bloco) { (void)bloco; return nullptr; }
  virtual uint8_t read(uint16_t a) { (void)a; return 0xFF; }
  virtual void write(uint16_t a, uint8_t v) { (void)a; (void)v; }
};

// Imagem de ROM na PSRAM (o dono libera com liberarRom)
struct ImagemRom {
  uint8_t* dados = nullptr;
  uint32_t tam = 0;
  bool valida() const { return dados && tam; }
};
void liberarRom(ImagemRom& r);

// ROM fixa a partir de 'base' (ex.: BIOS em 0x0000, SUB-ROM em 0x0000, logo em 0x8000)
class RomSimples : public Dispositivo {
 public:
  void adicionar(const ImagemRom& rom, uint16_t base);   // várias partes no mesmo slot
  const uint8_t* blocoLeitura(int b) override { return blocos_[b]; }
 private:
  const uint8_t* blocos_[8] = {};
};

// RAM com memory mapper (portas FC..FF)
class RamMapper : public Dispositivo {
 public:
  explicit RamMapper(uint32_t kb);
  ~RamMapper() override;
  bool ok() const { return ram_ != nullptr; }
  void reset() override;
  const uint8_t* blocoLeitura(int b) override { return ptr(b); }
  uint8_t* blocoEscrita(int b) override { return ptr(b); }
  uint8_t lerPorta(int pagina) const { return seg_[pagina] | (uint8_t)~mascara_; }
  void escreverPorta(int pagina, uint8_t v) { seg_[pagina] = v & mascara_; }
 private:
  uint8_t* ram_ = nullptr;
  uint8_t seg_[4];
  uint8_t mascara_;
  uint8_t* ptr(int b) { return ram_ + (uint32_t)seg_[b >> 1] * 0x4000 + (b & 1) * 0x2000; }
};

// ---------------------------------------------------------------- cartuchos
enum class TipoRom : uint8_t { AUTO, PLANA, KONAMI, KONAMI_SCC, ASCII8, ASCII16, GENERICO8 };
const char* nomeTipoRom(TipoRom t);
TipoRom adivinharTipoRom(const uint8_t* d, uint32_t tam);   // igual ao RomFactory do openMSX
TipoRom tipoPeloNome(const char* nomeArquivo);              // "[KONAMI]", "[SCC]", "[ASCII8]"...

class Cartucho : public Dispositivo {
 public:
  Cartucho(MSXMotherBoard& mb, ImagemRom rom, TipoRom tipo);   // fica dono da ROM
  ~Cartucho() override;
  void reset() override;
  TipoRom tipo() const { return tipo_; }
  const uint8_t* blocoLeitura(int b) override;
  uint8_t read(uint16_t a) override;
  void write(uint16_t a, uint8_t v) override;
  SCC* scc() { return scc_; }
 private:
  MSXMotherBoard& mb_;
  ImagemRom rom_;
  TipoRom tipo_;
  uint32_t nBancos8_;          // bancos de 8 KB
  uint32_t banco_[8];          // banco de 8 KB em cada bloco (PLANA: deslocamento / 8 KB)
  bool vazio_[8];
  SCC* scc_ = nullptr;
  bool sccAtivo_ = false;
  void bancoInicial();
  void trocar(int bloco, uint32_t banco);
};

// ---------------------------------------------------------------- disco
enum class EstiloFDC : uint8_t { PHILIPS, NATIONAL };

// Controlador WD2793 + imagem .DSK no cartão SD
class WD2793 {
 public:
  void reset();
  bool inserir(int drive, const char* caminho);
  void ejetar(int drive);
  bool temDisco(int drive) const { return disco_[drive].ok; }
  const char* nomeDisco(int drive) const { return disco_[drive].nome; }

  uint8_t status();
  uint8_t trilha() const { return trilha_; }
  uint8_t setor() const { return setor_; }
  uint8_t dado();
  void comando(uint8_t v);
  void escreverTrilha(uint8_t v) { trilha_ = v; }
  void escreverSetor(uint8_t v) { setor_ = v; }
  void escreverDado(uint8_t v);
  bool irq() const { return irq_; }
  bool drq() const { return drq_; }
  void selecionar(int drive, int lado, bool motor) { drive_ = drive; lado_ = lado; motor_ = motor; }
  uint32_t* relogio = nullptr;   // contador de ciclos da placa (pulso de índice)

 private:
  struct Disco {
    bool ok = false;
    bool protegido = false;
    fs::File arquivo;
    uint8_t lados = 2, setoresPorTrilha = 9;
    char nome[40] = "";
  } disco_[2];
  int drive_ = 0, lado_ = 0;
  bool motor_ = false;
  uint8_t st_ = 0, trilha_ = 0, setor_ = 1, dado_ = 0, cmd_ = 0;
  uint8_t cabeca_[2] = {0, 0};
  bool irq_ = false, drq_ = false, tipo1_ = true;
  uint8_t buf_[512];
  int pos_ = 0, tamBuf_ = 0;
  enum { NADA, LER, ESCREVER, LER_END, ESCREVER_TRILHA } fase_ = NADA;

  Disco* atual() { return (drive_ >= 0 && drive_ < 2 && disco_[drive_].ok) ? &disco_[drive_] : nullptr; }
  bool lerSetor();
  bool gravarSetor();
  void formatarTrilha();
  void fim(uint8_t erro);
  long deslocamento(Disco& d, int setor) const;
};

class InterfaceDisco : public Dispositivo {
 public:
  InterfaceDisco(ImagemRom rom, EstiloFDC estilo, uint32_t* relogio);   // fica dono da ROM
  ~InterfaceDisco() override;
  void reset() override { fdc_.reset(); }
  const uint8_t* blocoLeitura(int b) override;
  uint8_t read(uint16_t a) override;
  void write(uint16_t a, uint8_t v) override;
  WD2793& fdc() { return fdc_; }
 private:
  ImagemRom rom_;
  EstiloFDC estilo_;
  WD2793 fdc_;
  uint8_t regLado_ = 0, regDrive_ = 0;
};

}  // namespace msx
