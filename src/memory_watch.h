#pragma once
// Vigia de escrita na memoria do jogo: diz QUEM (funcao do port ou do jogo)
// gravou num endereco, com os breakpoints de dados do processador (DR0-DR3).
// So para diagnostico; sem OROCHI_WATCH nada disto existe.
//
//   OROCHI_WATCH=0x16c2740,0x16c2760      ate 4 enderecos do EE, 8 bytes cada
//   OROCHI_WATCH=find:<bytes hex>+<desl>  procura os bytes na memoria do jogo
//                                         (o endereco muda com a fase) e vigia
//                                         <desl> bytes depois do comeco deles
//
// Limite conhecido: com um endereco armado, a janela do port para de responder
// (controles e botoes automaticos); o jogo e o registro continuam.
//
// Cada escritor novo sai uma vez no log, com a pilha em "modulo+deslocamento":
// tools/crash_symbols.py <log> mostra as funcoes e linhas.
class PS2Runtime;
void installOrochiMemoryWatch(PS2Runtime &runtime);

// Salva os 32 MB da memoria do jogo em <OROCHI_GIF_CAPTURE>-memoria-<hora>.bin
// (no maximo 2 por partida). Chamada quando um defeito e gravado.
void orochiSaveGuestMemory();
