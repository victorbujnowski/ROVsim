// =============================================================================
// AROVPawn: ambiente (corrente e swell) e os dois modos de movimento (simulador e demonstração).
// =============================================================================

#include "ROVPawn.h"

#include "Components/BoxComponent.h"
#include "Engine/World.h"

// =============================================================================
// Corrente
// =============================================================================

FVector AROVPawn::GetCurrentVelocityMs() const
{
	// Nós -> m/s, e direção -> vetor horizontal (+X = Norte, +Y = Leste, igual ao rumo do HUD)
	const float SpeedMs = CurrentSpeedKnots * ROVUnits::MsPerKnot;
	const float DirectionRad = FMath::DegreesToRadians(CurrentTowardDeg);
	return FVector(FMath::Cos(DirectionRad), FMath::Sin(DirectionRad), 0.f) * SpeedMs;
}

void AROVPawn::SetCurrent(float SpeedKnots, float TowardDeg)
{
	CurrentSpeedKnots = FMath::Max(0.f, SpeedKnots);
	CurrentTowardDeg = FRotator::ClampAxis(TowardDeg); // qualquer ângulo vira 0..360
	UE_LOG(LogROV, Display, TEXT("Corrente: %.2f nós para %.0f graus"), CurrentSpeedKnots, CurrentTowardDeg);
}

FVector AROVPawn::GetWaterVelocityMs(const FVector& LocationCm) const
{
	FVector SwellVelocity, SwellAcceleration;
	GetSwellKinematics(LocationCm, SwellVelocity, SwellAcceleration);
	return GetCurrentVelocityMs() + SwellVelocity;
}

// =============================================================================
// Swell (teoria linear de ondas de Airy, águas profundas)
//
//   ω = 2π/T          frequência angular (rad/s)
//   k = ω²/g          número de onda (rad/m)  ->  λ = 2π/k = g·T²/2π
//   a = H/2           amplitude
//   θ = k·(x·dx + y·dy) − ω·t     fase no ponto (dx, dy = direção de propagação)
//
// Cada partícula de água anda em CÍRCULO (órbita) de raio a·e^(−k·z): a velocidade
// horizontal é a·ω·e^(−kz)·cos θ e a vertical a·ω·e^(−kz)·sin θ. O fator e^(−kz) faz
// a onda "sumir" com a profundidade: a meio comprimento de onda já sobra só 4%.
// "Águas profundas" vale quando o fundo está a mais de λ/2 (fora isso as órbitas viram elipses).
// =============================================================================

void AROVPawn::SetSwell(float HeightM, float PeriodS, float FromDeg)
{
	// Ligando agora (estava desligado): começa a rampa de entrada
	if (!IsSwellOn() && HeightM > 0.f && GetWorld())
	{
		SwellStartTime = GetWorld()->GetTimeSeconds();
	}

	SwellPeriodS = FMath::Clamp(PeriodS, 2.f, 30.f);
	// Uma onda real quebra quando fica íngreme demais: altura máxima ≈ 1/7 do comprimento (limite de Stokes)
	const float MaxHeight = GetSwellWavelengthM() / 7.f;
	SwellHeightM = FMath::Clamp(HeightM, 0.f, MaxHeight);
	SwellFromDeg = FRotator::ClampAxis(FromDeg);
	UE_LOG(LogROV, Display, TEXT("Swell: %.2f m, %.1f s, vindo de %.0f graus (λ %.0f m)"),
		SwellHeightM, SwellPeriodS, SwellFromDeg, GetSwellWavelengthM());
}

float AROVPawn::GetSwellWavelengthM() const
{
	const float Gravity = FMath::Abs(GetWorld() ? GetWorld()->GetGravityZ() : -980.f) / ROVUnits::CmPerM;
	const float Omega = 2.f * PI / SwellPeriodS;
	const float K = Omega * Omega / Gravity; // número de onda k = ω²/g
	return 2.f * PI / K;
}

float AROVPawn::GetSwellAttenuation(float DepthM) const
{
	const float K = 2.f * PI / GetSwellWavelengthM();
	return FMath::Exp(-K * FMath::Max(0.f, DepthM)); // acima da superfície média, sem amplificar
}

float AROVPawn::GetSwellRamp() const
{
	if (!IsSwellOn() || !GetWorld())
	{
		return 0.f;
	}
	// Ligar a onda de uma vez faz a água sair do repouso para a velocidade máxima num instante:
	// o ROV, que estava parado, fica com uma diferença de velocidade que só o arrasto desfaz, devagar
	// (constante de tempo ~20 s) - ele "deriva" por dezenas de segundos. Simuladores de ondas sobem a
	// amplitude aos poucos (ramp-up); aqui em 2 períodos, com curva suave (smoothstep: começa e termina sem tranco).
	const float Progress = (GetWorld()->GetTimeSeconds() - SwellStartTime) / (2.f * SwellPeriodS);
	return FMath::SmoothStep(0.f, 1.f, Progress);
}

