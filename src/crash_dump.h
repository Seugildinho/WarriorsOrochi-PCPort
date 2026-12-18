#pragma once
// Despejo de falha: se o port cair (acesso invalido, divisao por zero, estouro
// de pilha...), grava em data\ antes de fechar:
//   crash-AAAAMMDD-HHMMSS.dmp      minidump do Windows: abra no Visual Studio
//                                  (ou WinDbg) com o WarriorsOrochi.pdb ao lado
//                                  do .exe; ele para na linha C++ da falha. As
//                                  funcoes geradas se chamam FUN_<endereco PS2>.
//   crash-AAAAMMDD-HHMMSS.txt      resumo: codigo da excecao, modulo+deslocamento,
//                                  thread, pc e registradores do EE.
//   crash-AAAAMMDD-HHMMSS-ee.bin   os 32 MB de memoria do EE naquele instante.
// O resumo tambem vai para data\port.log. OROCHI_CRASH_DUMP=0 desliga;
// OROCHI_CRASH_DUMP=full grava a memoria inteira do processo no .dmp (grande).

#include <filesystem>

class PS2Runtime;

void orochiInstallCrashDump(const std::filesystem::path &folder);
// The guest state (EE pc, registers, RAM) is added once the runtime exists.
void orochiCrashDumpAttachRuntime(PS2Runtime *runtime);
