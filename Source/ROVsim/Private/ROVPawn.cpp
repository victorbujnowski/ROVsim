// =============================================================================
// AROVPawn: construção, modos, Tick, câmeras e telemetria.
// (Física, autos, input e rede ficam nos outros ROVPawn*.cpp - ver o comentário da classe no .h)
// =============================================================================

#include "ROVPawn.h"

#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "Camera/CameraComponent.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/World.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "ROVUdpLinkComponent.h"
#include "ROVTcpCommandComponent.h"
#include "ROVSensorEmulatorComponent.h"

DEFINE_LOG_CATEGORY(LogROV);

// =============================================================================
// Construção
// =============================================================================

AROVPawn::AROVPawn()
{
	PrimaryActorTick.bCanEverTick = true;
	// As forças são calculadas ANTES do passo de física de cada frame
	PrimaryActorTick.TickGroup = TG_PrePhysics;

	// Multiplayer: o servidor é dono do ROV e manda posição/rotação (replicate movement) e o NetState para os
	// observadores. 30 vezes por segundo basta: no cliente, a Unreal suaviza a física entre os pacotes.
	bReplicates = true;
	SetReplicatingMovement(true);
	SetNetUpdateFrequency(30.f);
	bAlwaysRelevant = true; // há um ROV só: todos os observadores sempre recebem, esteja onde estiver a câmera

	// --- Corpo físico ---
	// Variável e componente se chamam "Hull" (antes era "Body", um StaticMesh): com um nome novo,
	// a Unreal não tenta carregar os dados antigos salvos no mapa num componente de outro tipo.
	Hull = CreateDefaultSubobject<UBoxComponent>(TEXT("Hull"));
	RootComponent = Hull;
	Hull->SetBoxExtent(FVector(183.f, 91.5f, 106.5f)); // metade de 3,66 x 1,83 x 2,13 m, em cm
	Hull->SetCollisionProfileName(TEXT("PhysicsActor")); // caixas vêm como "gatilho"; isto faz colidir
	Hull->SetSimulatePhysics(true);
	Hull->SetCanEverAffectNavigation(false);

	// Massa da ficha da MBARI (10.500 lb). Só grava o valor: recalcular massa no construtor gera erro.
	Hull->BodyInstance.SetMassOverride(4763.f, true);

	// A gravidade é aplicada por nós em TickSimulator (junto com as outras forças), para que a
	// massa adicional da água também afete a queda. Por isso a gravidade da engine fica desligada.
	Hull->BodyInstance.bEnableGravity = false;

	// Amortecimento genérico da engine desligado: todo o arrasto vem do modelo hidrodinâmico
	Hull->BodyInstance.LinearDamping = 0.f;
	Hull->BodyInstance.AngularDamping = 0.f;

	// O Chaos "adormece" corpos lentos e zera a velocidade deles. Um ROV parado na água
	// ainda sofre forças pequenas (a flutuação positiva o faz subir ~0,2 m/s), então
	// desligamos o sono deste corpo (limite de sono multiplicado por zero).
	Hull->BodyInstance.SleepFamily = ESleepFamily::Custom;
	Hull->BodyInstance.CustomSleepThresholdMultiplier = 0.f;

	// --- Modelo visual ---
	VisualMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("VisualMesh"));
	VisualMesh->SetupAttachment(Hull);
	VisualMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	VisualMesh->SetCanEverAffectNavigation(false);
	// O modelo foi feito com a frente em +Y; -90° em Yaw coloca a frente em +X (direção do surge)
	VisualMesh->SetRelativeRotation(FRotator(0.f, -90.f, 0.f));
	// Centraliza o modelo na caixa (o pivô do modelo não fica no centro dele)
	VisualMesh->SetRelativeLocation(FVector(0.f, 0.f, -100.f));

	static ConstructorHelpers::FObjectFinder<UStaticMesh> RovMesh(TEXT("/Game/ROV/DocRicketts/SM_DocRicketts.SM_DocRicketts"));
	if (RovMesh.Succeeded())
	{
		VisualMesh->SetStaticMesh(RovMesh.Object);
	}

	// --- Câmera externa (spring arm) ---
	SpringArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("SpringArm"));
	SpringArm->SetupAttachment(Hull);
	SpringArm->TargetArmLength = DesiredArmLength;
	SpringArm->TargetOffset = FVector(0.f, 0.f, 120.f); // mira um pouco acima do centro do ROV
	SpringArm->bUsePawnControlRotation = true;          // o mouse orbita a câmera
	SpringArm->bDoCollisionTest = true;                  // encurta o braço se bater no fundo/rochas
	SpringArm->ProbeSize = 15.f;
	SpringArm->ProbeChannel = ECC_Camera;
	SpringArm->bEnableCameraLag = true;                  // a câmera "persegue" o ROV com suavidade
	SpringArm->CameraLagSpeed = 5.f;
	SpringArm->CameraLagMaxDistance = 400.f;
	SpringArm->bEnableCameraRotationLag = true;
	SpringArm->CameraRotationLagSpeed = 8.f;

	ExternalCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("ExternalCamera"));
	ExternalCamera->SetupAttachment(SpringArm, USpringArmComponent::SocketName);
	ExternalCamera->bUsePawnControlRotation = false; // quem gira é o braço

	// --- Câmera de cockpit (câmera de vídeo do ROV, na frente, com pan/tilt) ---
	CockpitCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("CockpitCamera"));
	CockpitCamera->SetupAttachment(Hull);
	CockpitCamera->SetRelativeLocation(FVector(190.f, 0.f, 10.f));
	CockpitCamera->SetFieldOfView(90.f);
	CockpitCamera->bUsePawnControlRotation = false;
	CockpitCamera->SetAutoActivate(false);

	// --- Faróis ---
	// Ficam no alto e nas laterais, longe da câmera, apontando para frente e para baixo.
	// Luz saindo perto da lente ilumina as partículas logo à frente dela e "lava" a imagem
	// (backscatter) - por isso ROVs reais afastam as luzes da câmera.
	auto MakeLight = [this](const TCHAR* Name, float SideOffset)
	{
		USpotLightComponent* Light = CreateDefaultSubobject<USpotLightComponent>(Name);
		Light->SetupAttachment(Hull);
		Light->SetRelativeLocation(FVector(160.f, SideOffset, 95.f));
		Light->SetRelativeRotation(FRotator(-25.f, 0.f, 0.f));
		Light->IntensityUnits = ELightUnits::Candelas;
		Light->Intensity = 1500.f;
		Light->AttenuationRadius = 4000.f;
		Light->InnerConeAngle = 15.f;
		Light->OuterConeAngle = 30.f;
		Light->VolumetricScatteringIntensity = 0.5f; // cone visível na água, sem ofuscar a câmera
		return Light;
	};
	LightLeft = MakeLight(TEXT("LightLeft"), -90.f);
	LightRight = MakeLight(TEXT("LightRight"), 90.f);

	// --- Neve marinha ---
	// O asset NS_MarineSnow é criado pelo commandlet ROVCreateMarineSnow (módulo ROVsimTools).
	// Fica presa na câmera ativa (ver SetCameraMode): os flocos nascem numa caixa em volta de quem olha
	// e ficam parados no mundo, então passam pela câmera quando o ROV anda - é a melhor pista visual de
	// movimento debaixo d'água, onde quase não há referência.
	MarineSnow = CreateDefaultSubobject<UNiagaraComponent>(TEXT("MarineSnow"));
	MarineSnow->SetupAttachment(ExternalCamera);
	static ConstructorHelpers::FObjectFinder<UNiagaraSystem> SnowSystem(TEXT("/Game/ROV/FX/NS_MarineSnow.NS_MarineSnow"));
	if (SnowSystem.Succeeded())
	{
		MarineSnow->SetAsset(SnowSystem.Object);
	}

	// --- Rede: componentes sem posição no espaço (por isso não têm SetupAttachment) ---
	UdpLink = CreateDefaultSubobject<UROVUdpLinkComponent>(TEXT("UdpLink"));
	TcpCommands = CreateDefaultSubobject<UROVTcpCommandComponent>(TEXT("TcpCommands"));
	Sensors = CreateDefaultSubobject<UROVSensorEmulatorComponent>(TEXT("Sensors"));

	// --- Limites dos PIDs (os ganhos estão no .h) ---
	// Auto depth/altitude: segurar a flutuação de 13 kg exige só ~2,4% do empuxo vertical.
	// Limitar o I a 10% dá folga para isso sem deixá-lo acumular durante uma descida longa.
	DepthPid.IntegralLimit = 0.1f;

	// Auto heading: o I só precisa cobrir o torque do cata-vento (~14% com 1 nó de lado); 30% dá folga sem acumular demais
	HeadingPid.IntegralLimit = 0.3f;

	// Station keeping: saída em frações de MaxThrust.Y (4000 N). Limite 1,6 = 6375 N, o empuxo de surge.
	// O I pode chegar a 0,8 (3200 N): 1 nó de corrente de lado pede ~1400 N, de frente ~800 N.
	for (FROVPid* Pid : { &NorthPid, &EastPid })
	{
		Pid->OutputLimit = 1.6f;
		Pid->IntegralLimit = 0.8f;
	}

	// Quem cria e possui o ROV é o AROVGameMode (no PlayerStart), por isso não há AutoPossess aqui.
}

