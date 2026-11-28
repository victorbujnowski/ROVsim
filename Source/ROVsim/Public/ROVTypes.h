#pragma once

// =============================================================================
// Tipos e constantes compartilhados por todo o simulador.
//
// Ficam aqui (e não no ROVPawn.h) para que HUD, rede, sensores e testes possam usá-los
// sem depender da classe inteira do ROV.
// =============================================================================

#include "CoreMinimal.h"
#include "ROVTypes.generated.h"

// Categoria de log própria: filtrar por "LogROV" no Output Log
ROVSIM_API DECLARE_LOG_CATEGORY_EXTERN(LogROV, Log, All);

/** Conversões de unidade. A Unreal trabalha em centímetros; a física do ROV é escrita em SI. */
namespace ROVUnits
{
	constexpr float CmPerM = 100.f;
	constexpr float MsPerKnot = 0.514444f;              // 1 nó = 1 milha náutica por hora
	constexpr float KnotsPerMs = 1.f / MsPerKnot;
	constexpr float NewtonToUnreal = 100.f;             // N   -> kg·cm/s²
	constexpr float NewtonMeterToUnreal = 10000.f;      // N·m -> kg·cm²/s²
}

/** Como o ROV é controlado */
UENUM(BlueprintType)
enum class EROVControlMode : uint8
{
	// Física completa: massa, empuxo, arrasto, massa adicional, atraso dos propulsores (ficha MBARI)
	Simulator UMETA(DisplayName = "Simulador"),
	// Controle arcade: sem física, velocidade direta, ROV sempre nivelado
	Demo UMETA(DisplayName = "Demonstracao")
};

/** Qual câmera está ativa */
UENUM(BlueprintType)
enum class EROVCameraMode : uint8
{
	External UMETA(DisplayName = "Externa (Spring Arm)"),
	Cockpit UMETA(DisplayName = "Cockpit (1a pessoa)")
};

/**
 * Fase de um piloto automático, do ponto de vista do piloto:
 *   AJUSTANDO  o piloto está mexendo no comando: ele manda e o alvo acompanha
 *   FREANDO    o piloto soltou: o auto só freia o movimento
 *   SEGURANDO  o movimento parou: o alvo ficou gravado e o PID o mantém
 */
UENUM(BlueprintType)
enum class EROVAutoPhase : uint8
{
	Off UMETA(DisplayName = "Desligado"),
	Adjusting UMETA(DisplayName = "Ajustando"),
	Braking UMETA(DisplayName = "Freando"),
	Holding UMETA(DisplayName = "Segurando"),
	NoBottom UMETA(DisplayName = "Sem fundo") // auto altitude sem fundo no alcance do altímetro
};

/** Piloto automático vertical: profundidade OU altitude (os dois usam o heave, então são exclusivos) */
UENUM(BlueprintType)
enum class EROVVerticalAuto : uint8
{
	Off UMETA(DisplayName = "Desligado"),
	Depth UMETA(DisplayName = "Profundidade"),
	Altitude UMETA(DisplayName = "Altitude")
};

/** Telemetria calculada a cada frame (lida pelo HUD, pela rede e pelo smoke test) */
USTRUCT(BlueprintType)
struct FROVTelemetry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "ROV") float DepthM = 0.f;          // m abaixo da superfície
	UPROPERTY(BlueprintReadOnly, Category = "ROV") float AltitudeM = -1.f;      // m até o fundo (-1 = fora do alcance)
	UPROPERTY(BlueprintReadOnly, Category = "ROV") float HeadingDeg = 0.f;      // 0..360 (+X = Norte, +Y = Leste)
	UPROPERTY(BlueprintReadOnly, Category = "ROV") float PitchDeg = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "ROV") float RollDeg = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "ROV") FVector LocalVelocityMs = FVector::ZeroVector; // X surge, Y sway, Z heave
	UPROPERTY(BlueprintReadOnly, Category = "ROV") float YawRateDegS = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "ROV") float SubmergedFraction = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "ROV") FVector ThrustPercent = FVector::ZeroVector;   // -100..100 por eixo
	UPROPERTY(BlueprintReadOnly, Category = "ROV") float YawThrustPercent = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "ROV") float MassKg = 0.f;
};

/**
 * Estado do ROV que o SERVIDOR manda para os observadores (multiplayer).
 *
 * A física, os autos e os sensores só rodam no servidor. A posição e a rotação já são replicadas pela
 * Unreal ("replicate movement"); aqui vai o resto que o HUD do observador precisa. Num struct só:
 * a Unreal compara com o último enviado e manda pela rede apenas os campos que mudaram.
 */
USTRUCT()
struct FROVNetState
{
	GENERATED_BODY()

	UPROPERTY() FROVTelemetry Telemetry;
	UPROPERTY() EROVControlMode ControlMode = EROVControlMode::Simulator;

	// Ambiente
	UPROPERTY() float CurrentSpeedKnots = 0.f;
	UPROPERTY() float CurrentTowardDeg = 0.f;
	UPROPERTY() float SwellHeightM = 0.f;
	UPROPERTY() float SwellPeriodS = 10.f;
	UPROPERTY() float SwellFromDeg = 0.f;

	// Pilotos automáticos: ligado, alvo e fase de cada um
	UPROPERTY() bool bAutoHeading = false;
	UPROPERTY() float TargetHeadingDeg = 0.f;
	UPROPERTY() EROVVerticalAuto VerticalAuto = EROVVerticalAuto::Off;
	UPROPERTY() float TargetDepthM = 0.f;
	UPROPERTY() float TargetAltitudeM = 0.f;
	UPROPERTY() bool bPositionHold = false;
	UPROPERTY() FVector2D TargetPositionM = FVector2D::ZeroVector;
	UPROPERTY() EROVAutoPhase HeadingPhase = EROVAutoPhase::Off;
	UPROPERTY() EROVAutoPhase VerticalPhase = EROVAutoPhase::Off;
	UPROPERTY() EROVAutoPhase PositionPhase = EROVAutoPhase::Off;
};
