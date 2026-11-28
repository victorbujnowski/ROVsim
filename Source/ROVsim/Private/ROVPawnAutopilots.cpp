// =============================================================================
// AROVPawn: pilotos automáticos.
//
//   Auto rumo                 PID no yaw
//   Auto profundidade/altitude PID no heave (exclusivos: os dois usam o mesmo eixo)
//   Station keeping           PID por eixo do mundo (Norte, Leste) em surge e sway
//
// Todos seguem a mesma ideia dos consoles comerciais ("o piloto move o alvo"):
//   AJUSTANDO  o piloto mexe no comando: ele manda;
//   FREANDO    soltou: o auto só freia (erro zero, só o termo D) e o alvo acompanha a posição;
//   SEGURANDO  parou: o alvo fica gravado e o PID o mantém.
// Sem a fase "freando", o alvo seria o ponto em que o piloto soltou, e a inércia levaria o ROV além
// dele para depois voltar.
// =============================================================================

#include "ROVPawn.h"

#include "Components/BoxComponent.h"

// =============================================================================
// Ordem e ferramentas comuns
// =============================================================================

void AROVPawn::UpdateAutopilots(float DeltaTime)
{
	UpdateAutoHeading(DeltaTime);
	UpdateAutoVertical(DeltaTime);   // começa copiando o comando do piloto; mexe só no heave
	UpdateAutoPosition(DeltaTime);   // depois dele: mexe só em surge e sway
}

double AROVPawn::GetWaveFilterOmega() const
{
	// A frequência do notch vem do swell configurado; num DP real ela é estimada do próprio
	// movimento medido (o pico do espectro das ondas). Sem swell: 0 = filtro desligado.
	return IsSwellOn() ? 2.0 * PI / SwellPeriodS : 0.0;
}

void AROVPawn::ResetWaveFilters()
{
	for (FROVNotchFilter* Filter : { &WaveFilterPosN, &WaveFilterPosE, &WaveFilterVelN, &WaveFilterVelE,
		&WaveFilterDepth, &WaveFilterAltitude, &WaveFilterVerticalSpeed })
	{
		Filter->Reset();
	}
}

// =============================================================================
// Auto rumo
// =============================================================================

void AROVPawn::SetAutoHeading(bool bEnable)
{
	bAutoHeading = bEnable;
	TargetHeadingDeg = FRotator::ClampAxis(GetActorRotation().Yaw);
	bHeadingSettling = bEnable; // se estiver girando, primeiro freia e segura onde parar
	HeadingPid.Reset();
	UE_LOG(LogROV, Display, TEXT("Auto heading %s (alvo %.1f graus)"),
		bEnable ? TEXT("LIGADO") : TEXT("DESLIGADO"), TargetHeadingDeg);
}

void AROVPawn::SetTargetHeading(float HeadingDeg)
{
	bAutoHeading = true;
	TargetHeadingDeg = FRotator::ClampAxis(HeadingDeg);
	bHeadingSettling = false; // alvo explícito: vai direto para ele
	HeadingPid.Reset();
	UE_LOG(LogROV, Display, TEXT("Auto heading LIGADO (alvo %.1f graus)"), TargetHeadingDeg);
}

void AROVPawn::UpdateAutoHeading(float DeltaTime)
{
	// Sem auto: o yaw vem direto do piloto
	YawCommand = PilotYaw;
	if (!bAutoHeading)
	{
		return;
	}

	const float CurrentHeading = GetActorRotation().Yaw;

	// Piloto mexendo no yaw: ele manda. Quando soltar, o auto primeiro freia o giro.
	if (FMath::Abs(PilotYaw) > 0.05f)
	{
		bHeadingSettling = true;
		HeadingPid.Reset();
		return;
	}

	// Freando: só o termo D age; grava o rumo quando o giro quase parar
	if (bHeadingSettling)
	{
		TargetHeadingDeg = FRotator::ClampAxis(CurrentHeading);
		if (FMath::Abs(Telemetry.YawRateDegS) > 1.f) // graus/s
		{
			YawCommand = HeadingPid.Update(0.f, Telemetry.YawRateDegS, DeltaTime);
			return;
		}
		bHeadingSettling = false;
		HeadingPid.Reset();
	}

	// Erro pelo caminho mais curto: de 350° para 10° são +20°, e não -340°
	const float ErrorDeg = FMath::FindDeltaAngleDegrees(CurrentHeading, TargetHeadingDeg);
	YawCommand = HeadingPid.Update(ErrorDeg, Telemetry.YawRateDegS, DeltaTime);
}