void AROVPawn::BeginPlay()
{
	Super::BeginPlay();

	LastCameraYaw = GetActorRotation().Yaw;
	StartTransform = GetActorTransform();
	SpringArm->TargetArmLength = DesiredArmLength;

	// Aplica o estado inicial escolhido no painel Details
	const EROVControlMode InitialMode = ControlMode;
	ControlMode = EROVControlMode::Simulator; // o corpo nasce simulando
	SetControlMode(InitialMode);
	SetCameraMode(CameraMode);
	SetLightsOn(bLightsOn);

	// Observador (cliente multiplayer): não tem controle de câmera do piloto; a câmera externa fica
	// atrás do ROV, olhando um pouco para baixo, e acompanha o rumo dele
	if (IsObserverCopy())
	{
		SpringArm->bUsePawnControlRotation = false;
		SpringArm->SetRelativeRotation(FRotator(-15.f, 0.f, 0.f));
	}
}

// =============================================================================
// Modos
// =============================================================================

void AROVPawn::SetControlMode(EROVControlMode NewMode)
{
	using namespace ROVUnits;
	const bool bPhysicsWasOn = Hull->IsSimulatingPhysics();
	ControlMode = NewMode;

	if (NewMode == EROVControlMode::Demo)
	{
		if (bPhysicsWasOn)
		{
			// Mantém o movimento atual para a troca ser suave
			DemoVelocityMs = Hull->GetPhysicsLinearVelocity() / CmPerM;
			DemoYawRateDeg = FMath::RadiansToDegrees(Hull->GetPhysicsAngularVelocityInRadians().Z);
			Hull->SetSimulatePhysics(false);
		}
		// No modo demonstração o ROV fica sempre nivelado: só existe rotação em yaw
		SetActorRotation(FRotator(0.f, GetActorRotation().Yaw, 0.f));
	}
	else
	{
		if (!bPhysicsWasOn)
		{
			Hull->SetSimulatePhysics(true);
			Hull->SetPhysicsLinearVelocity(DemoVelocityMs * CmPerM);
			Hull->SetPhysicsAngularVelocityInRadians(FVector(0.f, 0.f, FMath::DegreesToRadians(DemoYawRateDeg)));
		}
		// Propulsores partem do comando atual (sem "tranco" na troca)
		FilteredThrust = PilotTranslation;
		FilteredYaw = PilotYaw;
	}

	UE_LOG(LogROV, Display, TEXT("Modo de controle: %s"),
		NewMode == EROVControlMode::Simulator ? TEXT("SIMULADOR") : TEXT("DEMONSTRACAO"));
}

