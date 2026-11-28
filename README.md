<div align="center">

# ROVsim

[English](README.en.md) · **Português**

**Simulador de ROV work-class em Unreal Engine 5 / C++ — hidrodinâmica real, pilotos automáticos, sensores NMEA, console web de superfície e observadores em multiplayer.**

![Unreal Engine](https://img.shields.io/badge/Unreal%20Engine-5.8-0E1128?logo=unrealengine)
![C++](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)
![.NET](https://img.shields.io/badge/.NET-8-512BD4?logo=dotnet)
![Plataforma](https://img.shields.io/badge/plataforma-Windows-0078D6?logo=windows)
![Testes](https://img.shields.io/badge/smoke%20test-10%2F10%20verifica%C3%A7%C3%B5es-2EA44F)

![Station keeping contra corrente lateral e swell](docs/images/hud-station-keeping.png)

<sub>Station keeping a 15 m contra 1 nó de corrente lateral e swell de 2 m: rumo, profundidade e posição mantidos, com o propulsor lateral empurrando contra a corrente.</sub>

</div>

---

## Visão geral

O ROVsim simula o **Doc Ricketts** da MBARI, um ROV work-class de 4,7 toneladas, usando as especificações
publicadas (massa, dimensões, empuxo) para alimentar um **modelo hidrodinâmico de 6 graus de liberdade**.
Ele foi construído como um simulador offshore de treinamento/operação: o veículo pode ser pilotado pelo
teclado ou por um gamepad, ou de fora, pelos mesmos tipos de interface que um ROV real oferece —
comandos de pilotagem por UDP, um protocolo de comandos por TCP, um fluxo de telemetria e **saídas de
sensores NMEA 0183** por UDP, TCP e serial.

Um **console web de superfície** mostra tudo o que o piloto ou o supervisor precisa, pode rodar em outro
computador, e outros jogadores podem entrar na sessão como **observadores** pela rede.

### Destaques

- **Física a partir da ficha técnica** — empuxo com momento de restauração, arrasto de Fossen por eixo
  sobre a velocidade relativa à água, massa adicional, atraso dos propulsores, efeito cata-vento.
- **Ambiente oceânico** — corrente e **swell** pela teoria linear de ondas (Airy) com as forças de inércia
  de Morison: o veículo acompanha as órbitas da onda, e o movimento diminui com a profundidade como e^(−kz).
- **Pilotos automáticos como em consoles comerciais** — rumo, profundidade, altitude e **station keeping
  (DP)**, com um **filtro de ondas** notch e gain scheduling, para os propulsores combaterem a corrente e
  não cada onda.
- **Interfaces de veículo real** — protocolos UDP/TCP com watchdog, framing e validação; cinco
  instrumentos emulados falando NMEA (girobússola, sensor de movimento, DVL, profundímetro, altímetro).
- **Console web de superfície** — ponte em ASP.NET Core + painel por WebSocket; pacote de um clique
  publicado pelo **GitHub Actions** para usar em outro PC.
- **Multiplayer** — listen server com servidor autoritativo e observadores com câmera livre; suavização
  verificada com um enlace emulado de 200 ms de atraso e 5% de perda.
- **Validação automática** — um smoke test dentro do jogo com 10 verificações quantitativas, testes
  unitários e um teste de rede que mede atraso e erro entre host e observador.

## Imagens

| | |
|:---:|:---:|
| ![Fundo do mar com os faróis do ROV](docs/images/seabed-lights.png) | ![Câmera do piloto com neve marinha](docs/images/cockpit-marine-snow.png) |
| No fundo: faróis e saídas dos sensores no HUD | Câmera do piloto (cockpit) com neve marinha em Niagara |
| ![Observador do multiplayer](docs/images/multiplayer-observer.png) | ![Console web de superfície](docs/images/web-panel.png) |
| Observador do multiplayer com câmera livre em órbita | Console web: instrumentos, botões, sensores NMEA |

## Arquitetura

```mermaid
flowchart LR
    subgraph SIM["Simulador · Unreal Engine 5 (listen server)"]
        PAWN["AROVPawn<br/>física · autos · input"]
        UDP["UdpLink<br/>UDP 5000 entra · 5001 sai"]
        TCP["TcpCommands<br/>TCP 5002"]
        SENS["SensorEmulator<br/>NMEA UDP · TCP · COM"]
        PAWN --- UDP & TCP & SENS
    end

    subgraph TOP["PC de superfície (o mesmo ou outro computador)"]
        BRIDGE["Ponte ROVWebPanel<br/>ASP.NET Core"]
        BROWSER["Painel no navegador"]
        BRIDGE <-- "WebSocket 10 Hz" --> BROWSER
    end

    OBS["Observadores<br/>(replicação da Unreal)"]
    EXT["Ferramentas externas<br/>PowerShell · qualquer cliente UDP/TCP"]

    UDP -- "telemetria JSON" --> BRIDGE
    SENS -- "NMEA 0183" --> BRIDGE
    BRIDGE -- "comandos · TELEMETRY SUBSCRIBE" --> TCP
    EXT -- "comandos de pilotagem" --> UDP
    SIM -- "movimento + FROVNetState" --> OBS
```

O simulador nunca fala direto com o painel: a ponte usa **apenas as interfaces de rede do simulador**,
exatamente como um console de superfície real fala com um veículo.

## Modelo de simulação

| Modelo | Implementação |
|---|---|
| Massa, casco | 4.763 kg; caixa de colisão de 3,66 × 1,83 × 2,13 m (ficha da MBARI) |
| Empuxo | Arquimedes, ρ = 1025 kg/m³, V = 4,66 m³ → ~13 kg de flutuação positiva; centro de carena 20 cm acima do CG → momento de restauração |
| Arrasto | Linear + quadrático por eixo (modelo diagonal de Fossen) sobre a velocidade **relativa à água**; áreas projetadas de 3,9 / 7,8 / 6,7 m² |
| Massa adicional | 0,4 / 0,7 / 0,9 da massa (surge / sway / heave), 0,5 para a inércia |
| Propulsores | Surge 650 kgf, heave 550 kgf; atraso de 1ª ordem de 0,25 s; sem empuxo fora d'água |
| Corrente | Velocidade e direção *para onde* a água vai; a força lateral atua 30 cm atrás do CG, então uma corrente lateral gira a proa para dentro dela |
| Swell | Ondas lineares de águas profundas (λ = gT²/2π): velocidade orbital a·ω·e^(−kz) no arrasto, inércia de Morison (Froude-Krylov + massa adicional) com aceleração convectiva, elevação da superfície na fração submersa, limite de quebra λ/7, rampa de entrada de 2 períodos |

O desempenho resultante bate com um ROV work-class real: surge ≈ 1,6 m/s (3,2 nós), heave ≈ 1,2 m/s,
yaw ≈ 29 °/s. Um **modo Demonstração** troca a física por cinemática estilo arcade, com colisão por varredura.

## Pilotos automáticos e filtro de ondas

- **Auto rumo** — PID sobre o erro de rumo pelo caminho mais curto; o termo integral cancela o torque do
  cata-vento quando o veículo é mantido contra uma corrente lateral.
- **Auto profundidade / altitude** — PID no eixo de heave (a altitude vem de um raio de altímetro para baixo).
- **Station keeping (DP)** — um PID por eixo do mundo (Norte, Leste); o integral aprende a força da
  corrente, e a força pedida é girada para o referencial do casco e dividida entre surge e sway.
- **Filtro de ondas** — um notch de 2ª ordem na frequência do swell remove o movimento da onda da posição,
  da profundidade e das velocidades. Com swell, o laço de profundidade passa para ganhos mais lentos (gain
  scheduling): durante o desenvolvimento, um notch perto da banda do laço produziu um ciclo-limite de ±1,8 m.
- **Comportamento amigável ao piloto** — como nos consoles comerciais, o comando do piloto move o alvo; ao
  soltar, o auto freia e grava o alvo onde o veículo parou (*ajustando → freando → segurando*).

## Interfaces

| Porta | Protocolo | Sentido | Conteúdo |
|---|---|---|---|
| 5000 | UDP · JSON | entra | Comandos de pilotagem (`surge`, `sway`, `heave`, `yaw`, número de sequência) com watchdog de segurança de 0,5 s |
| 5001 | UDP · JSON | sai | Telemetria a 10 Hz — navegação, velocidades, empuxo, ambiente, fases dos autos (liga/desliga) |
| 5002 | TCP · texto | entra/sai | Protocolo de comandos com respostas `OK`/`ERR` |
| 10001–10004 | UDP · NMEA | sai | Girobússola `$HEHDT` 10 Hz, movimento `$PRDID` 20 Hz, profundidade `$PRSMD` 2 Hz, altímetro `$SDDPT` 5 Hz |
| 10010 | TCP · NMEA | sai | DVL `$VDVBW` 5 Hz (velocidade em relação à água e ao fundo) |
| COM20 | Serial · NMEA | sai | Profundidade e altímetro como instrumentos seriais clássicos (9600 8N1); reserva por UDP enquanto a porta não existir |

```text
> SWELL 2 10 270
OK SWELL 2.00 10.0 270  (comprimento 156 m)
> AUTO POS -45.5 46
OK AUTO POS -45.5 46.0
> CURRENT 1,5 0
ERR use CURRENT <nos> <direcao_graus>  (ex.: CURRENT 1.5 90)
```

Comandos: `PING`, `STATUS`, `RESET`, `MODE SIM|DEMO`, `LIGHTS ON|OFF`, `CAMERA EXT|COCKPIT`,
`CURRENT <nós> <para°>`, `SWELL <m> <s> <de°>`, `AUTO HEADING|DEPTH|ALT ON|OFF|<valor>`,
`AUTO POS ON|OFF|<norte> <leste>`, `AUTO OFF`, `TELEMETRY ON|OFF|SUBSCRIBE|UNSUBSCRIBE`.
As entradas são validadas e as respostas informam os valores realmente aplicados (por exemplo, uma altura
de swell cortada pelo limite de quebra).

## Console web de superfície

`Tools/ROVWebPanel` é uma ponte em ASP.NET Core, sem dependências de terceiros, que transforma os fluxos
UDP/TCP/NMEA num painel por WebSocket a 10 Hz: bússola com o alvo do auto, horizonte artificial,
velocidades e empuxo, fases dos autos, ambiente, gráficos dos últimos 60 s, decodificação NMEA ao vivo com
taxa e estatística de checksum, botões liga/desliga que sempre refletem o estado do simulador e um console
para o protocolo TCP.

**Em outro computador**, abra `http://<IP do simulador>:8080`, ou baixe o `ROVWebPanel-win-x64.zip` da
página **[Releases](../../releases)** (autocontido, não precisa de .NET), rode o `iniciar_painel.cmd` e
digite o IP do simulador. A ponte manda `TELEMETRY SUBSCRIBE`, e o simulador passa a enviar telemetria e
sensores para aquele computador até a conexão fechar. O pacote é gerado pelo
[GitHub Actions](.github/workflows/web-panel-release.yml) a cada tag `painel-v*`.

## Multiplayer

A máquina do piloto é um **listen server**, dono da física, dos autos e de todas as interfaces externas.
Quem entra depois vira **observador** — supervisor, cliente ou instrutor —, com uma câmera livre em órbita
(ou a própria câmera do ROV) e o HUD completo. O movimento é replicado a 30 Hz; todo o resto viaja num
único struct `FROVNetState`, enviado só quando muda. No modo Demonstração (sem física), a cópia do
observador faz *dead reckoning* a partir do último estado recebido, em vez de teletransportar a cada pacote.

## Validação

Resultados da execução final dos testes (`-ROVSmokeTest` no host, observador num enlace ruim emulado):

| Verificação | Critério | Medido |
|---|---|---|
| Telemetria liga/desliga | nenhum pacote desligada, ~10 Hz depois | 0 pacotes / 19 pacotes em 2 s |
| Deriva com 1 nó de corrente | velocidade no fundo = velocidade da água ± 0,05 m/s | erro de 0,003 m/s |
| Auto rumo / profundidade / altitude | ±2° / ±0,2 m / ±0,2 m | 0,12° / 0,005 m / 0,006 m |
| Período do swell | 10 s ± 10% | 10,00 s e 9,94 s |
| Atenuação do swell com a profundidade | razão = e^(−kΔz) ± 20% | 0,330 contra 0,330 |
| Amplitude do swell perto da superfície | teoria ± 25% | 0,723 m contra 0,719 m |
| Sem deriva no swell | < 0,02 m/s | 0,001 / 0,014 m/s |
| Filtro de ondas no auto depth | desvio-padrão do heave < 10% | 0,9% |
| Rumo com corrente lateral | erro médio < 0,5° | 0,04° |
| Station keeping (1 nó de corrente lateral + swell de 2 m) | desvio médio < 0,3 m | 0,048 m |
| Suavidade no observador (200 ms, 5% de perda) | maior salto < 0,25 m | 0,017 m (simulador) / 0,12 m (demo) |
| Observador × host | erro RMS depois de alinhar | atraso de 200 ms, erro de 6 cm |

Os testes unitários (`ROVsim.PID`, `ROVsim.NMEA`, `ROVsim.Notch`) rodam sem renderização pelo framework
de Automation da Unreal.

## Como começar

**Requisitos:** Windows, Unreal Engine 5.8, Visual Studio com a carga de trabalho de jogos em C++, SDK do
.NET 8 (só para o painel web), Git LFS.

```bat
git clone https://github.com/victorbujnowski/ROVsim.git
cd ROVsim
git lfs pull

:: compilar (com o editor fechado)
"<UE>/Engine/Build/BatchFiles/Build.bat" ROVsimEditor Win64 Development -Project="%CD%\ROVsim.uproject"

:: jogar
"<UE>/Engine/Binaries/Win64/UnrealEditor.exe" ROVsim.uproject /Game/Maps/Underwater1 -game -windowed

:: console web (pergunta o IP do simulador; Enter = este PC) -> http://localhost:8080
Tools\ROVWebPanel\iniciar_painel.cmd
```

<details>
<summary><b>Controles</b></summary>

| Teclado | Gamepad (layout BlueROV2) | Ação |
|---|---|---|
| `W` `S` / `A` `D` | stick direito | Surge / sway |
| `E` `Q` / `←` `→` | stick esquerdo | Heave / yaw |
| Mouse, roda | D-pad, RB/LB | Orbitar a câmera ou pan-tilt, zoom |
| `C` · `M` · `L` | Y · Menu · X | Câmera · Simulador/Demo · luzes |
| `T` | View | Telemetria liga/desliga |
| `H` · `J` · `K` · `P` | L3 · R3 | Auto rumo · profundidade · altitude · station keeping |
| segurar `R` | segurar B | Reset |

Enquanto chegam comandos de pilotagem por UDP, a pilotagem local fica bloqueada (câmera e telemetria
continuam livres).
</details>

<details>
<summary><b>Testes e ferramentas</b></summary>

```bat
:: testes unitários (sem renderização, segundos)
UnrealEditor-Cmd.exe ROVsim.uproject -ExecCmds="Automation RunTests ROVsim" -TestExit="Automation Test Queue Empty" -unattended -nullrhi

:: smoke test (~8 min, imprime "SMOKE CHECK <nome>: PASSOU|FALHOU" e salva screenshots)
UnrealEditor.exe ROVsim.uproject /Game/Maps/Underwater1 -game -ROVSmokeTest

:: teste de rede do multiplayer numa máquina só
UnrealEditor.exe ROVsim.uproject "/Game/Maps/Underwater1?listen" -game -ROVSmokeTest -ROVNetTrace -ABSLOG=<pasta>\NetHost.log
UnrealEditor.exe ROVsim.uproject 127.0.0.1 -game -ROVObserverTest=90 -ROVNetTrace -PktIncomingLagMin=150 -PktIncomingLagMax=250 -PktIncomingLoss=5 -ABSLOG=<pasta>\NetClient.log
Tools\rov_net_compare.ps1 -HostLog <pasta>\NetHost.log -ObserverLog <pasta>\NetClient.log
```

Ferramentas PowerShell em `Tools/`: `rov_udp_client.ps1` (comandos de pilotagem), `rov_udp_monitor.ps1`
(telemetria e perda de pacotes), `rov_tcp_console.ps1` (console de comandos), `rov_nmea_monitor.ps1`
(taxas e checksums dos sensores), `rov_net_compare.ps1` (atraso e erro entre host e observador).
</details>

## Estrutura do projeto

```text
Source/ROVsim/
├── Public/
│   ├── ROVTypes.h                   enums, structs de telemetria/rede e unidades compartilhados
│   ├── ROVPawn.h                    o veículo
│   ├── ROVPid.h · ROVNotch.h        controlador PID · filtro notch (de ondas)
│   ├── ROVNmea.h                    montagem e checksum de frases NMEA
│   ├── ROV*Component.h              link UDP · comandos TCP · emulador de sensores
│   └── ROVHUD.h · ROVGameMode.h · ROVPlayerController.h
└── Private/
    ├── ROVPawn.cpp                  construção, modos, tick, câmeras, telemetria
    ├── ROVPawnPhysics.cpp           corrente, swell, forças do simulador, cinemática do demo
    ├── ROVPawnAutopilots.cpp        rumo, profundidade/altitude, station keeping, filtros de ondas
    ├── ROVPawnInput.cpp             Enhanced Input criado em C++
    ├── ROVPawnNetwork.cpp           replicação, suavização do observador, assinantes remotos
    ├── ROVSmokeTest.cpp             teste automático dentro do jogo
    └── Tests/                       testes unitários (PID, NMEA, notch)
Source/ROVsimTools/                  módulo de editor: commandlet que cria o asset Niagara da neve marinha
Tools/ROVWebPanel/                   console web: ponte em C# + painel (HTML/JS)
Tools/*.ps1                          ferramentas de teste de rede
.github/workflows/                   empacotamento e publicação do painel web
```

## Limitações conhecidas e próximos passos

- A saída serial (COM) está implementada, mas não testada: o driver de porta virtual com0com não carrega
  no Windows 11 com a verificação de assinatura de drivers. Um adaptador USB-serial real deve funcionar
  como está.
- O station keeping usa a posição exata do simulador como referência; um filtro de navegação com USBL +
  DVL seria o próximo passo realista.
- O multiplayer tem só observadores. Próximo: um papel de **instrutor** que injeta corrente, swell e falhas
  por RPCs no servidor, e suporte a um console de pilotagem físico.

## Créditos

- Modelo 3D "Doc Ricketts ROV" da **MBARI**, sob a licença [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)
  — [Sketchfab](https://sketchfab.com/3d-models/doc-ricketts-rov-def365ad47894a06b5f0fb2876795bf9).
  Especificações do veículo: [MBARI – ROV Doc Ricketts](https://www.mbari.org/technology/rov-doc-ricketts).
- Assets do ambiente (areia, rochas, tubulações industriais) do Fab / Quixel Megascans, sob as respectivas licenças do Fab.

<div align="center"><sub>Feito por <a href="https://github.com/victorbujnowski">Victor Bujnowski</a> como projeto de portfólio em simulação subaquática.</sub></div>
