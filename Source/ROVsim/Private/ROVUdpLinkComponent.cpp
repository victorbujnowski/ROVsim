#include "ROVUdpLinkComponent.h"

#include "ROVNetUtils.h"
#include "ROVPawn.h"
#include "Common/UdpSocketBuilder.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

UROVUdpLinkComponent::UROVUdpLinkComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

void UROVUdpLinkComponent::BeginPlay()
{
	Super::BeginPlay();

	// Multiplayer: só o SERVIDOR (a máquina que simula o ROV) fala com o mundo externo. Numa cópia
	// do ROV num cliente (observador), abrir as portas de novo daria conflito e dados duplicados.
	if (GetOwnerRole() != ROLE_Authority)
	{
		SetComponentTickEnabled(false);
		return;
	}

	// Socket de comandos: escuta em todas as placas de rede (0.0.0.0) na porta CommandPort
	CommandSocket = FUdpSocketBuilder(TEXT("ROV_Commands"))
		.AsNonBlocking()
		.AsReusable()
		.BoundToAddress(FIPv4Address::Any)
		.BoundToPort(CommandPort)
		.WithReceiveBufferSize(64 * 1024)
		.Build();

	if (CommandSocket)
	{
		// Thread de recepção: acorda a cada 100 ms para checar se deve parar
		Receiver = MakeUnique<FUdpSocketReceiver>(CommandSocket, FTimespan::FromMilliseconds(100), TEXT("ROV_UdpReceiver"));
		Receiver->OnDataReceived().BindUObject(this, &UROVUdpLinkComponent::OnDataReceived);
		Receiver->Start();
		UE_LOG(LogROV, Display, TEXT("UDP: escutando comandos na porta %d"), CommandPort);
	}
	else
	{
		UE_LOG(LogROV, Error, TEXT("UDP: não consegui abrir a porta %d (outro programa usando?)"), CommandPort);
	}

	// Telemetria: socket só de envio (o sistema escolhe a porta de saída)
	TelemetrySocket = FUdpSocketBuilder(TEXT("ROV_Telemetry")).AsNonBlocking().Build();
	if (FIPv4Address::Parse(TelemetryAddress, TelemetryTarget))
	{
		UE_LOG(LogROV, Display, TEXT("UDP: telemetria para %s:%d a %.0f Hz (%s)"), *TelemetryAddress, TelemetryPort,
			TelemetryRateHz, bTelemetryEnabled ? TEXT("ligada") : TEXT("desligada"));
	}
	else
	{
		UE_LOG(LogROV, Error, TEXT("UDP: endereço de telemetria inválido: %s"), *TelemetryAddress);
		ROVNet::DestroySocket(TelemetrySocket);
	}
}

void UROVUdpLinkComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// Ordem importa: primeiro para a thread (ela usa o socket), depois fecha o socket
	if (Receiver)
	{
		Receiver->Stop();
		Receiver.Reset(); // destrói o receptor e espera a thread terminar
	}
	ROVNet::DestroySocket(CommandSocket);
	ROVNet::DestroySocket(TelemetrySocket);

	Super::EndPlay(EndPlayReason);
}

void UROVUdpLinkComponent::SetTelemetryEnabled(bool bEnable)
{
	bTelemetryEnabled = bEnable;
	TelemetryAccumulator = 0.f;
	UE_LOG(LogROV, Display, TEXT("Telemetria %s"), bEnable ? TEXT("LIGADA") : TEXT("DESLIGADA"));
}

// THREAD DE REDE: só lê o pacote e coloca na fila
void UROVUdpLinkComponent::OnDataReceived(const FArrayReaderPtr& Data, const FIPv4Endpoint& Sender)
{
	// Bytes (UTF-8) -> texto
	const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Data->GetData()), Data->Num());
	const FString Text(Converted.Length(), Converted.Get());

	// Texto -> objeto JSON. Pacote quebrado ou de outro tipo é simplesmente ignorado.
	TSharedPtr<FJsonObject> Json;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
	FString Type;
	if (!FJsonSerializer::Deserialize(Reader, Json) || !Json.IsValid()
		|| !Json->TryGetStringField(TEXT("type"), Type) || Type != TEXT("cmd"))
	{
		return;
	}

	// Campos ausentes ficam em 0 (comando neutro)
	double Seq = 0.0, Surge = 0.0, Sway = 0.0, Heave = 0.0, Yaw = 0.0;
	Json->TryGetNumberField(TEXT("seq"), Seq);
	Json->TryGetNumberField(TEXT("surge"), Surge);
	Json->TryGetNumberField(TEXT("sway"), Sway);
	Json->TryGetNumberField(TEXT("heave"), Heave);
	Json->TryGetNumberField(TEXT("yaw"), Yaw);

	FROVRemoteCommand Command;
	Command.Sequence = static_cast<uint32>(Seq);
	Command.Translation = FVector(Surge, Sway, Heave);
	Command.Yaw = static_cast<float>(Yaw);
	PendingCommands.Enqueue(Command);
}