void AROVPawn::SetCameraMode(EROVCameraMode NewMode)
{
	CameraMode = NewMode;
	const bool bExternal = (NewMode == EROVCameraMode::External);

	// A Unreal usa a primeira câmera ATIVA do Pawn como ponto de vista
	ExternalCamera->SetActive(bExternal);
	CockpitCamera->SetActive(!bExternal);

	// A neve acompanha a câmera ativa
	MarineSnow->AttachToComponent(bExternal ? ExternalCamera.Get() : CockpitCamera.Get(),
		FAttachmentTransformRules::SnapToTargetNotIncludingScale);

	if (bExternal)
	{
		// Volta a câmera para trás do ROV, olhando levemente para baixo
		if (Controller)
		{
			Controller->SetControlRotation(FRotator(-15.f, GetActorRotation().Yaw, 0.f));
		}
	}
	else
	{
		CockpitPanTilt = FRotator::ZeroRotator; // câmera de piloto começa olhando para frente
		CockpitCamera->SetRelativeRotation(CockpitPanTilt);
	}
}

void AROVPawn::SetLightsOn(bool bOn)
{
	bLightsOn = bOn;
	LightLeft->SetVisibility(bOn);
	LightRight->SetVisibility(bOn);
}

void AROVPawn::SetPilotCommand(FVector Translation, float Yaw)
{
	PilotTranslation = Translation.BoundToCube(1.f);
	PilotYaw = FMath::Clamp(Yaw, -1.f, 1.f);
}

