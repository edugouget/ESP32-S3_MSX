# Emulador MSX para ESP32-S3

Emulador de MSX1, MSX2 e MSX2+ para o **ESP32-S3 N16R8**, com **LCD SPI de 3,5" com touch**,
**teclado USB** na porta host e **cartão microSD**. O hardware e os módulos de LCD, touch,
teclado e SD são os mesmos do projeto `ESP32-S3_Writerdeck_LCD`. A arquitetura do emulador
segue a do [openMSX](https://github.com/openmsx/openmsx), simplificada para caber e rodar
em tempo real no microcontrolador.

![Adaptação ao LCD](docs/adaptacao_lcd.png)

*Telas geradas pelo próprio código do emulador (teste no PC, `tools/teste_host`): logo do
C-BIOS em SCREEN 5 ampliado 1,5x, SCREEN 0 com 80 colunas, SCREEN 7 (512x212) e o modo
"nítido" 1:1.*

## Hardware

| Parte | Ligação |
|---|---|
| ESP32-S3 N16R8 | 16 MB de flash QIO, 8 MB de PSRAM octal |
| LCD 3,5" Waveshare RPi LCD (A), ILI9486 480x320 | MISO 13, MOSI 11, SCLK 12, CS 10, DC 9, RST 8 |
| Touch XPT2046 | mesmo SPI, CS 14 |
| Leitor microSD | mesmo SPI, CS 6 (4 MHz) |
| Teclado USB | porta USB nativa (GPIO 19/20) em modo host |
| Som (opcional) | I2S para MAX98357A/PCM5102 (pinos em `src/config.h`, desligado por padrão) |
| Serial de depuração | UART0 (porta "COM"), 115200 |

## O que é emulado

Os módulos estão em `src/msx/`. Os nomes do openMSX equivalentes estão entre parênteses.

| Parte | Arquivo | Observações |
|---|---|---|
| CPU Z80 (`CPUCore`) | `Z80.cpp` | Todas as instruções, incluindo as não documentadas (IXh/IXl, SLL, DDCB com cópia, flags X/Y). Conta os ciclos com a espera M1 do MSX. |
| VDP (`VDP`, `SpriteChecker`) | `VDP.cpp` | TMS9918 (MSX1), V9938 (MSX2) e V9958 (MSX2+, YJK das SCREEN 10/11/12). Todos os modos, TEXT2 com piscar, sprites modo 1 e 2 (CC/IC, colisão, 5º/9º sprite), interrupção de linha, paleta. |
| Comandos do VDP (`VDPCmdEngine`) | `VDPCmd.cpp` | HMMC, YMMM, HMMM, HMMV, LMMC, LMCM, LMMM, LMMV, LINE, SRCH, PSET, POINT com as operações lógicas. Os comandos terminam na hora, sem o tempo real do VDP. |
| Slots (`MSXCPUInterface`) | `MSXMotherBoard.cpp` | Slots primários e expandidos, troca de página em blocos de 8 KB por ponteiro direto. |
| RAM (`MSXMemoryMapper`) | `Dispositivos.cpp` | 256 KB com memory mapper (64 KB no MSX1), na PSRAM. |
| Cartuchos (`RomFactory`) | `Dispositivos.cpp` | Plana, Konami, Konami SCC, ASCII 8K, ASCII 16K e genérico 8K. O tipo é detectado pela mesma heurística do openMSX. |
| SCC (`SCC`) | `Som.cpp` | 5 canais de onda. |
| PSG (`AY8910`) | `Som.cpp` | 3 canais, ruído e envelope. Também lê o joystick. |
| PPI / teclado (`MSXPPI`) | `MSXMotherBoard.cpp` | Matriz 11x8, LED do CAPS e clique das teclas. |
| RTC (`RP5C01`) | `MSXMotherBoard.cpp` | Registradores e RAM do relógio. O relógio não avança. |
| Disco (`WD2793`, `PhilipsFDC`, `NationalFDC`) | `Dispositivos.cpp` | Imagens `.DSK` de 360/720 KB no cartão SD, drives A: e B:. Leitura, gravação e formatação. |

### Máquinas

Escolha a máquina no menu. Os arquivos ficam em `/openmsx/bios` no cartão SD.

| Máquina | Arquivos | FDC |
|---|---|---|
| MSX2+ (C-BIOS) | `cbios/cbios_main_msx2+.rom`, `cbios/cbios_logo_msx2+.rom`, `cbios/cbios_sub.rom`, `cbios/cbios_disk.rom` | National |
| MSX2 (C-BIOS) | `cbios/cbios_main_msx2.rom`, `cbios/cbios_logo_msx2.rom`, `cbios/cbios_sub.rom`, `cbios/cbios_disk.rom` | National |
| MSX1 (C-BIOS) | `cbios/cbios_main_msx1.rom`, `cbios/cbios_logo_msx1.rom`, `cbios/cbios_disk.rom` | National |
| MSX2+ (BIOS original) | `msx2p.rom`, `msx2pext.rom`, `disk.rom` (opcional) | Philips |
| MSX2 (BIOS original) | `msx2.rom`, `msx2ext.rom`, `disk.rom` (opcional) | Philips |
| MSX1 (BIOS original) | `msx.rom`, `disk.rom` (opcional) | Philips |

O **C-BIOS** é uma BIOS livre (licença BSD, veja `sd_exemplo/openmsx/bios/cbios/LEIA-ME_cbios_licenca.txt`).
Ele vem embutido no firmware, que o grava no cartão sozinho (veja "Cartão SD" abaixo). Ele roda cartuchos e dá boot no MSX-DOS 1 pelo disco, mas
**não tem MSX-BASIC**.

Para ter o BASIC, use a BIOS de um MSX de verdade (é a ROM do seu aparelho; não vem com o
projeto). Para o MSX2:

- `msx2.rom` (32 KB): BIOS + BASIC
- `msx2ext.rom` (16 KB): SUB-ROM

O `disk.rom` precisa ser de uma interface **estilo Philips** (registradores do WD2793 em
0x7FF8), como as do Philips VG-8235 e NMS-8245 e do Sony HB-F700.

## Adaptação da resolução ao LCD de 480x320

O MSX2 desenha até 512x212, e o LCD tem 480x320 (`src/Display.cpp`):

| Modo do MSX | Na tela "ampliada" (padrão) | Na tela "nítida" |
|---|---|---|
| Linhas de 256 pixels (SCREEN 1-5, 8, 10-12 e MSX1) | 1,5x: 384x318 (212 linhas) ou 384x288 (192 linhas), centralizado | 1:1, centralizado |
| SCREEN 6 e 7 (512 pixels) | 512 para 480: cada 16 pixels viram 15, e os dois do meio são misturados (nada some) | os 480 pixels do meio |
| SCREEN 0 com 80 colunas (TEXT2) | o texto ocupa exatamente 480 pixels e vai 1:1 | igual |
| Vertical | 1,5x: cada 2 linhas viram 3 (212 para 318) | 1:1 |

Para caber no SPI de 20 MHz:

- Só as linhas que mudaram desde o último quadro vão para o LCD, agrupadas em retângulos.
- A emulação roda sempre a 60 quadros por segundo (50 no modo PAL).
- Quando o LCD não acompanha, a tela pula quadros. As colisões de sprites continuam sendo
  calculadas.
- A Serial mostra a cada 5 s quantos quadros foram emulados e quantos foram para o LCD.

Se o seu LCD aceitar, aumente `SPI_FREQUENCY` no `platformio.ini` (27 MHz costuma funcionar
no RPi LCD (A)). Teste antes de usar.

## Teclado

O mapeamento é por posição, no layout internacional do MSX (`src/teclado_msx.cpp`):

| Teclado USB | MSX |
|---|---|
| Letras, números, símbolos | mesma posição |
| Shift / Ctrl / Caps Lock | SHIFT / CTRL / CAPS |
| Alt esquerdo / AltGr | GRAPH / CODE |
| F1 a F5 | F1 a F5 |
| F6 ou Page Up | SELECT |
| F7, End ou Pause | STOP |
| Home / Insert / Delete / Backspace | HOME / INS / DEL / BS |
| Setas e teclado numérico | setas e teclado numérico |
| **F12** | **menu do emulador** |

Com a opção "Setas como joystick" ligada, as setas viram o joystick 1. O Espaço vira o
botão A e o M vira o botão B; as duas teclas continuam funcionando como teclas também.

## Menu

Abra o menu com **F12** ou tocando na tela. Use as setas, Enter e Esc, ou toque no item.

- Cartucho 1 e 2: escolher uma ROM em `/openmsx/roms` (o MSX reinicia) ou ejetar
- Disco A: e B: escolher um `.DSK` em `/openmsx/discos` (troca com o MSX ligado) ou ejetar
- Máquina: MSX1, MSX2 ou MSX2+, com C-BIOS ou BIOS original
- Tela: ampliada 1,5x ou nítida 1:1
- Setas como joystick
- Reiniciar o MSX
- Calibrar o touch. Tocar na tela ao ligar também recalibra.

As escolhas ficam salvas em `/openmsx/emulador.cfg` no cartão e voltam ao ligar.

Se a detecção automática errar o mapper de um cartucho, coloque o tipo no nome do arquivo:
`[KONAMI]`, `[SCC]`, `[ASCII8]`, `[ASCII16]`, `[PLANA]` ou `[GENERIC8]`.
Exemplo: `Jogo [ASCII16].rom`.

## Cartão SD

Tudo o que o emulador usa fica no cartão SD (FAT16, FAT32 ou exFAT), na pasta **`/openmsx`**.
A flash interna do ESP32-S3 guarda só o programa: o `partitions.csv` não tem partição de
arquivos, e as preferências e a calibração do touch não ficam na NVS.

Não é preciso preparar o cartão. Ao ligar, o firmware (`src/cartao.cpp`):

1. cria `/openmsx` e as subpastas que faltarem;
2. grava o C-BIOS em `/openmsx/bios/cbios`, só os arquivos que faltarem (ele vem embutido
   no programa, gerado por `tools/gerar_cbios_embutido.py`);
3. grava `/openmsx/roms/teste_teclado.rom`, se faltar: um cartucho de teste feito para este
   projeto (gerado por `tools/gerar_rom_teste_teclado.py`) que mostra na tela o que é digitado.
   Útil porque o C-BIOS não tem BASIC: sem cartucho ele para em "No cartridge found.";
4. grava um `LEIA-ME.txt` explicando as pastas, se não houver um.

**Os arquivos que já estão no cartão são mantidos:**

- o cartão nunca é formatado;
- nada fora de `/openmsx` é criado, alterado ou apagado;
- dentro de `/openmsx`, um arquivo que já existe não é substituído.

A única coisa que o MSX grava sozinho são as imagens `.DSK` que você puser num drive, quando
um programa salva no disquete.

```
/openmsx/bios/cbios/      C-BIOS (gravado pelo firmware)
/openmsx/bios/            BIOS originais: msx2.rom, msx2ext.rom, disk.rom... (opcional)
/openmsx/roms/            cartuchos .rom/.mx1/.mx2 (pode usar subpastas)
/openmsx/discos/          imagens .dsk
/openmsx/emulador.cfg     preferências (apague para voltar ao padrão)
/openmsx/toque.cal        calibração do touch (apague para calibrar de novo)
/openmsx/LEIA-ME.txt
```

A pasta `sd_exemplo/openmsx` do projeto tem a mesma estrutura, se preferir copiar pelo PC.

## Compilar e gravar

PlatformIO, com a mesma plataforma do Writerdeck:

```bash
pio run -t upload
```

```bash
pio device monitor
```

A Serial sai pela UART0, já que a USB nativa fica com o teclado.

## Teste no PC

`tools/teste_host` compila o núcleo do emulador e o `Display.cpp` no Linux, sem a placa. Os
stubs ficam em `tools/teste_host/stubs`. O teste dá boot no C-BIOS e grava a tela final do
LCD em PPM. Foi assim que as imagens acima foram geradas.

```bash
cd tools/teste_host && g++ -O2 -std=gnu++17 -Istubs -I../../src -o teste_host teste_host.cpp host_stubs.cpp ../../src/msx/*.cpp
```

```bash
cd tools/teste_host && ./teste_host 1 600 tela.ppm
```

## Limitações conhecidas

- Os comandos do VDP terminam na hora, sem o tempo real. Jogos que dependem da duração dos
  comandos podem ficar mais rápidos.
- Ainda não são emulados: scroll horizontal do V9958 (R26/R27), entrelaçado, MSX-MUSIC
  (FM-PAC), MSX-AUDIO, Kanji, cassete, mouse e SRAM de cartuchos (ASCII com save).
- O RTC guarda o que é gravado nele, mas o relógio não avança.

## Licença

GPL-2.0, a mesma do openMSX, em que a arquitetura se baseia (veja `LICENSE`). O C-BIOS
embutido (e em `sd_exemplo`) tem licença própria, do tipo BSD. A biblioteca
`lib/ESP32_USB_Host_HID` é Apache-2.0.