float AROVPawn::GetSwellPhase(const FVector& LocationCm, FVector2D& OutDirection) const
{
	// "De onde vem" + 180° = "para onde vai" (direção de propagação)
	const float FromRad = FMath::DegreesToRadians(SwellFromDeg);
	OutDirection = FVector2D(-FMath::Cos(FromRad), -FMath::Sin(FromRad));

	const float Omega = 2.f * PI / SwellPeriodS;
	const float K = 2.f * PI / GetSwellWavelengthM();
	const FVector2D PositionM(LocationCm.X / ROVUnits::CmPerM, LocationCm.Y / ROVUnits::CmPerM);
	return K * FVector2D::DotProduct(PositionM, OutDirection) - Omega * GetWorld()->GetTimeSeconds();
}

void AROVPawn::GetSwellKinematics(const FVector& LocationCm, FVector& OutVelocityMs, FVector& OutAccelerationMs2) const
{
	OutVelocityMs = FVector::ZeroVector;
	OutAccelerationMs2 = FVector::ZeroVector;
	if (!IsSwellOn() || !GetWorld())
	{
		return;
	}

	FVector2D Direction;
	const float Theta = GetSwellPhase(LocationCm, Direction);
	const float Omega = 2.f * PI / SwellPeriodS;
	const float K = 2.f * PI / GetSwellWavelengthM();
	const float Amplitude = 0.5f * SwellHeightM * GetSwellRamp();
	const float DepthM = (WaterSurfaceZ - LocationCm.Z) / ROVUnits::CmPerM;

	const float Speed = Amplitude * Omega * GetSwellAttenuation(DepthM); // raio da órbita × ω
	const float CosT = FMath::Cos(Theta);
	const float SinT = FMath::Sin(Theta);

	// Velocidade orbital: horizontal na direção de propagação, vertical defasada 90°
	OutVelocityMs = FVector(Direction.X * Speed * CosT, Direction.Y * Speed * CosT, Speed * SinT);
	// Aceleração = derivada no tempo (θ diminui com t, por isso dθ/dt = −ω)
	OutAccelerationMs2 = FVector(Direction.X * Speed * Omega * SinT, Direction.Y * Speed * Omega * SinT, -Speed * Omega * CosT);

	// + aceleração CONVECTIVA (u·∇)u: a partícula de água muda de lugar dentro da onda, e lá a velocidade
	// é outra. Em onda de Airy isso vale ∇(½|u|²) = k·|u|² para CIMA (|u| só depende da profundidade).
	// Sem este termo, o ROV que acompanha a órbita sente em média uma força para baixo e afunda
	// devagar - coisa que a água de verdade não faz (o movimento vertical médio é zero).
	OutAccelerationMs2.Z += K * Speed * Speed;
}

float AROVPawn::GetSwellElevationM(const FVector& LocationCm) const
{
	if (!IsSwellOn() || !GetWorld())
	{
		return 0.f;
	}
	FVector2D Direction;
	const float Theta = GetSwellPhase(LocationCm, Direction);
	return 0.5f * SwellHeightM * GetSwellRamp() * FMath::Cos(Theta);
}

float AROVPawn::GetSubmergedFraction() const
{
	// 0 = fora d'água, 1 = totalmente submerso (aproximação pela altura do centro da caixa)
	// Com swell, a superfície sobe e desce (η): perto da superfície o casco sai e entra na água
	const FVector Location = Hull->GetComponentLocation();
	const float HalfHeight = Hull->GetScaledBoxExtent().Z;
	const float CenterDepth = WaterSurfaceZ + GetSwellElevationM(Location) * ROVUnits::CmPerM - Location.Z;
	return FMath::Clamp((CenterDepth + HalfHeight) / (2.f * HalfHeight), 0.f, 1.f);
}

// =============================================================================
// Modo SIMULADOR
// =============================================================================

/**
 * Soma todas as forças e momentos em SI e aplica no corpo:
 *
 *   Peso  + Empuxo (no centro de carena) + Arrasto (linear + quadrático, por eixo)
 *   + Inércia da onda (Morison) + Propulsores (com atraso de 1ª ordem),
 *   tudo dividido pela massa/inércia adicional.
 *
 * O arrasto e a massa adicional são calculados no referencial do PRÓPRIO ROV, porque
 * cada eixo tem área, coeficiente e massa adicional diferentes (modelo diagonal de Fossen).
 */