void AROVPawn::ResetToStart()
{
	// Zera os comandos e o estado interno dos dois modos
	SetPilotCommand(FVector::ZeroVector, 0.f);
	FilteredThrust = FVector::ZeroVector;
	FilteredYaw = 0.f;
	DemoVelocityMs = FVector::ZeroVector;
	DemoYawRateDeg = 0.f;

	// TeleportPhysics: move o corpo físico junto, sem gerar velocidade pelo "salto"
	SetActorTransform(StartTransform, false, nullptr, ETeleportType::TeleportPhysics);
	if (Hull->IsSimulatingPhysics())
	{
		Hull->SetPhysicsLinearVelocity(FVector::ZeroVector);
		Hull->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	}
	LastCameraYaw = GetActorRotation().Yaw;

	// O salto seria lido pelos filtros de onda como um degrau enorme; e o station keeping passa a
	// segurar o ponto inicial (senão puxaria o ROV de volta para onde ele estava antes do reset)
	ResetWaveFilters();
	if (bPositionHold)
	{
		SetTargetPosition(StartTransform.GetLocation().X / ROVUnits::CmPerM, StartTransform.GetLocation().Y / ROVUnits::CmPerM);
	}

	UE_LOG(LogROV, Display, TEXT("ROV reiniciado na posição inicial"));
}

// =============================================================================
// Tick
// =============================================================================

void AROVPawn::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (DeltaTime <= 0.f)
	{
		return;
	}

	// Observador: NÃO simula nada (quem manda é o servidor). Só cuida da câmera; posição e telemetria chegam pela rede.
	if (IsObserverCopy())
	{
		SmoothObserverCopy(DeltaTime);
		UpdateCameras(DeltaTime);
		return;
	}

	// Pilotos automáticos decidem o comando ANTES de a física usá-lo
	UpdateAutopilots(DeltaTime);

	if (ControlMode == EROVControlMode::Simulator)
	{
		TickSimulator(DeltaTime);
	}
	else
	{
		TickDemo(DeltaTime);
	}

	UpdateCameras(DeltaTime);
	UpdateTelemetry();
	FillNetState(); // o que os observadores vão receber
}

void AROVPawn::UpdateCameras(float DeltaTime)
{
	// O spring arm usa a rotação de controle (mouse). Somamos a ela o quanto o ROV girou
	// neste frame: a câmera acompanha o rumo do ROV, mas o mouse continua orbitando.
	const float CurrentYaw = GetActorRotation().Yaw;
	const float YawDelta = FMath::FindDeltaAngleDegrees(LastCameraYaw, CurrentYaw);
	LastCameraYaw = CurrentYaw;

	if (Controller && CameraMode == EROVCameraMode::External)
	{
		FRotator ControlRotation = Controller->GetControlRotation();
		ControlRotation.Yaw += YawDelta;
		Controller->SetControlRotation(ControlRotation);
	}

	// Zoom suave
	SpringArm->TargetArmLength = FMath::FInterpTo(SpringArm->TargetArmLength, DesiredArmLength, DeltaTime, 8.f);

	// Pan/tilt da câmera de cockpit
	CockpitCamera->SetRelativeRotation(CockpitPanTilt);
}

void AROVPawn::UpdateTelemetry()
{
	using namespace ROVUnits;

	const FVector Location = GetActorLocation();
	const FRotator Rotation = GetActorRotation();

	Telemetry.DepthM = (WaterSurfaceZ - Location.Z) / CmPerM;
	Telemetry.HeadingDeg = FRotator::ClampAxis(Rotation.Yaw);
	Telemetry.PitchDeg = Rotation.Pitch;
	Telemetry.RollDeg = Rotation.Roll;
	Telemetry.SubmergedFraction = GetSubmergedFraction();

	// GetMass() só funciona com a física ligada (no modo demo ela está desligada)
	const bool bPhysics = Hull->IsSimulatingPhysics();
	if (bPhysics)
	{
		Telemetry.MassKg = Hull->GetMass();
	}
	const FVector VelocityWorld = bPhysics ? Hull->GetPhysicsLinearVelocity() / CmPerM : DemoVelocityMs;
	Telemetry.LocalVelocityMs = GetActorQuat().UnrotateVector(VelocityWorld);
	Telemetry.YawRateDegS = bPhysics
		? FMath::RadiansToDegrees(Hull->GetPhysicsAngularVelocityInRadians().Z)
		: DemoYawRateDeg;

	const bool bSim = (ControlMode == EROVControlMode::Simulator);
	Telemetry.ThrustPercent = (bSim ? FilteredThrust : TranslationCommand) * 100.f;
	Telemetry.YawThrustPercent = (bSim ? FilteredYaw : YawCommand) * 100.f;

	// Altímetro: raio para baixo até 100 m, medido a partir da base do casco
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(ROVAltimeter), false, this);
	const FVector End = Location - FVector(0.f, 0.f, 100.f * CmPerM);
	Telemetry.AltitudeM = GetWorld()->LineTraceSingleByChannel(Hit, Location, End, ECC_Visibility, Params)
		? (Hit.Distance - Hull->GetScaledBoxExtent().Z) / CmPerM
		: -1.f;
}
