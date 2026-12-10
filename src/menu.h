#pragma once
/*
  menu.h - Menu do emulador no LCD (F12 ou toque na tela).
  Navegação pelo teclado (setas, Enter, Esc, PgUp/PgDn) ou pelo touch (toque no item).
*/

namespace menu {

void abrir();
// Tela de aviso. esperar = aguarda tecla/toque.
void mensagem(const char* titulo, const char* texto, bool esperar);

}  // namespace menu
