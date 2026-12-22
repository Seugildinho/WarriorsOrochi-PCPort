@echo off
setlocal
title Warriors Orochi - medindo desempenho
rem Abre o jogo como o Setup deixou e mede onde o tempo vai enquanto voce joga.
rem Jogue ate a parte lenta (batalha cheia), fique nela um pouco e feche o jogo:
rem o relatorio sai em relatorios\perfil-<data>.txt (mande-o junto com
rem Warriors Orochi\data\port.log).
if not exist "%~dp0Warriors Orochi\WarriorsOrochi.exe" goto missing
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
