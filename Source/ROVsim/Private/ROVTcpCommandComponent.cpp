#include "ROVTcpCommandComponent.h"

#include "ROVNetUtils.h"
#include "ROVPawn.h"
#include "ROVUdpLinkComponent.h"
#include "Common/TcpSocketBuilder.h"

namespace
{
	/** Lê Words[Index] como número. Recusa vírgula decimal ("1,5") e texto: só aceita o que é numérico. */
	bool ParseNumber(const TArray<FString>& Words, int32 Index, float& Out)
	{
		return Words.IsValidIndex(Index) && FCString::IsNumeric(*Words[Index]) && LexTryParseString(Out, *Words[Index]);
	}

	FString Word(const TArray<FString>& Words, int32 Index)
	{
		return Words.IsValidIndex(Index) ? Words[Index] : FString();
	}
}

UROVTcpCommandComponent::UROVTcpCommandComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

// =============================================================================
// Conexões
// =============================================================================

void UROVTcpCommandComponent::BeginPlay()
{
	Super::BeginPlay();

	// Multiplayer: só o SERVIDOR (a máquina que simula o ROV) fala com o mundo externo. Numa cópia
	// do ROV num cliente (observador), abrir as portas de novo daria conflito e dados duplicados.
	if (GetOwnerRole() != ROLE_Authority)
	{
		SetComponentTickEnabled(false);
		return;
	}

	// Socket de escuta: fica "atendendo o telefone" na porta CommandPort, em todas as placas de rede
	// (0.0.0.0): um painel em outro computador também consegue conectar.
	// Criado aqui (e não dentro do listener) para sabermos na hora se a porta abriu.
	ListenSocket = FTcpSocketBuilder(TEXT("ROV_TcpListen"))
		.AsReusable()
		.BoundToEndpoint(FIPv4Endpoint(FIPv4Address::Any, CommandPort))
		.Listening(4) // até 4 conexões esperando para serem aceitas
		.Build();

	if (!ListenSocket)
	{
		UE_LOG(LogROV, Error, TEXT("TCP: não consegui abrir a porta %d (outro programa usando?)"), CommandPort);
		return;
	}

	// O listener roda numa thread própria, porque esperar conexão (Accept) é bloqueante
	Listener = MakeUnique<FTcpListener>(*ListenSocket, FTimespan::FromMilliseconds(100));
	Listener->OnConnectionAccepted().BindUObject(this, &UROVTcpCommandComponent::OnConnectionAccepted);

	UE_LOG(LogROV, Display, TEXT("TCP: aguardando conexões na porta %d"), CommandPort);
}

void UROVTcpCommandComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// 1) Para a thread do listener
	Listener.Reset();

	// 2) Fecha as conexões (as aceitas e as que ainda estavam na fila)
	FROVPendingConnection Pending;
	while (PendingConnections.Dequeue(Pending))
	{
		ROVNet::DestroySocket(Pending.Socket);
	}
	for (int32 Index = Clients.Num() - 1; Index >= 0; --Index)
	{
		DisconnectClient(Index);
	}

	// 3) Fecha o socket de escuta (o listener não fecha um socket que não é dele)
	ROVNet::DestroySocket(ListenSocket);

	Super::EndPlay(EndPlayReason);
}

// THREAD DO LISTENER: não mexe no ROV nem na lista de clientes, só enfileira
bool UROVTcpCommandComponent::OnConnectionAccepted(FSocket* ClientSocket, const FIPv4Endpoint& ClientEndpoint)
{
	FROVPendingConnection Pending;
	Pending.Socket = ClientSocket;
	Pending.Endpoint = ClientEndpoint;
	PendingConnections.Enqueue(Pending);
	return true; // true = "fico com este socket" (com false, o listener o fecharia)
}