// GAME THREAD
void UROVUdpLinkComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	ApplyPendingCommands(DeltaTime);

	// Telemetria na frequência configurada
	if (bTelemetryEnabled && TelemetryRateHz > 0.f)
	{
		TelemetryAccumulator += DeltaTime;
		const float Period = 1.f / TelemetryRateHz;
		if (TelemetryAccumulator >= Period)
		{
			// Fmod em vez de zerar: guarda a "sobra" e mantém a média em 10 Hz mesmo com FPS variável
			TelemetryAccumulator = FMath::Fmod(TelemetryAccumulator, Period);
			SendTelemetry();
		}
	}
}

void UROVUdpLinkComponent::ApplyPendingCommands(float DeltaTime)
{
	AROVPawn* ROV = Cast<AROVPawn>(GetOwner());
	if (!ROV)
	{
		return;
	}

	// 1) Esvazia a fila
	bool bGotCommand = false;
	FROVRemoteCommand Command;
	while (PendingCommands.Dequeue(Command))
	{
		// UDP não garante ordem: pacote mais velho que o último aplicado é descartado.
		// (Se o link estava parado, aceita qualquer seq: o cliente pode ter reiniciado a contagem.)
		if (bRemoteActive && Command.Sequence <= LastAppliedSequence)
		{
			continue;
		}
		LastAppliedSequence = Command.Sequence;
		ROV->SetPilotCommand(Command.Translation, Command.Yaw);
		bGotCommand = true;
	}

	// 2) Watchdog (failsafe): sem comandos por CommandTimeout, zera os propulsores
	if (bGotCommand)
	{
		TimeSinceLastCommand = 0.f;
		if (!bRemoteActive)
		{
			bRemoteActive = true;
			UE_LOG(LogROV, Display, TEXT("UDP: controle remoto ATIVO"));
		}
		return;
	}

	TimeSinceLastCommand += DeltaTime;
	if (bRemoteActive && TimeSinceLastCommand > CommandTimeout)
	{
		bRemoteActive = false;
		ROV->SetPilotCommand(FVector::ZeroVector, 0.f);
		UE_LOG(LogROV, Warning, TEXT("UDP: sem comandos há %.1f s - propulsores zerados (failsafe)"), TimeSinceLastCommand);
	}
}

void UROVUdpLinkComponent::SendTelemetry()
{
	const AROVPawn* ROV = Cast<AROVPawn>(GetOwner());
	if (!ROV || !TelemetrySocket)
	{
		return;
	}

	// Objeto -> texto compacto (sem espaços nem quebras de linha: pacote menor)
	FString Text;
	const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Text);
	FJsonSerializer::Serialize(BuildTelemetryJson(), Writer);

	// O mesmo pacote para a máquina local e para cada painel remoto inscrito
	TArray<FIPv4Address> Targets = { TelemetryTarget };
	Targets.Append(ROV->GetDataSubscribers());
	ROVNet::SendToAll(TelemetrySocket, Text, Targets, TelemetryPort);
}

