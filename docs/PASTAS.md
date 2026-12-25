# O que há em cada pasta

Para jogar bastam os atalhos da raiz e a pasta `Warriors Orochi`. O resto serve para compilar e estudar o jogo.

| Pasta ou arquivo | Para que serve | Vai para o GitHub? |
|---|---|---|
| `Abrir port.cmd`, `Configurar port.cmd` | Abrir o jogo e o Setup | sim |
| `Abrir port (medir FPS).cmd`, `Medir desempenho (perfil).cmd` | Abrir o jogo medindo; o resultado sai em `logs` e `relatorios` | sim |
| `Warriors Orochi/` | O jogo pronto: os dois programas e o LEIA-ME | não |
| `Warriors Orochi/programa` | Bibliotecas, shaders e licenças de que os programas precisam | não |
| `Warriors Orochi/data/mc0`, `mc0-backup` | **Seus saves** e a cópia do save anterior | não |
| `Warriors Orochi/data/capturas` | Fotos tiradas com F12 | não |
| `Warriors Orochi/data/orochi-settings.ini` | Suas escolhas do Setup | não |
| `src/` | Código do port | sim |
| `tools/`, `config/`, `patches/` | Ferramentas, endereços do jogo e correções nas bibliotecas | sim |
| `assets/`, `thirdparty/` | Ícone, logotipo, shaders prontos e o renderizador do PCSX2 | sim |
| `docs/` | Este guia; em `docs/historico`, as notas de outubro | sim |
| `HANDOFF.md` | Notas de trabalho: o que foi feito, como e o que falta | sim |
| `build-tools/` | Compilação; refeita do zero em uns 20 minutos se for apagada | não |
| `generated/` | Código do jogo convertido para C++ a partir da sua ISO | não |
| `vendor/` | PS2Recomp, Ghidra e Java baixados por `make deps` e `make ghidra` | não |
| `local/` | Dados tirados da sua ISO, cartões de teste e amostras; `local/teste` é onde o Claude joga | não |
| `logs/`, `relatorios/` | Registros das compilações e das medições | não |