// GAME THREAD
void UROVTcpCommandComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	AdoptPendingConnections();

	// Lê cada cliente. De trás para frente, para poder remover quem desconectou.
	for (int32 Index = Clients.Num() - 1; Index >= 0; --Index)
	{
		bool bDisconnected = false;
		ReadClient(Clients[Index], bDisconnected);
		if (bDisconnected)
		{
			DisconnectClient(Index);
		}
	}
}

void UROVTcpCommandComponent::AdoptPendingConnections()
{
	FROVPendingConnection Pending;
	while (PendingConnections.Dequeue(Pending))
	{
		Pending.Socket->SetNonBlocking(true); // Recv no game thread nunca pode ficar esperando
		FROVTcpClient& Client = Clients.AddDefaulted_GetRef();
		Client.Socket = Pending.Socket;
		Client.Endpoint = Pending.Endpoint;

		UE_LOG(LogROV, Display, TEXT("TCP: cliente conectado (%s)"), *Client.Endpoint.ToString());
		SendLine(Client.Socket, TEXT("OK ROVsim pronto. Comandos: PING, STATUS, MODE, LIGHTS, CAMERA, RESET, CURRENT, SWELL, AUTO, TELEMETRY"));
	}
}

void UROVTcpCommandComponent::DisconnectClient(int32 Index)
{
	FROVTcpClient& Client = Clients[Index];
	UE_LOG(LogROV, Display, TEXT("TCP: cliente desconectou (%s)"), *Client.Endpoint.ToString());

	// Painel remoto que caiu não deve continuar recebendo dados no IP dele
	// (a não ser que outra conexão do mesmo computador também tenha pedido)
	const bool bSameAddressStillSubscribed = Clients.ContainsByPredicate([&Client](const FROVTcpClient& Other)
	{
		return &Other != &Client && Other.bDataSubscriber && Other.Endpoint.Address == Client.Endpoint.Address;
	});
	if (Client.bDataSubscriber && !bSameAddressStillSubscribed)
	{
		if (AROVPawn* ROV = Cast<AROVPawn>(GetOwner()))
		{
			ROV->RemoveDataSubscriber(Client.Endpoint.Address);
		}
	}
	ROVNet::DestroySocket(Client.Socket);
	Clients.RemoveAtSwap(Index);
}

void UROVTcpCommandComponent::ReadClient(FROVTcpClient& Client, bool& bOutDisconnected)
{
	// a) Lê tudo que chegou até agora: pode ser meia linha, uma linha ou várias
	uint8 Chunk[1024];
	int32 BytesRead = 0;
	while (true)
	{
		if (!Client.Socket->Recv(Chunk, sizeof(Chunk), BytesRead))
		{
			bOutDisconnected = true; // o cliente fechou a conexão (ou ela caiu)
			return;
		}
		if (BytesRead == 0)
		{
			break; // não chegou mais nada por enquanto
		}
		Client.Buffer.Append(Chunk, BytesRead);
	}

	// b) FRAMING: executa cada linha completa (terminada em '\n')
	int32 NewLineIndex = INDEX_NONE;
	while (Client.Buffer.Find(static_cast<uint8>('\n'), NewLineIndex))
	{
		const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Client.Buffer.GetData()), NewLineIndex);
		const FString Line = FString(Converted.Length(), Converted.Get()).TrimStartAndEnd(); // tira espaços e '\r'
		Client.Buffer.RemoveAt(0, NewLineIndex + 1); // descarta a linha já usada (com o '\n')

		if (!Line.IsEmpty())
		{
			SendLine(Client.Socket, ExecuteCommand(Line, Client));
		}
	}

	// c) Proteção: um cliente mandando bytes sem nunca mandar '\n' não pode encher a memória
	if (Client.Buffer.Num() > 4096)
	{
		SendLine(Client.Socket, TEXT("ERR linha muito longa"));
		bOutDisconnected = true;
	}
}

void UROVTcpCommandComponent::SendLine(FSocket* Socket, const FString& Line)
{
	const FString WithNewLine = Line + TEXT("\n"); // o '\n' é o "fim de mensagem" do protocolo
	const FTCHARToUTF8 Utf8(*WithNewLine);
	int32 BytesSent = 0;
	Socket->Send(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length(), BytesSent);
}

