#pragma once

#include "CoreMinimal.h"

class AROVPawn;
class UWorld;

/**
 * Smoke test automático do simulador. Ligado com "-ROVSmokeTest" na linha de comando.
 *
 * Pilota o ROV sozinho por um roteiro (~8 min): os dois modos, as duas câmeras, colisão com o fundo,
 * estabilidade, telemetria liga/desliga, corrente, pilotos automáticos, swell e station keeping.
 * Registra a telemetria no log (LogROV), faz verificações "SMOKE CHECK ...: PASSOU/FALHOU",
 * tira screenshots em Saved/Screenshots/.../SmokeTest e fecha o jogo no fim.
 */
class FROVSmokeTest
{
public:
	explicit FROVSmokeTest(UWorld* InWorld);

	/** Chamado a cada frame pelo GameMode */
	void Tick();

private:
	/** Um passo do roteiro: roda uma vez quando o tempo dele chega */
	struct FStep
	{
		float Time;
		TFunction<void(AROVPawn&)> Action;
	};

	/** Resultado da análise de uma oscilação vertical (swell) */
	struct FOscillation
	{
		float PeriodS = 0.f;     // média do tempo entre cruzamentos do zero (subindo)
		float AmplitudeM = 0.f;  // amplitude da senoide ajustada (sem a deriva)
		float MeanDepthM = 0.f;
		float DriftMs = 0.f;     // inclinação da reta ajustada (m/s, + = afundando)
		int32 Crossings = 0;
	};

	void BuildScript();
	AROVPawn* FindROV() const;
	float Elapsed() const;
	void LogTelemetry(const TCHAR* Label) const;
	void TakeScreenshot(const FString& Name) const;
	static void Check(const TCHAR* Name, bool bPassed, const FString& Details);
	static FOscillation AnalyzeOscillation(const TArray<FVector2D>& Samples, double OmegaRadS);

	// Verificações com várias amostras
	void CheckSwell(AROVPawn& ROV, const FOscillation& Near) const;
	void CheckStationKeeping(AROVPawn& ROV) const;

	TWeakObjectPtr<UWorld> World;
	TArray<FStep> Script;
	int32 NextStep = 0;
	float StartTime = 0.f;
	float NextLogTime = 0.f;

	// Telemetria liga/desliga: pacotes enviados em cada fase
	uint32 TelemetryPacketsBefore = 0;
	uint32 TelemetryPacketsWhileOff = 0;

	// Swell: amostras (tempo, profundidade) gravadas a cada frame enquanto bSwellSampling está ligado
	bool bSwellSampling = false;
	TArray<FVector2D> SwellSamples;
	FOscillation SwellDeep;

	// Station keeping: desvio do alvo (m, N/L), empuxo de surge/sway (%) e (heave %, erro de rumo °)
	bool bHoldSampling = false;
	TArray<FVector2D> HoldOffsets;
	TArray<FVector2D> HoldThrust;
	TArray<FVector2D> HoldVertical;
};
