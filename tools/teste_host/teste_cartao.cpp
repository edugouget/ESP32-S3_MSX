// Testa cartao.cpp numa pasta que simula o cartão SD (com arquivos que já existiam)
#include <stdio.h>
#include "../../src/cartao.h"
extern std::string g_raizSd;
int main(int argc, char** argv) {
  g_raizSd = argv[1];
  printf("preparar: %d\n", cartao::preparar());
  cartao::carregarAjustes();
  printf("maquina antes: %d\n", cartao::ajusteInt("maquina", -1));
  cartao::definirAjuste("maquina", String(4));
  cartao::definirAjuste("tela", "nitida");
  printf("salvar: %d\n", cartao::salvarAjustes());
  uint16_t cal[5] = {300, 3500, 280, 3600, 7}, lido[5] = {};
  printf("calibracao: grava %d le %d -> %u %u %u %u %u\n", cartao::gravarCalibracao(cal), cartao::lerCalibracao(lido),
         lido[0], lido[1], lido[2], lido[3], lido[4]);
  cartao::carregarAjustes();
  printf("maquina depois: %d tela=%s\n", cartao::ajusteInt("maquina", -1), cartao::ajuste("tela").c_str());
  return 0;
}