// =============================================================================
// Comandos
// =============================================================================

FString UROVTcpCommandComponent::ExecuteCommand(const FString& Line, FROVTcpClient& Client)
{
	AROVPawn* ROV = Cast<AROVPawn>(GetOwner());
	if (!ROV)
	{
		return TEXT("ERR sem ROV");
	}

	// "mode demo" -> ["MODE", "DEMO"]
	TArray<FString> Words;
	Line.ToUpper().ParseIntoArrayWS(Words);
	const FString& Command = Words[0];
	const FString Argument = Word(Words, 1);

	// TELEMETRY SUBSCRIBE é mandado pelo painel web a cada conexão: não polui o log
	if (Command != TEXT("TELEMETRY"))
	{
		UE_LOG(LogROV, Display, TEXT("TCP: comando \"%s\""), *Line);
	}

	if (Command == TEXT("PING"))
	{
		return TEXT("OK PONG");
	}
	if (Command == TEXT("STATUS"))
	{
		return HandleStatus(*ROV);
	}
	if (Command == TEXT("RESET"))
	{
		ROV->ResetToStart();
		return TEXT("OK RESET");
	}
	if (Command == TEXT("MODE"))
	{
		if (Argument == TEXT("SIM"))  { ROV->SetControlMode(EROVControlMode::Simulator); return TEXT("OK MODE SIM"); }
		if (Argument == TEXT("DEMO")) { ROV->SetControlMode(EROVControlMode::Demo);      return TEXT("OK MODE DEMO"); }
		return TEXT("ERR use MODE SIM ou MODE DEMO");
	}
	if (Command == TEXT("LIGHTS"))
	{
		if (Argument == TEXT("ON"))  { ROV->SetLightsOn(true);  return TEXT("OK LIGHTS ON"); }
		if (Argument == TEXT("OFF")) { ROV->SetLightsOn(false); return TEXT("OK LIGHTS OFF"); }
		return TEXT("ERR use LIGHTS ON ou LIGHTS OFF");
	}
	if (Command == TEXT("CAMERA"))
	{
		if (Argument == TEXT("EXT"))     { ROV->SetCameraMode(EROVCameraMode::External); return TEXT("OK CAMERA EXT"); }
		if (Argument == TEXT("COCKPIT")) { ROV->SetCameraMode(EROVCameraMode::Cockpit);  return TEXT("OK CAMERA COCKPIT"); }
		return TEXT("ERR use CAMERA EXT ou CAMERA COCKPIT");
	}
	if (Command == TEXT("CURRENT"))
	{
		return HandleCurrent(*ROV, Words);
	}
	if (Command == TEXT("SWELL"))
	{
		return HandleSwell(*ROV, Words);
	}
	if (Command == TEXT("AUTO"))
	{
		return HandleAuto(*ROV, Words);
	}
	if (Command == TEXT("TELEMETRY"))
	{
		return HandleTelemetry(*ROV, Words, Client);
	}
	return FString::Printf(TEXT("ERR comando desconhecido: %s"), *Command);
}

FString UROVTcpCommandComponent::HandleStatus(AROVPawn& ROV) const
{
	const FROVTelemetry& T = ROV.GetTelemetry();
	const UROVUdpLinkComponent* UdpLink = ROV.GetUdpLink();
	return FString::Printf(TEXT("OK MODE %s LIGHTS %s CAMERA %s TELEMETRY %s DEPTH %.1f HEADING %.1f"),
		ROV.GetControlMode() == EROVControlMode::Simulator ? TEXT("SIM") : TEXT("DEMO"),
		ROV.AreLightsOn() ? TEXT("ON") : TEXT("OFF"),
		ROV.GetCameraMode() == EROVCameraMode::External ? TEXT("EXT") : TEXT("COCKPIT"),
		UdpLink && UdpLink->IsTelemetryEnabled() ? TEXT("ON") : TEXT("OFF"),
		T.DepthM, T.HeadingDeg);
}