TSharedRef<FJsonObject> UROVUdpLinkComponent::BuildTelemetryJson()
{
	const AROVPawn* ROV = CastChecked<AROVPawn>(GetOwner());
	const FROVTelemetry& T = ROV->GetTelemetry();

	// Vetor -> array JSON [x, y, ...]
	auto MakeArray = [](std::initializer_list<double> Values)
	{
		TArray<TSharedPtr<FJsonValue>> Array;
		for (const double Value : Values)
		{
			Array.Add(MakeShared<FJsonValueNumber>(Value));
		}
		return Array;
	};

	auto PhaseName = [](EROVAutoPhase Phase) -> FString
	{
		switch (Phase)
		{
		case EROVAutoPhase::Adjusting: return TEXT("ADJUSTING");
		case EROVAutoPhase::Braking:   return TEXT("BRAKING");
		case EROVAutoPhase::Holding:   return TEXT("HOLDING");
		case EROVAutoPhase::NoBottom:  return TEXT("NO_BOTTOM");
		default:                       return TEXT("OFF");
		}
	};

	const FVector PositionM = ROV->GetActorLocation() / ROVUnits::CmPerM;
	const TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();

	// --- Navegação ---
	Json->SetStringField(TEXT("type"), TEXT("telemetry"));
	Json->SetNumberField(TEXT("seq"), ++TelemetrySequence);
	Json->SetNumberField(TEXT("t"), GetWorld()->GetTimeSeconds());
	Json->SetStringField(TEXT("mode"), ROV->GetControlMode() == EROVControlMode::Simulator ? TEXT("SIM") : TEXT("DEMO"));
	Json->SetBoolField(TEXT("remote"), bRemoteActive);
	Json->SetArrayField(TEXT("pos"), MakeArray({ PositionM.X, PositionM.Y, PositionM.Z }));
	Json->SetNumberField(TEXT("depth"), T.DepthM);
	Json->SetNumberField(TEXT("altitude"), T.AltitudeM);
	Json->SetNumberField(TEXT("heading"), T.HeadingDeg);
	Json->SetNumberField(TEXT("pitch"), T.PitchDeg);
	Json->SetNumberField(TEXT("roll"), T.RollDeg);
	Json->SetArrayField(TEXT("vel"), MakeArray({ T.LocalVelocityMs.X, T.LocalVelocityMs.Y, T.LocalVelocityMs.Z }));
	Json->SetNumberField(TEXT("yawRate"), T.YawRateDegS);

	// --- Estado do veículo ---
	Json->SetBoolField(TEXT("lights"), ROV->AreLightsOn());
	Json->SetStringField(TEXT("camera"), ROV->GetCameraMode() == EROVCameraMode::External ? TEXT("EXT") : TEXT("COCKPIT"));
	Json->SetNumberField(TEXT("submerged"), T.SubmergedFraction);
	Json->SetNumberField(TEXT("mass"), T.MassKg);
	// Propulsores em % do máximo: surge, sway, heave, yaw
	Json->SetArrayField(TEXT("thrust"), MakeArray({ T.ThrustPercent.X, T.ThrustPercent.Y, T.ThrustPercent.Z, T.YawThrustPercent }));

	// --- Ambiente ---
	// Corrente: nós e direção PARA ONDE a água vai (0 = Norte)
	const FVector Current = ROV->GetCurrentVelocityMs();
	const TSharedRef<FJsonObject> CurrentJson = MakeShared<FJsonObject>();
	CurrentJson->SetNumberField(TEXT("knots"), Current.Size() * ROVUnits::KnotsPerMs);
	CurrentJson->SetNumberField(TEXT("toward"), FRotator::ClampAxis(FMath::RadiansToDegrees(FMath::Atan2(Current.Y, Current.X))));
	Json->SetObjectField(TEXT("current"), CurrentJson);

	// Swell: altura (m), período (s) e direção DE ONDE vem (0 = Norte); height 0 = desligado.
	// "attenuation" = e^(-kz) na profundidade do ROV (0..1)
	const TSharedRef<FJsonObject> SwellJson = MakeShared<FJsonObject>();
	SwellJson->SetNumberField(TEXT("height"), ROV->GetSwellHeightM());
	SwellJson->SetNumberField(TEXT("period"), ROV->GetSwellPeriodS());
	SwellJson->SetNumberField(TEXT("from"), ROV->GetSwellFromDeg());
	SwellJson->SetNumberField(TEXT("attenuation"), ROV->GetSwellAttenuation(T.DepthM));
	Json->SetObjectField(TEXT("swell"), SwellJson);

	// --- Pilotos automáticos: ligado, alvo e fase (ajustando, freando, segurando) ---
	const TSharedRef<FJsonObject> Heading = MakeShared<FJsonObject>();
	Heading->SetBoolField(TEXT("on"), ROV->IsAutoHeadingOn());
	Heading->SetNumberField(TEXT("target"), ROV->GetTargetHeading());
	Heading->SetStringField(TEXT("phase"), PhaseName(ROV->GetHeadingPhase()));

	const TSharedRef<FJsonObject> Vertical = MakeShared<FJsonObject>();
	const EROVVerticalAuto VerticalMode = ROV->GetVerticalAuto();
	Vertical->SetStringField(TEXT("mode"),
		VerticalMode == EROVVerticalAuto::Depth ? TEXT("DEPTH") : VerticalMode == EROVVerticalAuto::Altitude ? TEXT("ALT") : TEXT("OFF"));
	Vertical->SetNumberField(TEXT("target"),
		VerticalMode == EROVVerticalAuto::Altitude ? ROV->GetTargetAltitude() : ROV->GetTargetDepth());
	Vertical->SetStringField(TEXT("phase"), PhaseName(ROV->GetVerticalPhase()));

	// Station keeping: alvo [norte, leste] em m (mesmas coordenadas de "pos") e desvio atual
	const TSharedRef<FJsonObject> Position = MakeShared<FJsonObject>();
	const FVector2D TargetPosition = ROV->GetTargetPositionM();
	Position->SetBoolField(TEXT("on"), ROV->IsPositionHoldOn());
	Position->SetArrayField(TEXT("target"), MakeArray({ TargetPosition.X, TargetPosition.Y }));
	Position->SetNumberField(TEXT("offset"), ROV->GetPositionOffsetM().Size());
	Position->SetStringField(TEXT("phase"), PhaseName(ROV->GetPositionPhase()));

	const TSharedRef<FJsonObject> Autos = MakeShared<FJsonObject>();
	Autos->SetObjectField(TEXT("heading"), Heading);
	Autos->SetObjectField(TEXT("vertical"), Vertical);
	Autos->SetObjectField(TEXT("position"), Position);
	Json->SetObjectField(TEXT("autos"), Autos);

	return Json;
}