void AROVPawn::TickSimulator(float DeltaTime)
{
	using namespace ROVUnits;

	if (!Hull->IsSimulatingPhysics())
	{
		return;
	}
	// Sem a gravidade da engine, o Chaos pode "adormecer" o corpo parado; mantemos acordado
	Hull->WakeRigidBody();

	const FQuat Orientation = Hull->GetComponentQuat();
	const float Submerged = GetSubmergedFraction();
	const float Gravity = FMath::Abs(GetWorld()->GetGravityZ()) / CmPerM; // m/s²
	const float Mass = Hull->GetMass();                                    // kg

	// --- 1) Peso, no centro de gravidade ---
	FVector ForceWorld(0.f, 0.f, -Mass * Gravity); // N
	FVector TorqueWorld = FVector::ZeroVector;    // N·m

	// --- 2) Empuxo de Arquimedes, no centro de carena (BG acima do CG) ---
	// Como o empuxo puxa para cima num ponto acima do CG, qualquer inclinação gera um
	// momento que endireita o ROV (é o que mantém um ROV real estável em pitch e roll).
	const FVector BuoyancyForce(0.f, 0.f, WaterDensity * DisplacedVolume * Submerged * Gravity);
	const FVector LeverArmM = Orientation.RotateVector(FVector(0.f, 0.f, BuoyancyCenterHeight)) / CmPerM;
	ForceWorld += BuoyancyForce;
	TorqueWorld += FVector::CrossProduct(LeverArmM, BuoyancyForce);

	// --- 3) Hidrodinâmica no referencial do ROV ---
	// O arrasto depende da velocidade RELATIVA À ÁGUA. Com corrente, a água também se move:
	// um ROV parado no fundo com 1 nó de corrente "sente" 1 nó de água vindo contra ele.
	// Com swell, a água ainda gira em órbitas: soma-se a velocidade orbital no ponto onde o ROV está.
	FVector SwellVelocityMs, SwellAccelerationWorld;
	GetSwellKinematics(Hull->GetComponentLocation(), SwellVelocityMs, SwellAccelerationWorld);
	const FVector RelativeVelocityWorld = Hull->GetPhysicsLinearVelocity() / CmPerM - (GetCurrentVelocityMs() + SwellVelocityMs); // m/s
	const FVector VelocityLocal = Orientation.UnrotateVector(RelativeVelocityWorld);
	const FVector OmegaLocal = Orientation.UnrotateVector(Hull->GetPhysicsAngularVelocityInRadians());   // rad/s
	const FVector SwellAccelerationLocal = Orientation.UnrotateVector(SwellAccelerationWorld);

	FVector DragLocal = FVector::ZeroVector;
	FVector DampingTorqueLocal = FVector::ZeroVector;
	FVector WaveInertiaLocal = FVector::ZeroVector;
	const double DisplacedWaterMass = WaterDensity * DisplacedVolume; // kg
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		const double V = VelocityLocal[Axis];
		const double QuadraticCoef = 0.5 * WaterDensity * DragCoefficients[Axis] * ProjectedAreas[Axis]; // kg/m
		DragLocal[Axis] = -(LinearDamping[Axis] * V + QuadraticCoef * FMath::Abs(V) * V) * Submerged;
		DampingTorqueLocal[Axis] = -AngularDamping[Axis] * OmegaLocal[Axis] * Submerged;

		// Inércia da água acelerando (termo de inércia da equação de Morison). A corrente é constante,
		// mas a água do swell ACELERA: a pressão em volta do ROV muda de um lado para o outro, e essa
		// diferença empurra o casco (Froude-Krylov = ρ·V·a_água). A água arrastada junto (massa adicional)
		// também é acelerada: + m_a·a_água. Sem este termo, só o arrasto puxaria o ROV e ele ficaria quase
		// parado enquanto a água oscila em volta - errado: um corpo quase neutro se move com a água da onda.
		const double AddedMass = AddedMassRatio[Axis] * Mass;
		WaveInertiaLocal[Axis] = (DisplacedWaterMass + AddedMass) * SwellAccelerationLocal[Axis] * Submerged; // N
	}

	// Efeito cata-vento: a força lateral da água não passa pelo centro de massa, e sim pelo
	// centro de pressão (CP), deslocado no eixo X. Torque = r × F, com r = (x_CP, 0, 0) e F = (0, Fy, 0)
	// -> Tz = x_CP * Fy. Com o CP atrás do centro de massa (x negativo), a proa gira para dentro da corrente.
	DampingTorqueLocal.Z += (LateralCenterOfPressureX / CmPerM) * DragLocal.Y;

	// --- 4) Propulsores, com atraso de resposta (filtro de 1ª ordem) ---
	const float Alpha = 1.f - FMath::Exp(-DeltaTime / FMath::Max(ThrusterTimeConstant, KINDA_SMALL_NUMBER));
	FilteredThrust += (TranslationCommand - FilteredThrust) * Alpha;
	FilteredYaw += (YawCommand - FilteredYaw) * Alpha;

	// Hélice fora d'água não empurra (ventilação): empuxo proporcional à parte submersa
	const FVector ThrustLocal = FilteredThrust * MaxThrust * Submerged;                  // N (por eixo)
	const FVector YawTorqueLocal(0.f, 0.f, FilteredYaw * MaxYawTorque * Submerged);    // N·m

	// --- 5) Soma no referencial local e divide pela massa/inércia adicional ---
	// Acelerar um corpo na água também acelera a água em volta dele: na prática a massa
	// "efetiva" é maior. Dividir a força por (1 + razão) dá a mesma aceleração que m + m_a.
	FVector ForceLocal = Orientation.UnrotateVector(ForceWorld) + DragLocal + WaveInertiaLocal + ThrustLocal;
	FVector TorqueLocal = Orientation.UnrotateVector(TorqueWorld) + DampingTorqueLocal + YawTorqueLocal;
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		ForceLocal[Axis] /= (1.0 + AddedMassRatio[Axis] * Submerged);
		TorqueLocal[Axis] /= (1.0 + AddedInertiaRatio[Axis] * Submerged);
	}

	Hull->AddForce(Orientation.RotateVector(ForceLocal) * NewtonToUnreal);
	Hull->AddTorqueInRadians(Orientation.RotateVector(TorqueLocal) * NewtonMeterToUnreal);
}

