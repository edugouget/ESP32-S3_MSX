// Dispositivos.cpp - ROM, RAM mapper, cartuchos com mapper e interface de disco
#include "Dispositivos.h"

#include <esp_heap_caps.h>
#include <string.h>
#include <strings.h>

#include "../debug.h"
#include "../disco_sd.h"
#include "../lcd.h"
#include "MSXMotherBoard.h"
#include "Som.h"

namespace msx {

void liberarRom(ImagemRom& r) {
  if (r.dados) heap_caps_free(r.dados);
  r.dados = nullptr;
  r.tam = 0;
}

// ---------------------------------------------------------------- RomSimples
void RomSimples::adicionar(const ImagemRom& rom, uint16_t base) {
  if (!rom.valida()) return;
  for (uint32_t off = 0; off < rom.tam && base + off < 0x10000; off += 0x2000) {
    blocos_[(base + off) >> 13] = rom.dados + off;
  }
}

// ---------------------------------------------------------------- RamMapper
RamMapper::RamMapper(uint32_t kb) {
  uint32_t segs = kb / 16;
  if (segs < 4) segs = 4;
  // potência de 2 (máscara do mapper)
  uint32_t p = 4;
  while (p < segs && p < 256) p <<= 1;
  mascara_ = p - 1;
  ram_ = (uint8_t*)heap_caps_malloc(p * 0x4000, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!ram_) ram_ = (uint8_t*)malloc(p * 0x4000);
  if (ram_) memset(ram_, 0, p * 0x4000);
  reset();
}

RamMapper::~RamMapper() { heap_caps_free(ram_); }

void RamMapper::reset() {
  // Como no MSX: página 0 = segmento 3 ... página 3 = segmento 0
  for (int i = 0; i < 4; i++) seg_[i] = (3 - i) & mascara_;
}

// ---------------------------------------------------------------- tipos de ROM
const char* nomeTipoRom(TipoRom t) {
  switch (t) {
    case TipoRom::PLANA: return "Plana";
    case TipoRom::KONAMI: return "Konami";
    case TipoRom::KONAMI_SCC: return "Konami SCC";
    case TipoRom::ASCII8: return "ASCII 8K";
    case TipoRom::ASCII16: return "ASCII 16K";
    case TipoRom::GENERICO8: return "Generico 8K";
    default: return "Auto";
  }
}

TipoRom adivinharTipoRom(const uint8_t* d, uint32_t tam) {
  if (tam == 0) return TipoRom::PLANA;
  if (tam < 0x10000) return TipoRom::PLANA;
  if (tam == 0x10000 && !(d[0] == 'A' && d[1] == 'B')) return TipoRom::PLANA;
  // Conta as escritas "LD (nn),A" nos endereços de troca de banco de cada mapper
  // (mesma heurística do RomFactory do openMSX)
  uint32_t k = 0, scc = 0, a8 = 0, a16 = 0;
  for (uint32_t i = 0; i + 3 < tam; i++) {
    if (d[i] != 0x32) continue;
    const uint16_t v = d[i + 1] | (d[i + 2] << 8);
    switch (v) {
      case 0x5000: case 0x9000: case 0xB000: scc++; break;
      case 0x4000: case 0x8000: case 0xA000: k++; break;
      case 0x6800: case 0x7800: a8++; break;
      case 0x6000: k++; a8++; a16++; break;
      case 0x7000: scc++; a8++; a16++; break;
      case 0x77FF: a16++; break;
      default: break;
    }
  }
  if (a8) a8--;
  TipoRom t = TipoRom::GENERICO8;
  uint32_t melhor = 0;
  auto testar = [&](uint32_t n, TipoRom tipo) {
    if (n && n >= melhor) { melhor = n; t = tipo; }
  };
  testar(a8, TipoRom::ASCII8);
  testar(a16, TipoRom::ASCII16);
  testar(k, TipoRom::KONAMI);
  testar(scc, TipoRom::KONAMI_SCC);
  return t;
}

TipoRom tipoPeloNome(const char* nome) {
  String s(nome);
  s.toUpperCase();
  if (s.indexOf("[SCC]") >= 0 || s.indexOf("[KONAMI5]") >= 0 || s.indexOf("[KONAMISCC]") >= 0) return TipoRom::KONAMI_SCC;
  if (s.indexOf("[KONAMI]") >= 0 || s.indexOf("[KONAMI4]") >= 0) return TipoRom::KONAMI;
  if (s.indexOf("[ASCII8]") >= 0) return TipoRom::ASCII8;
  if (s.indexOf("[ASCII16]") >= 0) return TipoRom::ASCII16;
  if (s.indexOf("[PLANA]") >= 0 || s.indexOf("[PLAIN]") >= 0) return TipoRom::PLANA;
  if (s.indexOf("[GENERIC8]") >= 0) return TipoRom::GENERICO8;
  return TipoRom::AUTO;
}

// ---------------------------------------------------------------- Cartucho
Cartucho::Cartucho(MSXMotherBoard& mb, ImagemRom rom, TipoRom tipo) : mb_(mb), rom_(rom), tipo_(tipo) {
  if (tipo_ == TipoRom::AUTO) tipo_ = adivinharTipoRom(rom_.dados, rom_.tam);
  nBancos8_ = (rom_.tam + 0x1FFF) / 0x2000;
  if (!nBancos8_) nBancos8_ = 1;
  if (tipo_ == TipoRom::KONAMI_SCC) {
    scc_ = new SCC();
    scc_->reset();
  }
  bancoInicial();
}

Cartucho::~Cartucho() {
  delete scc_;
  liberarRom(rom_);
}

void Cartucho::reset() {
  sccAtivo_ = false;
  if (scc_) scc_->reset();
  bancoInicial();
}

void Cartucho::bancoInicial() {
  for (int b = 0; b < 8; b++) { banco_[b] = 0; vazio_[b] = true; }
  if (tipo_ == TipoRom::PLANA) {
    // Onde a ROM começa: até 32 KB em 0x4000 (espelhada nas outras páginas, como o
    // "Mirrored" do openMSX); 48/64 KB em 0x0000 se houver cabeçalho "AB" em 0x4000.
    uint32_t inicio = 0x4000;
    if (rom_.tam > 0x8000 && rom_.tam > 0x4001 && rom_.dados[0x4000] == 'A' && rom_.dados[0x4001] == 'B') inicio = 0;
    if (rom_.tam > 0x8000 && !(rom_.dados[0] == 'A' && rom_.dados[1] == 'B')) inicio = 0;
    // ROM de 16 KB que roda em 0x8000 (BASIC): fica espelhada, então aparece lá também
    const uint32_t tamEspelho = rom_.tam <= 0x2000 ? 0x2000 : rom_.tam <= 0x4000 ? 0x4000
                              : rom_.tam <= 0x8000 ? 0x8000 : 0x10000;
    for (int b = 0; b < 8; b++) {
      const uint32_t addr = b * 0x2000;
      if (rom_.tam > 0x8000) {
        if (addr < inicio || addr - inicio >= rom_.tam) continue;
        banco_[b] = (addr - inicio) / 0x2000;
      } else {
        banco_[b] = ((addr - inicio) & (tamEspelho - 1)) / 0x2000;
        if (banco_[b] * 0x2000 >= rom_.tam) banco_[b] %= nBancos8_;
      }
      vazio_[b] = false;
    }
    return;
  }
  // Mappers: bancos 0..3 em 0x4000..0xBFFF
  for (int b = 2; b < 6; b++) vazio_[b] = false;
  switch (tipo_) {
    case TipoRom::ASCII8:
    case TipoRom::ASCII16:
      for (int b = 2; b < 6; b++) banco_[b] = (tipo_ == TipoRom::ASCII16) ? (b & 1) : 0;
      break;
    default:
      for (int b = 2; b < 6; b++) banco_[b] = (b - 2) % nBancos8_;
      break;
  }
}

void Cartucho::trocar(int bloco, uint32_t banco) {
  banco %= nBancos8_;
  if (banco_[bloco] == banco && !vazio_[bloco]) return;
  banco_[bloco] = banco;
  vazio_[bloco] = false;
  mb_.remap();
}

const uint8_t* Cartucho::blocoLeitura(int b) {
  if (vazio_[b]) return nullptr;
  if (b == 4 && sccAtivo_) return nullptr;   // 0x9800..0x9FFF lê o SCC
  return rom_.dados + banco_[b] * 0x2000;
}

uint8_t Cartucho::read(uint16_t a) {
  const int b = a >> 13;
  if (sccAtivo_ && a >= 0x9800 && a < 0xA000) return scc_->ler(a & 0xFF);
  if (vazio_[b]) return 0xFF;
  return rom_.dados[banco_[b] * 0x2000 + (a & 0x1FFF)];
}

void Cartucho::write(uint16_t a, uint8_t v) {
  switch (tipo_) {
    case TipoRom::KONAMI:
      if (a >= 0x6000 && a < 0xC000) trocar(a >> 13, v);
      break;
    case TipoRom::KONAMI_SCC:
      if (sccAtivo_ && a >= 0x9800 && a < 0xA000) { scc_->escrever(a & 0xFF, v); break; }
      switch (a & 0xF800) {
        case 0x5000: trocar(2, v); break;
        case 0x7000: trocar(3, v); break;
        case 0x9000: {
          const bool ativo = (v & 0x3F) == 0x3F;
          trocar(4, v);
          if (ativo != sccAtivo_) { sccAtivo_ = ativo; mb_.remap(); }
          break;
        }
        case 0xB000: trocar(5, v); break;
        default: break;
      }
      break;
    case TipoRom::ASCII8:
      if (a >= 0x6000 && a < 0x8000) trocar(2 + ((a >> 11) & 3), v);
      break;
    case TipoRom::ASCII16:
      if (a >= 0x6000 && a < 0x6800) { trocar(2, v * 2); trocar(3, v * 2 + 1); }
      else if (a >= 0x7000 && a < 0x7800) { trocar(4, v * 2); trocar(5, v * 2 + 1); }
      break;
    case TipoRom::GENERICO8:
      if (a >= 0x4000 && a < 0xC000) trocar(a >> 13, v);
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------- WD2793
void WD2793::reset() {
  st_ = 0;
  trilha_ = 0;
  setor_ = 1;
  dado_ = 0;
  irq_ = drq_ = false;
  tipo1_ = true;
  fase_ = NADA;
  cabeca_[0] = cabeca_[1] = 0;
}

bool WD2793::inserir(int drive, const char* caminho) {
  ejetar(drive);
  if (!discosd::montado()) return false;
  Disco& d = disco_[drive];
  TravaLcd trava;
  d.arquivo = discosd::sistema().open(caminho, "r+");
  d.protegido = false;
  if (!d.arquivo) {
    d.arquivo = discosd::sistema().open(caminho, "r");
    d.protegido = true;
  }
  if (!d.arquivo) return false;
  const size_t tam = d.arquivo.size();
  switch (tam) {
    case 368640: d.lados = 1; d.setoresPorTrilha = 9; break;   // 360 KB
    case 327680: d.lados = 1; d.setoresPorTrilha = 8; break;   // 320 KB
    case 655360: d.lados = 2; d.setoresPorTrilha = 8; break;   // 640 KB
    default:     d.lados = 2; d.setoresPorTrilha = 9; break;   // 720 KB
  }
  const char* nome = strrchr(caminho, '/');
  strlcpy(d.nome, nome ? nome + 1 : caminho, sizeof(d.nome));
  d.ok = true;
  DBG(DBG_SYS, "Disco %c: %s (%u bytes, %u lado(s), %u setores/trilha%s)", 'A' + drive, caminho,
      (unsigned)tam, d.lados, d.setoresPorTrilha, d.protegido ? ", protegido" : "");
  return true;
}

void WD2793::ejetar(int drive) {
  Disco& d = disco_[drive];
  if (d.arquivo) {
    TravaLcd trava;
    d.arquivo.close();
  }
  d.ok = false;
  d.nome[0] = 0;
}

long WD2793::deslocamento(Disco& d, int setor) const {
  const int trilhaFisica = cabeca_[drive_ & 1];
  return ((long)(trilhaFisica * d.lados + lado_) * d.setoresPorTrilha + (setor - 1)) * 512L;
}

uint8_t WD2793::status() {
  irq_ = false;
  if (tipo1_) {
    uint8_t s = st_ & 0x19;   // busy, seek error, CRC
    Disco* d = atual();
    if (!d) {
      s |= 0x80;
    } else {
      s |= 0x20;   // cabeça carregada
      if (d->protegido) s |= 0x40;
      if (cabeca_[drive_ & 1] == 0) s |= 0x04;
      if (relogio && (*relogio % 715909) < 14000) s |= 0x02;   // pulso de índice (300 rpm)
    }
    return s;
  }
  uint8_t s = st_ & ~0x02;
  if (drq_) s |= 0x02;
  if (!atual()) s |= 0x80;
  return s;
}

void WD2793::fim(uint8_t erro) {
  fase_ = NADA;
  drq_ = false;
  st_ = erro;   // busy = 0
  irq_ = true;
}

bool WD2793::lerSetor() {
  Disco* d = atual();
  if (!d || setor_ < 1 || setor_ > d->setoresPorTrilha || lado_ >= d->lados) return false;
  DBG(DBG_RAW, "FDC: le trilha %d lado %d setor %d", cabeca_[drive_ & 1], lado_, setor_);
  TravaLcd trava;
  if (!d->arquivo.seek(deslocamento(*d, setor_))) return false;
  return d->arquivo.read(buf_, 512) == 512;
}

bool WD2793::gravarSetor() {
  Disco* d = atual();
  if (!d || d->protegido || setor_ < 1 || setor_ > d->setoresPorTrilha || lado_ >= d->lados) return false;
  TravaLcd trava;
  if (!d->arquivo.seek(deslocamento(*d, setor_))) return false;
  const bool ok = d->arquivo.write(buf_, 512) == 512;
  d->arquivo.flush();
  return ok;
}

void WD2793::formatarTrilha() {
  Disco* d = atual();
  if (!d || d->protegido || lado_ >= d->lados) return;
  memset(buf_, 0xE5, sizeof(buf_));
  TravaLcd trava;
  for (int s = 1; s <= d->setoresPorTrilha; s++) {
    if (d->arquivo.seek(deslocamento(*d, s))) d->arquivo.write(buf_, 512);
  }
  d->arquivo.flush();
}

void WD2793::comando(uint8_t v) {
  irq_ = false;
  if ((v & 0xF0) == 0xD0) {   // Force Interrupt
    fase_ = NADA;
    drq_ = false;
    st_ &= ~0x01;
    tipo1_ = true;
    if (v & 0x0F) irq_ = true;
    return;
  }
  cmd_ = v;
  const int dr = drive_ & 1;
  switch (v >> 4) {
    case 0x0:   // Restore
      cabeca_[dr] = 0;
      trilha_ = 0;
      tipo1_ = true;
      fim(0);
      return;
    case 0x1:   // Seek
      cabeca_[dr] = dado_ > 85 ? 85 : dado_;
      trilha_ = dado_;
      tipo1_ = true;
      fim(0);
      return;
    case 0x2: case 0x3: case 0x4: case 0x5: case 0x6: case 0x7: {   // Step / Step in / Step out
      static int direcao = 1;
      if ((v >> 4) >= 0x6) direcao = -1;
      else if ((v >> 4) >= 0x4) direcao = 1;
      int t = cabeca_[dr] + direcao;
      if (t < 0) t = 0;
      if (t > 85) t = 85;
      cabeca_[dr] = t;
      if (v & 0x10) trilha_ += direcao;
      tipo1_ = true;
      fim(0);
      return;
    }
    case 0x8: case 0x9:   // Read Sector
      tipo1_ = false;
      if (!lerSetor()) { fim(atual() ? 0x10 : 0x80); return; }
      fase_ = LER;
      pos_ = 0;
      tamBuf_ = 512;
      st_ = 0x01;
      drq_ = true;
      return;
    case 0xA: case 0xB: {  // Write Sector
      tipo1_ = false;
      Disco* d = atual();
      if (!d) { fim(0x80); return; }
      if (d->protegido) { fim(0x40); return; }
      if (setor_ < 1 || setor_ > d->setoresPorTrilha || lado_ >= d->lados) { fim(0x10); return; }
      fase_ = ESCREVER;
      pos_ = 0;
      st_ = 0x01;
      drq_ = true;
      return;
    }
    case 0xC: {   // Read Address
      tipo1_ = false;
      if (!atual()) { fim(0x80); return; }
      buf_[0] = cabeca_[dr];
      buf_[1] = lado_;
      buf_[2] = 1;
      buf_[3] = 2;      // 512 bytes
      buf_[4] = buf_[5] = 0;
      setor_ = cabeca_[dr];
      fase_ = LER_END;
      pos_ = 0;
      tamBuf_ = 6;
      st_ = 0x01;
      drq_ = true;
      return;
    }
    case 0xE:   // Read Track: não suportado (devolve fim sem dados)
      tipo1_ = false;
      fim(atual() ? 0 : 0x80);
      return;
    case 0xF: {   // Write Track (formatação)
      tipo1_ = false;
      Disco* d = atual();
      if (!d) { fim(0x80); return; }
      if (d->protegido) { fim(0x40); return; }
      fase_ = ESCREVER_TRILHA;
      pos_ = 0;
      st_ = 0x01;
      drq_ = true;
      return;
    }
    default:
      fim(0);
      return;
  }
}

uint8_t WD2793::dado() {
  if ((fase_ == LER || fase_ == LER_END) && drq_) {
    const uint8_t v = buf_[pos_++];
    dado_ = v;
    if (pos_ >= tamBuf_) {
      if (fase_ == LER && (cmd_ & 0x10)) {   // vários setores
        setor_++;
        if (lerSetor()) { pos_ = 0; return v; }
        fim(0x10);
      } else {
        fim(0);
      }
    }
    return v;
  }
  return dado_;
}

void WD2793::escreverDado(uint8_t v) {
  dado_ = v;
  if (!drq_) return;
  if (fase_ == ESCREVER) {
    buf_[pos_++] = v;
    if (pos_ >= 512) {
      if (!gravarSetor()) { fim(0x10); return; }
      if (cmd_ & 0x10) {
        setor_++;
        Disco* d = atual();
        if (d && setor_ <= d->setoresPorTrilha) { pos_ = 0; return; }
        fim(0x10);
        return;
      }
      fim(0);
    }
  } else if (fase_ == ESCREVER_TRILHA) {
    if (++pos_ >= 6250) {
      formatarTrilha();
      fim(0);
    }
  }
}

// ---------------------------------------------------------------- InterfaceDisco
InterfaceDisco::InterfaceDisco(ImagemRom rom, EstiloFDC estilo, uint32_t* relogio) : rom_(rom), estilo_(estilo) {
  fdc_.relogio = relogio;
  fdc_.reset();
}

InterfaceDisco::~InterfaceDisco() {
  fdc_.ejetar(0);
  fdc_.ejetar(1);
  liberarRom(rom_);
}

const uint8_t* InterfaceDisco::blocoLeitura(int b) {
  // ROM de 16 KB em 0x4000..0xBFFF (espelhada); os blocos com registradores do FDC
  // (0x6000..0x7FFF e 0xA000..0xBFFF) passam por read()
  if (b < 2 || b > 5 || b == 3 || b == 5 || !rom_.valida()) return nullptr;
  return rom_.dados + ((b * 0x2000) & 0x3FFF) % (rom_.tam < 0x4000 ? 0x4000 : rom_.tam);
}

uint8_t InterfaceDisco::read(uint16_t a) {
  if (a < 0x4000 || a >= 0xC000) return 0xFF;
  if (estilo_ == EstiloFDC::PHILIPS) {
    switch (a & 0x3FFF) {
      case 0x3FF8: return fdc_.status();
      case 0x3FF9: return fdc_.trilha();
      case 0x3FFA: return fdc_.setor();
      case 0x3FFB: return fdc_.dado();
      case 0x3FFC: return regLado_ | 0xFE;
      case 0x3FFD: return (regDrive_ & ~0x04) | 0x04;   // bit 2: disco não trocado
      case 0x3FFF: {
        uint8_t v = 0xFF;
        if (fdc_.irq()) v &= ~0x40;
        if (fdc_.drq()) v &= ~0x80;
        return v;
      }
      default: break;
    }
  } else {
    switch (a & 0x3FC7) {
      case 0x3F80: return fdc_.status();
      case 0x3F81: return fdc_.trilha();
      case 0x3F82: return fdc_.setor();
      case 0x3F83: return fdc_.dado();
      case 0x3F84: case 0x3F85: case 0x3F86: case 0x3F87: {
        uint8_t v = 0x7F;
        if (fdc_.irq()) v |= 0x80;
        if (fdc_.drq()) v &= ~0x40;
        return v;
      }
      default: break;
    }
  }
  const uint32_t off = a & 0x3FFF;
  return off < rom_.tam ? rom_.dados[off] : 0xFF;
}

void InterfaceDisco::write(uint16_t a, uint8_t v) {
  if (a < 0x4000 || a >= 0xC000) return;
  if (estilo_ == EstiloFDC::PHILIPS) {
    switch (a & 0x3FFF) {
      case 0x3FF8: fdc_.comando(v); break;
      case 0x3FF9: fdc_.escreverTrilha(v); break;
      case 0x3FFA: fdc_.escreverSetor(v); break;
      case 0x3FFB: fdc_.escreverDado(v); break;
      case 0x3FFC:
        regLado_ = v & 1;
        fdc_.selecionar((regDrive_ & 3) == 1 ? 1 : (regDrive_ & 3) == 3 ? -1 : 0, regLado_, regDrive_ & 0x80);
        break;
      case 0x3FFD:
        regDrive_ = v;
        fdc_.selecionar((v & 3) == 1 ? 1 : (v & 3) == 3 ? -1 : 0, regLado_, v & 0x80);
        break;
      default: break;
    }
  } else {
    switch (a & 0x3FC7) {
      case 0x3F80: fdc_.comando(v); break;
      case 0x3F81: fdc_.escreverTrilha(v); break;
      case 0x3F82: fdc_.escreverSetor(v); break;
      case 0x3F83: fdc_.escreverDado(v); break;
      case 0x3F84: case 0x3F85: case 0x3F86: case 0x3F87:
        fdc_.selecionar((v & 3) == 1 ? 0 : (v & 3) == 2 ? 1 : -1, (v >> 2) & 1, v & 0x08);
        break;
      default: break;
    }
  }
}

}  // namespace msx
