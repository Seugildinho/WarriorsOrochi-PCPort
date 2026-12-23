@echo off
setlocal
title Warriors Orochi - medindo desempenho
rem Abre o jogo como o Setup deixou e mede onde o tempo vai enquanto voce joga.
rem Jogue ate a parte lenta (batalha cheia), fique nela um pouco e feche o jogo:
rem o relatorio sai em relatorios\perfil-<data>.txt (mande-o junto com
rem Warriors Orochi\data\port.log).
if not exist "%~dp0Warriors Orochi\WarriorsOrochi.exe" goto missing
rem Defeito na tela (textura esticada, tremor): aperte L3+R3 (os dois
rem analogicos) no controle, ou F9, logo depois de ver; um bipe confirma. Os
rem ultimos 3 segundos de desenho vao para logs\defeito-<hora>.ogif (ate 256 MB)
rem e a imagem para Warriors Orochi\data.
rem O detector automatico de texturas esticadas (logs\defeito-auto-<hora>.ogif)
rem custa desempenho: para liga-lo, tire o "rem" da linha OROCHI_SPIKES abaixo.
rem set "OROCHI_SPIKES=1"
if not exist "%~dp0logs" mkdir "%~dp0logs"
set "OROCHI_GIF_CAPTURE=%~dp0logs\defeito"
set "OROCHI_GIF_HISTORY=180"
echo Viu um defeito na tela? Aperte os dois analogicos juntos (L3+R3) ou F9 logo em seguida.
python "%~dp0tools\profile_play.py"
if errorlevel 1 goto failed
pause
exit /b 0
:missing
echo Nao foi possivel encontrar o executavel do port.
pause
exit /b 2
:failed
echo A medicao terminou com erro (precisa do Python instalado).
pause
exit /b 1
