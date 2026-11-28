#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Containers/Queue.h"
#include "Common/TcpListener.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"
#include "ROVTcpCommandComponent.generated.h"

class FSocket;
class AROVPawn;

/** Uma conexão TCP aberta com um cliente */
struct FROVTcpClient
{
	FSocket* Socket = nullptr;
	FIPv4Endpoint Endpoint;
	TArray<uint8> Buffer;        // bytes que chegaram mas ainda não formam uma linha completa
	bool bDataSubscriber = false; // pediu TELEMETRY SUBSCRIBE (recebe telemetria e sensores UDP no IP dele)
};

/** Conexão recém-aceita pela thread do listener, esperando o game thread "adotá-la" */
struct FROVPendingConnection
{
	FSocket* Socket = nullptr;
	FIPv4Endpoint Endpoint;
};

/**
 * Servidor TCP de comandos com resposta (porta 5002).
 * Protocolo de texto: um comando por linha, terminado em '\n'; uma resposta OK/ERR por linha.
 *
 *   PING · STATUS · RESET · MODE SIM|DEMO · LIGHTS ON|OFF · CAMERA EXT|COCKPIT
 *   CURRENT <nós> <para_graus> · SWELL <altura_m> <período_s> <de_graus>
 *   AUTO HEADING|DEPTH|ALT ON|OFF|<valor> · AUTO POS ON|OFF|<norte> <leste> · AUTO OFF
 *   TELEMETRY ON|OFF|SUBSCRIBE|UNSUBSCRIBE
 */
UCLASS(ClassGroup = (ROV), meta = (BlueprintSpawnableComponent))
class ROVSIM_API UROVTcpCommandComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UROVTcpCommandComponent();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UPROPERTY(EditAnywhere, Category = "ROV|TCP")
	int32 CommandPort = 5002;

private:
	// ATENÇÃO: chamado na thread do listener. Só enfileira a conexão.
	bool OnConnectionAccepted(FSocket* ClientSocket, const FIPv4Endpoint& ClientEndpoint);

	void AdoptPendingConnections();
	void ReadClient(FROVTcpClient& Client, bool& bOutDisconnected);
	void DisconnectClient(int32 Index);
	void SendLine(FSocket* Socket, const FString& Line);

	/** Interpreta uma linha e devolve a resposta (OK/ERR). Client é quem mandou (para o TELEMETRY SUBSCRIBE). */
	FString ExecuteCommand(const FString& Line, FROVTcpClient& Client);

	// Um handler por comando. Words[0] é o nome do comando, em maiúsculas.
	using FWords = TArray<FString>;
	FString HandleStatus(AROVPawn& ROV) const;
	FString HandleCurrent(AROVPawn& ROV, const FWords& Words) const;
	FString HandleSwell(AROVPawn& ROV, const FWords& Words) const;
	FString HandleAuto(AROVPawn& ROV, const FWords& Words) const;
	FString HandleTelemetry(AROVPawn& ROV, const FWords& Words, FROVTcpClient& Client) const;

	FSocket* ListenSocket = nullptr;
	TUniquePtr<FTcpListener> Listener;
	TQueue<FROVPendingConnection, EQueueMode::Spsc> PendingConnections;
	TArray<FROVTcpClient> Clients;
};
