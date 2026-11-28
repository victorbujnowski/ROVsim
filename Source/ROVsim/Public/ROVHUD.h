#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "ROVHUD.generated.h"

class AROVPawn;
struct FROVTelemetry;

/**
 * HUD de telemetria do ROV, organizado em seções como o console de um piloto:
 *
 *   barra de estado   modo, câmera, luzes, telemetria, quem está no controle
 *   NAVEGAÇÃO         profundidade, altitude, rumo, pitch, roll
 *   VELOCIDADE        avanço, lateral, vertical, giro (em relação ao fundo)
 *   PROPULSORES       barras com o empuxo de cada eixo
 *   PILOTO AUTOMÁTICO fase, alvo e desvio de cada auto
 *   AMBIENTE          corrente, swell, parte submersa, massa
 *   SENSORES          saída NMEA de cada sensor emulado
 *
 * Cada linha tem nome, valor com unidade e uma explicação curta do que o número significa.
 */
UCLASS()
class ROVSIM_API AROVHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;

private:
	/** Uma linha de uma seção: "Profundidade | 37.7 m | abaixo da superfície" */
	struct FHudRow
	{
		FString Label;
		FString Value;
		FString Hint;
		FLinearColor ValueColor = FLinearColor::White;
	};

	/** Uma barra de propulsor: nome e valor de -100 a +100 (%) */
	struct FHudBar
	{
		FString Label;
		float Percent = 0.f;
	};

	/** O que todas as seções precisam saber neste frame */
	struct FHudFrame
	{
		const AROVPawn* ROV = nullptr;
		bool bSim = true;        // modo simulador (senão demonstração)
		bool bCockpit = false;   // câmera de cockpit ativa
		bool bObserver = false;  // este jogador só observa (multiplayer)
		FLinearColor Accent;     // cor do modo: ciano no simulador, âmbar no demo
	};

	// --- Seções (cada uma devolve a altura que ocupou) ---
	float DrawStatus(const FHudFrame& Frame);
	float DrawNavigation(const FHudFrame& Frame, float Y);
	float DrawVelocity(const FHudFrame& Frame, float Y);
	float DrawThrusters(const FHudFrame& Frame, float Y);
	float DrawAutopilots(const FHudFrame& Frame, float Y);
	float DrawEnvironment(const FHudFrame& Frame, float Y);
	float DrawSensors(const FHudFrame& Frame, float Y);
	void DrawHelp(const FHudFrame& Frame);
	void DrawCockpitReticle();

	// --- Blocos de desenho ---
	/** Desenha uma seção com título e linhas alinhadas em colunas. Devolve a altura usada. */
	float DrawSection(const FString& Title, const TArray<FHudRow>& Rows, float X, float Y, bool bAlignRight, const FLinearColor& Accent, float MinWidth = 0.f);

	/** Desenha barras centradas no zero (esquerda = negativo, direita = positivo). Devolve a altura usada. */
	float DrawBars(const FString& Title, const FString& Subtitle, const TArray<FHudBar>& Bars, float RightEdge, float Y, const FLinearColor& Accent);

	/** Barra de estado do topo: pares "NOME valor". Devolve a altura usada. */
	float DrawStatusBar(const TArray<TPair<FString, FString>>& Items, float X, float Y, const FLinearColor& Accent);

	/** Painel simples de texto (ajuda de controles) */
	void DrawPanel(const TArray<FString>& Lines, float X, float Y, const FLinearColor& TextColor);
};
