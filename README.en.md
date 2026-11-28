<div align="center">

# ROVsim

**English** · [Português](README.md)

**A work-class ROV simulator in Unreal Engine 5 / C++ — real hydrodynamics, autopilots, NMEA sensors, a web surface console and multiplayer observers.**

![Unreal Engine](https://img.shields.io/badge/Unreal%20Engine-5.8-0E1128?logo=unrealengine)
![C++](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus)
![.NET](https://img.shields.io/badge/.NET-8-512BD4?logo=dotnet)
![Platform](https://img.shields.io/badge/platform-Windows-0078D6?logo=windows)
![Tests](https://img.shields.io/badge/smoke%20test-10%2F10%20checks-2EA44F)

![Station keeping against a cross current and swell](docs/images/hud-station-keeping.png)

<sub>Station keeping at 15 m against a 1 kn cross current and 2 m swell: heading, depth and position held, the sway thruster pushing against the current.</sub>

</div>

---

## Overview

ROVsim simulates MBARI's **Doc Ricketts**, a 4.7-tonne work-class ROV, using its published specifications
(mass, dimensions, thrust) to drive a **6-DOF hydrodynamic model**. It is built the way an offshore
training/operations simulator is: the vehicle can be flown from the keyboard or a gamepad, or from
outside through the same kind of interfaces a real ROV exposes — UDP pilot commands, a TCP command
protocol, a telemetry stream and **NMEA 0183 sensor outputs** over UDP, TCP and serial.

A topside **web console** shows everything a pilot or supervisor needs, can run on another computer, and
other players can join a session as **observers** over the network.

### Highlights

- **Physics from the datasheet** — buoyancy with a righting moment, per-axis Fossen drag on the
  water-relative velocity, added mass, thruster lag, weathervane effect.
- **Ocean environment** — current, and **swell** from linear (Airy) wave theory with Morison inertia
  forces: the vehicle rides the wave orbits and the motion decays with depth as e^(−kz).
- **Autopilots like commercial consoles** — heading, depth, altitude and **station keeping (DP)**,
  with a notch **wave filter** and gain scheduling so the thrusters fight the current, not each wave.
- **Real-vehicle interfaces** — UDP/TCP protocols with watchdog, framing and validation; five emulated
  instruments speaking NMEA (gyro, motion sensor, DVL, depth sensor, altimeter).
- **Web surface console** — ASP.NET Core bridge + WebSocket dashboard; one-click package published by
  **GitHub Actions** to use it on another PC.
- **Multiplayer** — server-authoritative listen server, observers with a free camera; smoothing verified
  under an emulated 200 ms / 5 % loss link.
- **Automated validation** — an in-game smoke test with 10 quantitative checks, unit tests, and a
  network test that measures delay and error between host and observer.

## Screenshots

| | |
|:---:|:---:|
| ![Seabed with the ROV lights](docs/images/seabed-lights.png) | ![Pilot camera with marine snow](docs/images/cockpit-marine-snow.png) |
| On the seabed: headlights, sensor outputs in the HUD | Pilot (cockpit) camera with Niagara marine snow |
| ![Multiplayer observer](docs/images/multiplayer-observer.png) | ![Web surface console](docs/images/web-panel.png) |
| Multiplayer observer with a free orbit camera | Web surface console: instruments, switches, NMEA sensors |

## Architecture

```mermaid
flowchart LR
    subgraph SIM["Simulator · Unreal Engine 5 (listen server)"]
        PAWN["AROVPawn<br/>physics · autopilots · input"]
        UDP["UdpLink<br/>UDP 5000 in · 5001 out"]
        TCP["TcpCommands<br/>TCP 5002"]
        SENS["SensorEmulator<br/>NMEA UDP · TCP · COM"]
        PAWN --- UDP & TCP & SENS
    end

    subgraph TOP["Topside PC (same or another computer)"]
        BRIDGE["ROVWebPanel bridge<br/>ASP.NET Core"]
        BROWSER["Browser dashboard"]
        BRIDGE <-- "WebSocket 10 Hz" --> BROWSER
    end

    OBS["Observer clients<br/>(Unreal replication)"]
    EXT["External tools<br/>PowerShell · any UDP/TCP client"]

    UDP -- "telemetry JSON" --> BRIDGE
    SENS -- "NMEA 0183" --> BRIDGE
    BRIDGE -- "commands · TELEMETRY SUBSCRIBE" --> TCP
    EXT -- "pilot commands" --> UDP
    SIM -- "movement + FROVNetState" --> OBS
```

The simulator never talks to the dashboard directly: the bridge uses **only the simulator's network
interfaces**, exactly as a real topside console talks to a vehicle.

## Simulation model

| Model | Implementation |
|---|---|
| Mass, hull | 4,763 kg; collision box 3.66 × 1.83 × 2.13 m (MBARI specs) |
| Buoyancy | Archimedes, ρ = 1025 kg/m³, V = 4.66 m³ → ~13 kg net positive; center of buoyancy 20 cm above CG → righting moment |
| Drag | Per-axis linear + quadratic (diagonal Fossen model) on the **water-relative** velocity; projected areas 3.9 / 7.8 / 6.7 m² |
| Added mass | 0.4 / 0.7 / 0.9 of the mass (surge / sway / heave), 0.5 for inertia |
| Thrusters | Surge 650 kgf, heave 550 kgf; 0.25 s first-order lag; no thrust out of the water |
| Current | Speed and direction it flows *toward*; lateral force acts 30 cm aft of the CG, so a cross current yaws the bow into it |
| Swell | Linear deep-water waves (λ = gT²/2π): orbital velocity a·ω·e^(−kz) in the drag, Morison inertia (Froude-Krylov + added mass) with convective acceleration, surface elevation in the submerged fraction, λ/7 breaking limit, 2-period ramp-up |

Resulting performance matches a real work-class ROV: surge ≈ 1.6 m/s (3.2 kn), heave ≈ 1.2 m/s,
yaw ≈ 29 °/s. A **Demo mode** swaps the physics for arcade kinematics with swept collision.

## Autopilots and wave filtering

- **Auto heading** — PID on the shortest-path heading error; the integral cancels the weathervane torque
  when the vehicle is held against a cross current.
- **Auto depth / altitude** — PID on the heave axis (altitude from a downward altimeter ray).
- **Station keeping (DP)** — one PID per world axis (North, East); the integral learns the current force,
  and the requested force is rotated into the hull frame and split between surge and sway.
- **Wave filter** — a 2nd-order notch at the swell frequency removes wave motion from position, depth and
  velocity. The depth loop switches to slower gains with swell (gain scheduling): a notch near the loop
  bandwidth produced a ±1.8 m limit cycle during development.
- **Pilot-friendly behaviour** — as in commercial consoles, pilot input moves the target; on release the
  autopilot brakes and latches the target where the vehicle stops (*adjusting → braking → holding*).

## Interfaces

| Port | Protocol | Direction | Content |
|---|---|---|---|
| 5000 | UDP · JSON | in | Pilot commands (`surge`, `sway`, `heave`, `yaw`, sequence number) with a 0.5 s failsafe watchdog |
| 5001 | UDP · JSON | out | Telemetry at 10 Hz — navigation, velocities, thrust, environment, autopilot phases (on/off) |
| 5002 | TCP · text | in/out | Command protocol with `OK`/`ERR` replies |
| 10001–10004 | UDP · NMEA | out | Gyro `$HEHDT` 10 Hz, motion `$PRDID` 20 Hz, depth `$PRSMD` 2 Hz, altimeter `$SDDPT` 5 Hz |
| 10010 | TCP · NMEA | out | DVL `$VDVBW` 5 Hz (water and ground speed) |
| COM20 | Serial · NMEA | out | Depth and altimeter as classic serial instruments (9600 8N1); UDP fallback while the port is absent |

```text
> SWELL 2 10 270
OK SWELL 2.00 10.0 270  (comprimento 156 m)
> AUTO POS -45.5 46
OK AUTO POS -45.5 46.0
> CURRENT 1,5 0
ERR use CURRENT <nos> <direcao_graus>  (ex.: CURRENT 1.5 90)
```

Commands: `PING`, `STATUS`, `RESET`, `MODE SIM|DEMO`, `LIGHTS ON|OFF`, `CAMERA EXT|COCKPIT`,
`CURRENT <kn> <toward°>`, `SWELL <m> <s> <from°>`, `AUTO HEADING|DEPTH|ALT ON|OFF|<value>`,
`AUTO POS ON|OFF|<north> <east>`, `AUTO OFF`, `TELEMETRY ON|OFF|SUBSCRIBE|UNSUBSCRIBE`.
Inputs are validated and replies report the values actually applied (e.g. a swell height clipped by the
breaking limit).

## Web surface console

`Tools/ROVWebPanel` is a dependency-free ASP.NET Core bridge that turns the UDP/TCP/NMEA streams into a
10 Hz WebSocket dashboard: compass with autopilot target, artificial horizon, velocities and thrust,
autopilot phases, environment, 60 s charts, live NMEA decoding with rate and checksum statistics, on/off
switches that always reflect the simulator state, and a console for the TCP protocol.

**On another computer**, either open `http://<simulator IP>:8080`, or download
`ROVWebPanel-win-x64.zip` from the **[Releases](../../releases)** page (self-contained, no .NET needed),
run `iniciar_painel.cmd` and type the simulator's IP. The bridge sends `TELEMETRY SUBSCRIBE`, and the
simulator streams telemetry and sensors to that computer until the connection closes. The package is built
by [GitHub Actions](.github/workflows/web-panel-release.yml) for every `painel-v*` tag.

## Multiplayer

The pilot's machine is a **listen server** that owns the physics, autopilots and every external
interface. Players who join become **observers** — supervisor, client or instructor — with a free orbit
camera (or the ROV's own camera) and the full HUD. Movement is replicated at 30 Hz; everything else
travels in a single `FROVNetState` struct sent only when it changes. In Demo mode (no physics) the
observer copy dead-reckons from the last received state instead of teleporting on every packet.

## Validation

Results of the final test run (`-ROVSmokeTest` on the host, observer over an emulated bad link):

| Check | Criterion | Measured |
|---|---|---|
| Telemetry on/off | no packets while off, ~10 Hz after | 0 packets / 19 packets in 2 s |
| Drift with 1 kn current | ground speed = water speed ± 0.05 m/s | error 0.003 m/s |
| Auto heading / depth / altitude | ±2° / ±0.2 m / ±0.2 m | 0.12° / 0.005 m / 0.006 m |
| Swell period | 10 s ± 10 % | 10.00 s and 9.94 s |
| Swell decay with depth | ratio = e^(−kΔz) ± 20 % | 0.330 vs 0.330 |
| Swell amplitude near the surface | theory ± 25 % | 0.723 m vs 0.719 m |
| No drift in swell | < 0.02 m/s | 0.001 / 0.014 m/s |
| Wave filter on auto depth | heave std < 10 % | 0.9 % |
| Heading in a cross current | mean error < 0.5° | 0.04° |
| Station keeping (1 kn cross current + 2 m swell) | mean offset < 0.3 m | 0.048 m |
| Observer smoothness (200 ms, 5 % loss) | largest jump < 0.25 m | 0.017 m (sim) / 0.12 m (demo) |
| Observer vs host | RMS error after aligning | delay 200 ms, error 6 cm |

Unit tests (`ROVsim.PID`, `ROVsim.NMEA`, `ROVsim.Notch`) run headless through the Automation framework.

## Getting started

**Requirements:** Windows, Unreal Engine 5.8, Visual Studio with the C++ game workload, .NET 8 SDK (web
panel only), Git LFS.

```bat
git clone https://github.com/victorbujnowski/ROVsim.git
cd ROVsim
git lfs pull

:: build (editor closed)
"<UE>/Engine/Build/BatchFiles/Build.bat" ROVsimEditor Win64 Development -Project="%CD%\ROVsim.uproject"

:: play
"<UE>/Engine/Binaries/Win64/UnrealEditor.exe" ROVsim.uproject /Game/Maps/Underwater1 -game -windowed

:: web console (asks for the simulator IP; Enter = this PC) -> http://localhost:8080
Tools\ROVWebPanel\iniciar_painel.cmd
```

<details>
<summary><b>Controls</b></summary>

| Keyboard | Gamepad (BlueROV2 layout) | Action |
|---|---|---|
| `W` `S` / `A` `D` | right stick | Surge / sway |
| `E` `Q` / `←` `→` | left stick | Heave / yaw |
| Mouse, wheel | D-pad, RB/LB | Camera orbit or pan-tilt, zoom |
| `C` · `M` · `L` | Y · Menu · X | Camera · Simulator/Demo · lights |
| `T` | View | Telemetry on/off |
| `H` · `J` · `K` · `P` | L3 · R3 | Auto heading · depth · altitude · station keeping |
| hold `R` | hold B | Reset |

While UDP pilot commands arrive, local piloting is blocked (camera and telemetry stay free).
</details>

<details>
<summary><b>Tests and tools</b></summary>

```bat
:: unit tests (headless, seconds)
UnrealEditor-Cmd.exe ROVsim.uproject -ExecCmds="Automation RunTests ROVsim" -TestExit="Automation Test Queue Empty" -unattended -nullrhi

:: smoke test (~8 min, prints "SMOKE CHECK <name>: PASSOU|FALHOU", saves screenshots)
UnrealEditor.exe ROVsim.uproject /Game/Maps/Underwater1 -game -ROVSmokeTest

:: multiplayer network test on one machine
UnrealEditor.exe ROVsim.uproject "/Game/Maps/Underwater1?listen" -game -ROVSmokeTest -ROVNetTrace -ABSLOG=<dir>\NetHost.log
UnrealEditor.exe ROVsim.uproject 127.0.0.1 -game -ROVObserverTest=90 -ROVNetTrace -PktIncomingLagMin=150 -PktIncomingLagMax=250 -PktIncomingLoss=5 -ABSLOG=<dir>\NetClient.log
Tools\rov_net_compare.ps1 -HostLog <dir>\NetHost.log -ObserverLog <dir>\NetClient.log
```

PowerShell tools in `Tools/`: `rov_udp_client.ps1` (pilot commands), `rov_udp_monitor.ps1` (telemetry and
packet loss), `rov_tcp_console.ps1` (command console), `rov_nmea_monitor.ps1` (sensor rates and checksums),
`rov_net_compare.ps1` (host vs observer delay and error).
</details>

## Project structure

```text
Source/ROVsim/
├── Public/
│   ├── ROVTypes.h                   shared enums, telemetry/network structs, units
│   ├── ROVPawn.h                    the vehicle
│   ├── ROVPid.h · ROVNotch.h        PID controller · notch (wave) filter
│   ├── ROVNmea.h                    NMEA builder and checksum
│   ├── ROV*Component.h              UDP link · TCP commands · sensor emulator
│   └── ROVHUD.h · ROVGameMode.h · ROVPlayerController.h
└── Private/
    ├── ROVPawn.cpp                  construction, modes, tick, cameras, telemetry
    ├── ROVPawnPhysics.cpp           current, swell, simulator forces, demo kinematics
    ├── ROVPawnAutopilots.cpp        heading, depth/altitude, station keeping, wave filters
    ├── ROVPawnInput.cpp             Enhanced Input built in C++
    ├── ROVPawnNetwork.cpp           replication, observer smoothing, remote subscribers
    ├── ROVSmokeTest.cpp             automated in-game test
    └── Tests/                       unit tests (PID, NMEA, notch)
Source/ROVsimTools/                  editor module: commandlet that builds the marine snow Niagara asset
Tools/ROVWebPanel/                   web console: C# bridge + dashboard (HTML/JS)
Tools/*.ps1                          network test tools
.github/workflows/                   web panel packaging and release
```

## Known limitations and roadmap

- The serial (COM) output is implemented but untested: the com0com virtual-port driver does not load on
  Windows 11 with driver signature enforcement. A real USB-serial adapter should work as is.
- Station keeping uses the simulator's ground truth as position reference; a USBL + DVL navigation filter
  would be the realistic next step.
- Multiplayer has observers only. Next: an **instructor** role that injects current, swell and failures
  through server RPCs, and support for a physical pilot console.

## Credits

- "Doc Ricketts ROV" 3D model by **MBARI**, licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)
  — [Sketchfab](https://sketchfab.com/3d-models/doc-ricketts-rov-def365ad47894a06b5f0fb2876795bf9).
  Vehicle specifications: [MBARI – ROV Doc Ricketts](https://www.mbari.org/technology/rov-doc-ricketts).
- Environment assets (sand, rocks, industrial pipes) from Fab / Quixel Megascans, under their Fab licenses.

<div align="center"><sub>Built by <a href="https://github.com/victorbujnowski">Victor Bujnowski</a> as a portfolio project in underwater simulation.</sub></div>
