// =============================================================================
// AROVPawn: rede.
//
// MULTIPLAYER (replicação). Modelo "servidor autoritativo": a máquina do piloto (listen server)
// simula tudo. Os outros jogadores conectam como OBSERVADORES: recebem uma cópia do ROV
// (simulated proxy) que só mostra o que o servidor manda. Assim todos veem o MESMO ROV,
// e não há duas físicas discordando.
//
// ASSINANTES REMOTOS. A telemetria UDP e os sensores UDP vão para 127.0.0.1 (o painel na mesma
// máquina). Um painel em OUTRO computador pede para receber também, pelo comando TCP
// "TELEMETRY SUBSCRIBE"; o IP dele entra nesta lista até a conexão TCP cair.
// =============================================================================

#include "ROVPawn.h"

#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"
#include "SocketSubsystem.h"
#include "IPAddress.h"

// =============================================================================
// Replicação
// =============================================================================

void AROVPawn::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	// Registra o que vai pela rede (sem isso, a marca "Replicated" no .h não faz nada)
	DOREPLIFETIME(AROVPawn, bLightsOn);
	DOREPLIFETIME(AROVPawn, NetState);
}

void AROVPawn::FillNetState()
{
	NetState.Telemetry = Telemetry;
	NetState.ControlMode = ControlMode;
	NetState.CurrentSpeedKnots = CurrentSpeedKnots;
	NetState.CurrentTowardDeg = CurrentTowardDeg;
	NetState.SwellHeightM = SwellHeightM;
	NetState.SwellPeriodS = SwellPeriodS;
	NetState.SwellFromDeg = SwellFromDeg;
	NetState.bAutoHeading = bAutoHeading;
	NetState.TargetHeadingDeg = TargetHeadingDeg;
	NetState.VerticalAuto = VerticalAuto;
	NetState.TargetDepthM = TargetDepthM;
	NetState.TargetAltitudeM = TargetAltitudeM;
	NetState.bPositionHold = bPositionHold;
	NetState.TargetPositionM = TargetPositionM;
	NetState.HeadingPhase = GetHeadingPhase();
	NetState.VerticalPhase = GetVerticalPhase();
	NetState.PositionPhase = GetPositionPhase();
}

void AROVPawn::OnRep_NetState()
{
	// Copia para os membros normais: assim HUD e getters funcionam igual no servidor e no observador
	Telemetry = NetState.Telemetry;
	ControlMode = NetState.ControlMode;
	CurrentSpeedKnots = NetState.CurrentSpeedKnots;
	CurrentTowardDeg = NetState.CurrentTowardDeg;
	SwellHeightM = NetState.SwellHeightM;
	SwellPeriodS = NetState.SwellPeriodS;
	SwellFromDeg = NetState.SwellFromDeg;
	bAutoHeading = NetState.bAutoHeading;
	TargetHeadingDeg = NetState.TargetHeadingDeg;
	VerticalAuto = NetState.VerticalAuto;
	TargetDepthM = NetState.TargetDepthM;
	TargetAltitudeM = NetState.TargetAltitudeM;
	bPositionHold = NetState.bPositionHold;
	TargetPositionM = NetState.TargetPositionM;
}

void AROVPawn::OnRep_LightsOn()
{
	SetLightsOn(bLightsOn);
}

// =============================================================================
// Cópia do observador no modo demo (sem física)
//
// Com física, a Unreal já suaviza a cópia do observador (puxa o corpo aos poucos até o estado do
// servidor). Sem física, ela TELEPORTA a cópia a cada pacote: a 8 m/s e 30 pacotes/s são saltos de
// ~27 cm, e com perda de pacotes o salto dobra ou triplica (medido: 0,9 m). Aqui fazemos o que jogos
// em rede fazem ("dead reckoning"): guardamos o último estado recebido e, a cada frame, PREVEMOS onde
// o ROV está agora (posição + velocidade x tempo desde o pacote) e corrigimos aos poucos o erro.
// =============================================================================

void AROVPawn::PostNetReceiveVelocity(const FVector& NewVelocity)
{
	Super::PostNetReceiveVelocity(NewVelocity);
	NetTargetVelocity = NewVelocity;
}

