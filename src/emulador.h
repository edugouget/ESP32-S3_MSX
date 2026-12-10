#pragma once
/*
  emulador.h - Liga o MSX ao hardware: escolhe a máquina, carrega BIOS/cartuchos/discos do
  cartão SD, roda um quadro por vez em tempo real e abre o menu (F12 ou toque na tela).
*/
#include <Arduino.h>

#include "msx/MSXMotherBoard.h"

namespace emulador {

struct DefMaquina {
  const char* nome;
  msx::Modelo modelo;
  const char* principal;   // arquivos em /openmsx/bios
  const char* logo;
  const char* sub;
  const char* disco;
  msx::EstiloFDC fdc;
};

int numMaquinas();
const DefMaquina& maquina(int i);
int maquinaAtual();
bool maquinaDisponivel(int i);   // BIOS principal (e sub) existem no cartão

bool iniciar();                  // depois do LCD, do SD e do USB
void passo();                    // um quadro

bool trocarMaquina(int i, String& erro);
bool carregarCartucho(int n, const char* caminho, String& erro);
void ejetarCartucho(int n);
String nomeCartucho(int n);
bool temInterfaceDisco();
bool inserirDisco(int drive, const char* caminho);
void ejetarDisco(int drive);
String nomeDisco(int drive);
void reset();
void salvarPreferencias();   // escala, joystick, máquina, cartuchos e discos

}  // namespace emulador