EROVAutoPhase AROVPawn::GetHeadingPhase() const
{
	if (IsObserverCopy())
	{
		return NetState.HeadingPhase; // a fase depende do comando do piloto, que só existe no servidor
	}
	if (!bAutoHeading)
	{
		return EROVAutoPhase::Off;
	}
	if (FMath::Abs(PilotYaw) > 0.05f)
	{
		return EROVAutoPhase::Adjusting;
	}
	return bHeadingSettling ? EROVAutoPhase::Braking : EROVAutoPhase::Holding;
}

// =============================================================================
// Auto profundidade / altitude
// =============================================================================

void AROVPawn::SetAutoDepth(bool bEnable)
{
	VerticalAuto = bEnable ? EROVVerticalAuto::Depth : EROVVerticalAuto::Off;
	TargetDepthM = Telemetry.DepthM;
	bVerticalSettling = bEnable; // se estiver subindo/descendo, primeiro freia e segura onde parar
	DepthPid.Reset();
	UE_LOG(LogROV, Display, TEXT("Auto depth %s (alvo %.1f m)"), bEnable ? TEXT("LIGADO") : TEXT("DESLIGADO"), TargetDepthM);
}

void AROVPawn::SetTargetDepth(float DepthM)
{
	VerticalAuto = EROVVerticalAuto::Depth;
	TargetDepthM = FMath::Max(0.f, DepthM);
	bVerticalSettling = false; // alvo explícito: vai direto para ele
	DepthPid.Reset();
	UE_LOG(LogROV, Display, TEXT("Auto depth LIGADO (alvo %.1f m)"), TargetDepthM);
}

void AROVPawn::SetAutoAltitude(bool bEnable)
{
	if (bEnable && Telemetry.AltitudeM < 0.f)
	{
		UE_LOG(LogROV, Warning, TEXT("Auto altitude: fundo fora do alcance do altímetro"));
		return;
	}
	VerticalAuto = bEnable ? EROVVerticalAuto::Altitude : EROVVerticalAuto::Off;
	TargetAltitudeM = Telemetry.AltitudeM;
	bVerticalSettling = bEnable;
	DepthPid.Reset();
	UE_LOG(LogROV, Display, TEXT("Auto altitude %s (alvo %.1f m)"), bEnable ? TEXT("LIGADO") : TEXT("DESLIGADO"), TargetAltitudeM);
}

void AROVPawn::SetTargetAltitude(float AltitudeM)
{
	VerticalAuto = EROVVerticalAuto::Altitude;
	TargetAltitudeM = FMath::Max(0.5f, AltitudeM); // nunca mirar encostado no fundo
	bVerticalSettling = false;
	DepthPid.Reset();
	UE_LOG(LogROV, Display, TEXT("Auto altitude LIGADO (alvo %.1f m)"), TargetAltitudeM);
}

