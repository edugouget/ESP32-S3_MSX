#pragma once
/*
  disco_sd.h - Cartão microSD pela SdFat (FAT16, FAT32 e exFAT), visto como um fs::FS comum.

  A biblioteca SD do Arduino-ESP32 usa o FatFs do ESP-IDF, que vem compilado sem exFAT.
  A SdFat lê os três formatos; este adaptador a embrulha na mesma interface fs::FS / File
  da FFat, então os apps (E-Book, Editor, Jogos, transferência, Servidor WEB) não mudam.

  - Todas as operações passam por uma trava (recursiva): seguro em mais de uma tarefa.
  - O cartão divide o SPI com o LCD e o touch (SHARED_SPI: uma transação por operação).
  - Nomes longos em UTF-8 (USE_UTF8_LONG_NAMES no platformio.ini), como na FFat.
*/
#include <Arduino.h>
#include <FS.h>

class SPIClass;

namespace discosd {

// Monta o cartão (CS próprio, SPI já iniciado). false = sem cartão ou formato inválido.
bool montar(uint8_t pinoCs, SPIClass& spi, uint32_t frequenciaHz);

bool montado();

// Confere o leitor (chamar de tempos em tempos, fora dos apps): monta um cartão inserido
// com a placa ligada, desmonta um que foi tirado e remonta se trocaram o cartão.
// 1 = cartão montado agora, -1 = cartão saiu, 0 = nada mudou.
int verificar();
fs::FS& sistema();            // o cartão como fs::FS (válido só com montado())
const char* formato();        // "FAT16", "FAT32", "exFAT" ou "?"
const char* erro();           // descrição do último erro de montagem
uint32_t frequencia();        // velocidade do SPI em uso (Hz); pode ser menor que a pedida

uint64_t totalBytes();
// Espaço usado. Na tarefa que montou o cartão é recalculado na hora; nas outras tarefas
// (ex.: linha @ST da depuração) devolve o último valor calculado, sem tocar no cartão.
uint64_t usadoBytes();

}  // namespace discosd