// =============================================================================
// Modo DEMONSTRAÇÃO
// =============================================================================

/**
 * Sem física: o comando vira velocidade direta (suavizada), o ROV fica nivelado e se move
 * com varredura de colisão (não atravessa o fundo).
 */
void AROVPawn::TickDemo(float DeltaTime)
{
	using namespace ROVUnits;

	const float Blend = 1.f - FMath::Exp(-DemoResponsiveness * DeltaTime);
	const FRotator Heading(0.f, GetActorRotation().Yaw, 0.f);

	// Comando local (frente/lado/vertical) -> velocidade alvo no mundo
	const FVector TargetVelocity = Heading.RotateVector(TranslationCommand * DemoMaxSpeed);
	DemoVelocityMs += (TargetVelocity - DemoVelocityMs) * Blend;
	DemoYawRateDeg += (YawCommand * DemoYawRate - DemoYawRateDeg) * Blend;

	// Rotação: só yaw
	SetActorRotation(FRotator(0.f, Heading.Yaw + DemoYawRateDeg * DeltaTime, 0.f));

	// Translação com varredura: para no fundo/rochas e desliza ao longo delas
	FVector Delta = DemoVelocityMs * CmPerM * DeltaTime;

	// Não deixa o ROV sair da água (centro no máximo na superfície)
	const float CurrentZ = GetActorLocation().Z;
	if (CurrentZ + Delta.Z > WaterSurfaceZ)
	{
		Delta.Z = FMath::Max(0.f, WaterSurfaceZ - CurrentZ);
		DemoVelocityMs.Z = FMath::Min(DemoVelocityMs.Z, 0.0);
	}

	FHitResult Hit;
	AddActorWorldOffset(Delta, true, &Hit);
	if (Hit.bStartPenetrating)
	{
		// Começou o frame dentro de algo (ex.: girou encostado numa rocha): empurra para fora
		AddActorWorldOffset(Hit.Normal * (Hit.PenetrationDepth + 1.f), false);
	}
	else if (Hit.bBlockingHit)
	{
		const FVector Remaining = Delta * (1.f - Hit.Time);
		AddActorWorldOffset(FVector::VectorPlaneProject(Remaining, Hit.Normal), true);
		DemoVelocityMs = FVector::VectorPlaneProject(DemoVelocityMs, Hit.Normal);
	}

	// Sem física, mover o ator não atualiza a velocidade do componente; é ela que a Unreal manda pela rede
	// (GetVelocity) e que os observadores usam para prever o movimento entre pacotes. Sem isto ia zero.
	Hull->ComponentVelocity = DemoVelocityMs * CmPerM;
}