void AROVPawn::UpdateAutoVertical(float DeltaTime)
{
	// Sem auto: o comando vem direto do piloto
	TranslationCommand = PilotTranslation;

	// Filtro de ondas: o swell sobe e desce o ROV a cada período. O auto vertical deve segurar a
	// profundidade MÉDIA e deixar o ROV acompanhar a órbita da água; sem o filtro, o heave inverte a
	// cada meia onda (gasta propulsor e nem consegue cancelar a onda).
	// Roda sempre, mesmo com o auto desligado, para o filtro já estar "aquecido" quando ligar.
	const double WaveOmega = GetWaveFilterOmega();
	const float RawVerticalSpeedMs = Hull->IsSimulatingPhysics()
		? Hull->GetPhysicsLinearVelocity().Z / ROVUnits::CmPerM
		: DemoVelocityMs.Z;
	const float FilteredDepthM = WaveFilterDepth.Process(Telemetry.DepthM, WaveOmega, DeltaTime);
	const float VerticalSpeedMs = WaveFilterVerticalSpeed.Process(RawVerticalSpeedMs, WaveOmega, DeltaTime); // + = subindo
	float FilteredAltitudeM = Telemetry.AltitudeM;
	if (Telemetry.AltitudeM >= 0.f)
	{
		FilteredAltitudeM = WaveFilterAltitude.Process(Telemetry.AltitudeM, WaveOmega, DeltaTime);
	}
	else
	{
		WaveFilterAltitude.Reset(); // sem fundo no alcance: recomeça quando o altímetro voltar
	}

	// Ganhos por situação ("gain scheduling"). O notch tira ganho e atrasa o sinal perto da frequência
	// da onda; se o controle tentar responder nessa faixa, o laço fica instável (testado: ciclo de
	// ±1,8 m a cada ~14 s). Regra de DP: com filtro de ondas, a banda do controle fica bem ABAIXO da
	// onda. Sem swell: ωn ≈ √(0,8·0,6) ≈ 0,69 rad/s (rápido). Com swell: ωn ≈ √(0,2·0,6) ≈ 0,35 rad/s,
	// metade da onda de 10 s (0,63 rad/s); 0,6 m/s² é a aceleração vertical por unidade de comando.
	const bool bWaveGains = WaveOmega > 0.0;
	DepthPid.Kp = bWaveGains ? 0.2f : 0.8f;
	DepthPid.Ki = bWaveGains ? 0.02f : 0.08f;
	DepthPid.Kd = bWaveGains ? 1.0f : 1.5f;

	if (VerticalAuto == EROVVerticalAuto::Off)
	{
		return;
	}

	const bool bDepth = (VerticalAuto == EROVVerticalAuto::Depth);

	// Altímetro sem fundo no alcance: não há o que seguir, o piloto continua no controle
	if (!bDepth && Telemetry.AltitudeM < 0.f)
	{
		return;
	}

	// Piloto mexendo no heave: ele manda
	if (FMath::Abs(PilotTranslation.Z) > 0.05f)
	{
		bVerticalSettling = true;
		DepthPid.Reset();
		return;
	}

	// Daqui para baixo, tudo usa a medida FILTRADA (profundidade, altitude e velocidade sem o vaivém da onda)
	if (bVerticalSettling)
	{
		TargetDepthM = FilteredDepthM;
		TargetAltitudeM = FilteredAltitudeM;
		if (FMath::Abs(VerticalSpeedMs) > 0.05f) // m/s
		{
			TranslationCommand.Z = DepthPid.Update(0.f, VerticalSpeedMs, DeltaTime);
			return;
		}
		bVerticalSettling = false;
		DepthPid.Reset();
	}

	// Erro "para cima": quanto o ROV precisa subir (positivo) ou descer (negativo).
	// A profundidade cresce para baixo, por isso o sinal é invertido em relação à altitude.
	const float ErrorUpM = bDepth
		? FilteredDepthM - TargetDepthM
		: TargetAltitudeM - FilteredAltitudeM;

	TranslationCommand.Z = DepthPid.Update(ErrorUpM, VerticalSpeedMs, DeltaTime);
}

EROVAutoPhase AROVPawn::GetVerticalPhase() const
{
	if (IsObserverCopy())
	{
		return NetState.VerticalPhase;
	}
	if (VerticalAuto == EROVVerticalAuto::Off)
	{
		return EROVAutoPhase::Off;
	}
	if (VerticalAuto == EROVVerticalAuto::Altitude && Telemetry.AltitudeM < 0.f)
	{
		return EROVAutoPhase::NoBottom;
	}
	if (FMath::Abs(PilotTranslation.Z) > 0.05f)
	{
		return EROVAutoPhase::Adjusting;
	}
	return bVerticalSettling ? EROVAutoPhase::Braking : EROVAutoPhase::Holding;
}

// =============================================================================
// Station keeping (manter posição)
//
//   1) ONDE ESTOU: aqui é a posição real do simulador. Num ROV de verdade viria do USBL (posição
//      acústica medida pelo navio) somado ao DVL (velocidade sobre o fundo).
//   2) FILTRO DE ONDAS: tira da medida o vaivém do swell (notch na frequência da onda).
//   3) PID por eixo do mundo (Norte, Leste): o I acumula até igualar a força da corrente.
//   4) Gira a força pedida do mundo para o casco e divide pelo empuxo de cada eixo.
// =============================================================================

void AROVPawn::SetPositionHold(bool bEnable)
{
	bPositionHold = bEnable;
	TargetPositionM = FilteredPositionM;
	bPositionSettling = bEnable; // se estiver andando, primeiro freia e segura onde parar
	PositionSettlingTime = 0.f;
	NorthPid.Reset();
	EastPid.Reset();
	UE_LOG(LogROV, Display, TEXT("Station keeping %s"), bEnable ? TEXT("LIGADO") : TEXT("DESLIGADO"));
}

