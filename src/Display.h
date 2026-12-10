#pragma once
/*
  Display.h - Leva os quadros do MSX ao LCD de 480x320 (tarefa própria no núcleo 0).

  Adaptação de resolução (o MSX2 tem linhas de 512 pixels e 212 linhas; o LCD tem 480x320):
    - Vertical: 1,5x (212 -> 318 linhas, 192 -> 288), cada par de linhas vira três.
    - Linhas de 256 pixels (SCREEN 1..5, 8, 10..12): 1,5x -> 384 pixels, centralizado.
    - Linhas de 512 pixels (SCREEN 6 e 7): 512 -> 480, juntando 16 pixels em 15 (os dois
      pixels de cada junção são misturados, nada some).
    - TEXT2 (80 colunas, SCREEN 0 WIDTH 80): o texto ocupa exatamente os 480 pixels do meio
      da linha de 512, então vai 1:1 (sem perder nitidez).
  Modo "Nítido": sem ampliar (256 -> 256, 512 -> 480 cortando as bordas; 1 linha = 1 linha).

  O SPI do LCD (20 MHz) não manda 60 quadros cheios por segundo: só as linhas que mudaram
  desde o último quadro enviado são transmitidas. Se o LCD ficar para trás, quadros são
  pulados (o emulador continua em tempo real).
*/
#include <Arduino.h>

#include "msx/VDP.h"

namespace display {

enum class Escala : uint8_t { AMPLIADA, NITIDA };

bool iniciar();                       // aloca os quadros e cria a tarefa
msx::Quadro* quadroParaDesenhar();    // quadro livre para o emulador desenhar (nullptr: pular)
void quadroPronto(msx::Quadro* q);    // entrega o quadro desenhado
void pausar(bool pausa);              // pausa a tarefa (menu usa o LCD diretamente)
void redesenharTudo();                // o próximo quadro é enviado inteiro
void definirEscala(Escala e);
Escala escala();
uint32_t quadrosPorSegundoLcd();      // quadros enviados ao LCD no último segundo

#ifdef TESTE_HOST
void enviarAgora(const msx::Quadro* q);   // teste no PC (tools/teste_host)
#endif

}  // namespace display