FString UROVTcpCommandComponent::HandleCurrent(AROVPawn& ROV, const FWords& Words) const
{
	// CURRENT <nós> <direção para onde vai, em graus>    ex.: CURRENT 1 0  |  CURRENT 0 desliga
	float Knots = 0.f;
	float Toward = 0.f;
	const bool bValid = ParseNumber(Words, 1, Knots) && (Words.Num() < 3 || ParseNumber(Words, 2, Toward));
	if (!bValid || Knots < 0.f) // velocidade negativa não existe: para inverter, use a direção + 180
	{
		return TEXT("ERR use CURRENT <nos> <direcao_graus>  (ex.: CURRENT 1.5 90)");
	}

	ROV.SetCurrent(Knots, Toward);
	return FString::Printf(TEXT("OK CURRENT %.2f %.0f"), Knots, FRotator::ClampAxis(Toward));
}

FString UROVTcpCommandComponent::HandleSwell(AROVPawn& ROV, const FWords& Words) const
{
	// SWELL <altura_m> <periodo_s> <de_graus>    ex.: SWELL 2 10 0  |  SWELL 0 desliga
	// A direção é DE ONDE as ondas vêm (a da corrente é para onde a água vai).
	float Height = 0.f;
	if (!ParseNumber(Words, 1, Height) || Height < 0.f)
	{
		return TEXT("ERR use SWELL <altura_m> <periodo_s> <de_graus>  (ex.: SWELL 2 10 270)  ou  SWELL 0");
	}
	if (Height == 0.f)
	{
		ROV.SetSwell(0.f, ROV.GetSwellPeriodS(), ROV.GetSwellFromDeg());
		return TEXT("OK SWELL OFF");
	}

	float Period = 0.f;
	float From = 0.f;
	const bool bValid = ParseNumber(Words, 2, Period) && Period > 0.f
		&& (Words.Num() < 4 || (ParseNumber(Words, 3, From) && From >= 0.f));
	if (!bValid)
	{
		return TEXT("ERR use SWELL <altura_m> <periodo_s> <de_graus>  (periodo > 0, sem valores negativos, ponto decimal)");
	}

	ROV.SetSwell(Height, Period, From);
	// Responde com o que foi APLICADO: a altura pode ter sido limitada pela inclinação máxima da onda
	return FString::Printf(TEXT("OK SWELL %.2f %.1f %.0f  (comprimento %.0f m)"),
		ROV.GetSwellHeightM(), ROV.GetSwellPeriodS(), ROV.GetSwellFromDeg(), ROV.GetSwellWavelengthM());
}