void AROVPawn::PostNetReceiveLocationAndRotation()
{
	if (!IsObserverCopy())
	{
		Super::PostNetReceiveLocationAndRotation();
		return;
	}

	const FRepMovement& Movement = GetReplicatedMovement();
	NetTargetLocation = FRepMovement::RebaseOntoLocalOrigin(Movement.Location, this);
	NetTargetRotation = Movement.Rotation;
	NetTargetTime = GetWorld()->GetTimeSeconds();

	// Primeiro pacote, ou salto enorme (reset, teleporte): vai direto, sem deslizar
	if (!bHasNetTarget || FVector::Dist(NetTargetLocation, GetActorLocation()) > 500.f)
	{
		Super::PostNetReceiveLocationAndRotation();
	}
	bHasNetTarget = true;
}

void AROVPawn::SmoothObserverCopy(float DeltaTime)
{
	// Com física quem suaviza é a Unreal (replicação de física); só agimos com o corpo cinemático (demo)
	if (!bHasNetTarget || Hull->IsSimulatingPhysics())
	{
		return;
	}

	// Onde o ROV deve estar AGORA: o último pacote + o quanto ele andou desde então (no máximo 0,5 s:
	// se os pacotes pararem de chegar, não "foge" em linha reta para sempre)
	const float SincePacket = FMath::Min(static_cast<float>(GetWorld()->GetTimeSeconds() - NetTargetTime), 0.5f);
	const FVector Predicted = NetTargetLocation + NetTargetVelocity * SincePacket;

	// 1) Anda o que a velocidade manda neste frame; 2) corrige aos poucos o erro que sobrar (~15% por
	// frame a 60 FPS, independente do FPS). Só "deslizar até o alvo" deixaria a cópia sempre atrasada
	// em velocidade/10 (0,8 m a 8 m/s): um filtro desses persegue um alvo em movimento de longe.
	const float Blend = 1.f - FMath::Exp(-10.f * DeltaTime);
	const FVector Advanced = GetActorLocation() + NetTargetVelocity * DeltaTime;
	const FVector NewLocation = FMath::Lerp(Advanced, Predicted, Blend);
	const FRotator NewRotation = FMath::RInterpTo(GetActorRotation(), NetTargetRotation, DeltaTime, 10.f);
	SetActorLocationAndRotation(NewLocation, NewRotation, false, nullptr, ETeleportType::TeleportPhysics);

	// Para quem consulta GetVelocity() (o teste de suavidade, por exemplo)
	Hull->ComponentVelocity = NetTargetVelocity;
}

FVector AROVPawn::GetVelocity() const
{
	// Com física: a do corpo rígido. Sem física (demo): a ComponentVelocity que o TickDemo preenche
	// (no servidor) ou que SmoothObserverCopy preenche (na cópia do observador).
	return Hull ? Hull->GetComponentVelocity() : Super::GetVelocity();
}

// =============================================================================
// Assinantes remotos de dados
// =============================================================================

namespace
{
	/** true se o endereço é desta própria máquina (127.0.0.1 ou o IP de uma das placas de rede) */
	bool IsThisMachine(const FIPv4Address& Address)
	{
		if (Address.IsLoopbackAddress())
		{
			return true;
		}
		TArray<TSharedPtr<FInternetAddr>> LocalAddresses;
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->GetLocalAdapterAddresses(LocalAddresses);
		const FString Text = Address.ToString();
		return LocalAddresses.ContainsByPredicate([&Text](const TSharedPtr<FInternetAddr>& Local)
		{
			return Local.IsValid() && Local->ToString(false) == Text;
		});
	}
}

void AROVPawn::AddDataSubscriber(const FIPv4Address& Address)
{
	// Esta máquina já recebe sempre (destino padrão 127.0.0.1): inscrever de novo duplicaria cada pacote.
	// Acontece quando um painel no MESMO PC conecta pelo IP da rede em vez de 127.0.0.1.
	if (IsThisMachine(Address) || DataSubscribers.Contains(Address))
	{
		return;
	}
	DataSubscribers.Add(Address);
	UE_LOG(LogROV, Display, TEXT("Dados: %s passou a receber telemetria e sensores UDP (%d remoto(s))"),
		*Address.ToString(), DataSubscribers.Num());
}

void AROVPawn::RemoveDataSubscriber(const FIPv4Address& Address)
{
	if (DataSubscribers.Remove(Address) > 0)
	{
		UE_LOG(LogROV, Display, TEXT("Dados: %s parou de receber (%d remoto(s))"), *Address.ToString(), DataSubscribers.Num());
	}
}