void AROVPawn::SetTargetPosition(float NorthM, float EastM)
{
	bPositionHold = true;
	TargetPositionM = FVector2D(NorthM, EastM);
	bPositionSettling = false; // alvo explícito: vai direto para ele
	NorthPid.Reset();
	EastPid.Reset();
	UE_LOG(LogROV, Display, TEXT("Station keeping LIGADO (alvo N %.1f m, L %.1f m)"), NorthM, EastM);
}

FVector2D AROVPawn::GetPositionOffsetM() const
{
	const FVector Location = GetActorLocation() / ROVUnits::CmPerM;
	return FVector2D(Location.X, Location.Y) - TargetPositionM;
}

void AROVPawn::UpdateAutoPosition(float DeltaTime)
{
	using namespace ROVUnits;

	// 1) e 2) Medida filtrada. Roda SEMPRE (mesmo com o auto desligado), para o filtro já estar
	// "aquecido" quando o piloto ligar.
	const FVector Location = GetActorLocation() / CmPerM;
	const FVector Velocity = Hull->IsSimulatingPhysics() ? Hull->GetPhysicsLinearVelocity() / CmPerM : DemoVelocityMs;
	const double WaveOmega = GetWaveFilterOmega();
	FilteredPositionM.X = WaveFilterPosN.Process(Location.X, WaveOmega, DeltaTime);
	FilteredPositionM.Y = WaveFilterPosE.Process(Location.Y, WaveOmega, DeltaTime);
	FilteredVelocityMs.X = WaveFilterVelN.Process(Velocity.X, WaveOmega, DeltaTime);
	FilteredVelocityMs.Y = WaveFilterVelE.Process(Velocity.Y, WaveOmega, DeltaTime);

	if (!bPositionHold)
	{
		return;
	}

	// Piloto mexendo em surge ou sway: ele manda
	if (FVector2D(PilotTranslation.X, PilotTranslation.Y).Size() > 0.05f)
	{
		bPositionSettling = true;
		PositionSettlingTime = 0.f;
		NorthPid.Reset();
		EastPid.Reset();
		return;
	}

	// 3) PID no mundo. Durante a frenagem o erro é zero (só o D age) e o alvo acompanha a posição.
	FVector2D ErrorM = TargetPositionM - FilteredPositionM;
	if (bPositionSettling)
	{
		TargetPositionM = FilteredPositionM;
		ErrorM = FVector2D::ZeroVector;
		PositionSettlingTime += DeltaTime;
		// Parou (sem contar o vaivém da onda) ou já freou 3 s. Com corrente, só o D empata com ela
		// numa velocidade que nunca chega a zero; a partir daí o P e o I trazem o ROV de volta.
		if (FilteredVelocityMs.Size() < 0.05f || PositionSettlingTime > 3.f)
		{
			bPositionSettling = false;
			NorthPid.Reset();
			EastPid.Reset();
		}
	}
	const float NorthCommand = NorthPid.Update(ErrorM.X, FilteredVelocityMs.X, DeltaTime);
	const float EastCommand = EastPid.Update(ErrorM.Y, FilteredVelocityMs.Y, DeltaTime);

	// 4) Força pedida no mundo (N) -> referencial do casco. Só o rumo importa (pitch e roll ficam perto de zero).
	const FVector ForceWorldN = FVector(NorthCommand, EastCommand, 0.f) * MaxThrust.Y;
	const FVector ForceBodyN = FRotator(0.f, GetActorRotation().Yaw, 0.f).UnrotateVector(ForceWorldN);
	TranslationCommand.X = FMath::Clamp(ForceBodyN.X / MaxThrust.X, -1.f, 1.f);
	TranslationCommand.Y = FMath::Clamp(ForceBodyN.Y / MaxThrust.Y, -1.f, 1.f);
}

EROVAutoPhase AROVPawn::GetPositionPhase() const
{
	if (IsObserverCopy())
	{
		return NetState.PositionPhase;
	}
	if (!bPositionHold)
	{
		return EROVAutoPhase::Off;
	}
	if (FVector2D(PilotTranslation.X, PilotTranslation.Y).Size() > 0.05f)
	{
		return EROVAutoPhase::Adjusting;
	}
	return bPositionSettling ? EROVAutoPhase::Braking : EROVAutoPhase::Holding;
}