FString UROVTcpCommandComponent::HandleAuto(AROVPawn& ROV, const FWords& Words) const
{
	// AUTO HEADING|DEPTH|ALT  ON|OFF|<valor>   ·   AUTO POS ON|OFF|<norte> <leste>   ·   AUTO OFF (todos)
	const FString Which = Word(Words, 1);
	const FString Value = Word(Words, 2);
	float Number = 0.f;
	const bool bNumber = ParseNumber(Words, 2, Number);

	if (Which == TEXT("OFF"))
	{
		ROV.SetAutoHeading(false);
		ROV.SetAutoDepth(false); // desliga o vertical (profundidade ou altitude)
		ROV.SetPositionHold(false);
		return TEXT("OK AUTO OFF");
	}

	if (Which == TEXT("HEADING"))
	{
		if (Value == TEXT("ON"))  { ROV.SetAutoHeading(true);  return TEXT("OK AUTO HEADING ON"); }
		if (Value == TEXT("OFF")) { ROV.SetAutoHeading(false); return TEXT("OK AUTO HEADING OFF"); }
		if (bNumber)
		{
			ROV.SetTargetHeading(Number);
			return FString::Printf(TEXT("OK AUTO HEADING %.1f"), ROV.GetTargetHeading()); // o valor APLICADO
		}
	}
	else if (Which == TEXT("DEPTH"))
	{
		if (Value == TEXT("ON"))  { ROV.SetAutoDepth(true);  return TEXT("OK AUTO DEPTH ON"); }
		if (Value == TEXT("OFF")) { ROV.SetAutoDepth(false); return TEXT("OK AUTO DEPTH OFF"); }
		if (bNumber)
		{
			ROV.SetTargetDepth(Number);
			return FString::Printf(TEXT("OK AUTO DEPTH %.1f"), ROV.GetTargetDepth());
		}
	}
	else if (Which == TEXT("ALT"))
	{
		if (Value == TEXT("ON"))
		{
			ROV.SetAutoAltitude(true);
			return ROV.GetVerticalAuto() == EROVVerticalAuto::Altitude
				? TEXT("OK AUTO ALT ON")
				: TEXT("ERR fundo fora do alcance do altimetro");
		}
		if (Value == TEXT("OFF")) { ROV.SetAutoAltitude(false); return TEXT("OK AUTO ALT OFF"); }
		if (bNumber)
		{
			ROV.SetTargetAltitude(Number);
			return FString::Printf(TEXT("OK AUTO ALT %.1f"), ROV.GetTargetAltitude());
		}
	}
	else if (Which == TEXT("POS"))
	{
		// Coordenadas do mapa, as mesmas da telemetria "pos" (norte, leste em metros)
		if (Value == TEXT("ON"))  { ROV.SetPositionHold(true);  return TEXT("OK AUTO POS ON"); }
		if (Value == TEXT("OFF")) { ROV.SetPositionHold(false); return TEXT("OK AUTO POS OFF"); }
		float East = 0.f;
		if (bNumber && ParseNumber(Words, 3, East))
		{
			ROV.SetTargetPosition(Number, East);
			const FVector2D Target = ROV.GetTargetPositionM();
			return FString::Printf(TEXT("OK AUTO POS %.1f %.1f"), Target.X, Target.Y);
		}
	}

	return TEXT("ERR use AUTO HEADING|DEPTH|ALT ON|OFF|<valor>,  AUTO POS ON|OFF|<norte_m> <leste_m>  ou  AUTO OFF");
}

FString UROVTcpCommandComponent::HandleTelemetry(AROVPawn& ROV, const FWords& Words, FROVTcpClient& Client) const
{
	// TELEMETRY ON|OFF          liga/desliga o envio da telemetria (a mesma coisa da tecla T)
	// TELEMETRY SUBSCRIBE       este cliente (o IP dele) passa a receber telemetria e sensores UDP
	// TELEMETRY UNSUBSCRIBE     para de receber
	UROVUdpLinkComponent* UdpLink = ROV.GetUdpLink();
	const FString Argument = Word(Words, 1);

	if (UdpLink && Argument == TEXT("ON"))  { UdpLink->SetTelemetryEnabled(true);  return TEXT("OK TELEMETRY ON"); }
	if (UdpLink && Argument == TEXT("OFF")) { UdpLink->SetTelemetryEnabled(false); return TEXT("OK TELEMETRY OFF"); }
	if (Argument == TEXT("SUBSCRIBE"))
	{
		Client.bDataSubscriber = true;
		ROV.AddDataSubscriber(Client.Endpoint.Address);
		return FString::Printf(TEXT("OK TELEMETRY SUBSCRIBE %s"),
			ROV.GetDataSubscribers().Contains(Client.Endpoint.Address) ? *Client.Endpoint.Address.ToString() : TEXT("(mesmo PC: já recebe)"));
	}
	if (Argument == TEXT("UNSUBSCRIBE"))
	{
		Client.bDataSubscriber = false;
		ROV.RemoveDataSubscriber(Client.Endpoint.Address);
		return TEXT("OK TELEMETRY UNSUBSCRIBE");
	}
	return TEXT("ERR use TELEMETRY ON|OFF|SUBSCRIBE|UNSUBSCRIBE");
}
