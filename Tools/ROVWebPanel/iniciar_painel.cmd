@echo off
rem =============================================================================
rem Inicia a ponte do painel web do ROVsim e abre o navegador.
rem Deixe esta janela aberta enquanto usar o painel; feche-a (ou Ctrl+C) para parar.
rem
rem Funciona nos dois jeitos:
rem   - na pasta do projeto (Tools\ROVWebPanel): compila e roda com "dotnet run"
rem   - no pacote baixado da pagina de Releases do GitHub: roda o ROVWebPanel.exe (nao precisa de .NET)
rem =============================================================================
title Painel ROVsim - feche esta janela para parar
cd /d "%~dp0"

echo.
echo  PAINEL DO ROVsim
echo.
echo  Onde o simulador esta rodando?
echo    Enter ............ neste mesmo computador
echo    IP do outro PC ... ex.: 192.168.0.10  (no PC do simulador: comando ipconfig, "Endereco IPv4")
echo.
set "SIM="
set /p SIM="  IP do simulador: "
if "%SIM%"=="" set "SIM=127.0.0.1"
echo.

rem Abre o navegador alguns segundos depois, quando a ponte ja estiver de pe
start "" /min cmd /c "timeout /t 5 >nul & start http://localhost:8080"

if exist "ROVWebPanel.exe" (
    ROVWebPanel.exe --sim %SIM%
) else (
    dotnet run -- --sim %SIM%
)
pause
