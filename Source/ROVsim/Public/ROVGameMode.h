#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "ROVGameMode.generated.h"

class FROVSmokeTest;

/**
 * GameMode do simulador: cria o ROV no PlayerStart, define o HUD e o PlayerController.
 *
 * Multiplayer: o primeiro jogador (o host) é o PILOTO e recebe o ROV; quem entra depois é OBSERVADOR.
 * Com "-ROVSmokeTest" na linha de comando, roda o smoke test automático (ver ROVSmokeTest.h).
 */
UCLASS()
class ROVSIM_API AROVGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AROVGameMode();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** Multiplayer: o primeiro jogador recebe o ROV; os seguintes entram como observadores */
	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;

private:
	// Só existe com -ROVSmokeTest. TSharedPtr (e não TUniquePtr) porque aqui a classe é só declarada:
	// o TSharedPtr guarda "como apagar" no momento em que é criado, no .cpp, onde a classe é conhecida.
	TSharedPtr<FROVSmokeTest> SmokeTest;
};
